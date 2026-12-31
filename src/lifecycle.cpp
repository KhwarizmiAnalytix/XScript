// SPDX-FileCopyrightText: Copyright (c) 2026 XSigma

#include "model.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <map>
#include <set>
#include <utility>

namespace xscript
{
namespace
{
using namespace detail;
observation request(const state& data, const expression& node)
{
    return {{data.observables_->at(node.name_).key(), node.fixing_}, node.available_};
}

double calculate(const expression& node, double x, double y, double z)
{
    auto fail = [&](const char* reason) { throw diagnostic(node.location_ + reason); };
    switch (node.op_)
    {
    case op::add:
        return x + y;
    case op::subtract:
        return x - y;
    case op::multiply:
    case op::convert:
        return x * y;
    case op::divide:
        if (y == 0)
        {
            fail("division by zero");
        }
        return x / y;
    case op::inverse:
        if (x == 0)
        {
            fail("division by zero");
        }
        return 1 / x;
    case op::less:
        return x < y;
    case op::less_equal:
        return x <= y;
    case op::greater:
        return x > y;
    case op::greater_equal:
        return x >= y;
    case op::equal:
        return x == y;
    case op::not_equal:
        return x != y;
    case op::logical_not:
        return x == 0;
    case op::minimum:
        return std::min(x, y);
    case op::maximum:
        return std::max(x, y);
    case op::absolute:
        return std::abs(x);
    case op::clamp:
        if (y > z)
        {
            fail("clamp bounds are reversed");
        }
        return std::clamp(x, y, z);
    case op::exponential:
        return std::exp(x);
    case op::logarithm:
        if (x <= 0)
        {
            fail("logarithm of a non-positive value");
        }
        return std::log(x);
    case op::square_root:
        if (x < 0)
        {
            fail("square root of a negative value");
        }
        return std::sqrt(x);
    case op::power:
        return std::pow(x, y);
    default:
        throw std::logic_error("expected an operator");
    }
}

// A let binding is shared by every use. Cache only for this cutoff and history.
class interpreter
{
public:
    explicit interpreter(const state& data) : data_(data), cache_(data.code_->nodes_.size()) {}
    std::optional<double> value(node_id id)
    {
        resolve(id, 0);
        return cache_[id].value_;
    }
    std::set<fixing_key> missing_;

private:
    // Ordinary expressions recurse. A state variable chains through every past
    // event, so beyond a safe depth the pending nodes go on a stack instead.
    void resolve(node_id id, unsigned depth)
    {
        if (cache_.at(id).visited_)
        {
            return;
        }
        if (depth >= 200)
        {
            resolve_deep(id);
            return;
        }
        const auto& node = data_.code_->nodes_.at(id);
        if (node.op_ == op::logical_and || node.op_ == op::logical_or || node.op_ == op::select)
        {
            while (const auto next = needed(node))
            {
                resolve(*next, depth + 1);
            }
        }
        else
        {
            for (unsigned i = 0; i < node.arity_; ++i)
            {
                resolve(node.args_[i], depth + 1);
            }
        }
        store(id, node);
    }
    void resolve_deep(node_id root)
    {
        std::vector<node_id> stack{root};
        while (!stack.empty())
        {
            const auto  id   = stack.back();
            const auto& node = data_.code_->nodes_.at(id);
            if (!cache_[id].visited_)
            {
                if (const auto next = needed(node))
                {
                    stack.push_back(*next);
                    continue;
                }
                store(id, node);
            }
            stack.pop_back();
        }
    }
    void store(node_id id, const expression& node)
    {
        cache_[id].value_   = compute(node);
        cache_[id].visited_ = true;
    }
    // The next operand to evaluate before the node itself can be.
    std::optional<node_id> needed(const expression& node) const
    {
        auto unvisited = [&](unsigned i) -> std::optional<node_id>
        { return cache_[node.args_[i]].visited_ ? std::nullopt : std::optional{node.args_[i]}; };
        if (node.op_ == op::logical_and || node.op_ == op::logical_or || node.op_ == op::select)
        {
            if (auto first = unvisited(0))
            {
                return first;
            }
            const auto test = cache_[node.args_[0]].value_;
            if (!test)
            {
                return {};
            }
            if (node.op_ == op::select)
            {
                return unvisited(*test != 0 ? 1 : 2);
            }
            // The right side is not evaluated unless the left one needs it.
            return (*test != 0) == (node.op_ == op::logical_or) ? std::nullopt : unvisited(1);
        }
        for (unsigned i = 0; i < node.arity_; ++i)
        {
            if (auto next = unvisited(i))
            {
                return next;
            }
        }
        return {};
    }
    std::optional<double> compute(const expression& node)
    {
        switch (node.op_)
        {
        case op::constant:
            return node.value_;
        case op::input:
            return data_.numbers_.at(node.name_);
        case op::observe:
        {
            if (node.available_ > data_.through_)
            {
                return {};
            }
            auto key = request(data_, node).key_;
            auto it  = data_.known_.find(key);
            if (it == data_.known_.end())
            {
                missing_.insert(key);
                return {};
            }
            if (!std::isfinite(it->second))
            {
                throw diagnostic(node.location_ + "non-finite fixing for " + key.index_);
            }
            if (node.type_ == value_type::fx_rate && it->second <= 0)
            {
                throw diagnostic(node.location_ + "non-positive FX fixing for " + key.index_);
            }
            if (node.type_ == value_type::boolean && it->second != 0 && it->second != 1)
            {
                throw diagnostic(
                    node.location_ + "exercise decision must be 0 or 1 for " + key.index_);
            }
            return it->second;
        }
        case op::logical_and:
        case op::logical_or:
        {
            const auto lhs = cache_[node.args_[0]].value_;
            if (!lhs || (*lhs != 0) == (node.op_ == op::logical_or))
            {
                return lhs;
            }
            return cache_[node.args_[1]].value_;
        }
        case op::select:
        {
            const auto test = cache_[node.args_[0]].value_;
            return test ? cache_[node.args_[*test != 0 ? 1 : 2]].value_ : std::nullopt;
        }
        case op::state:
            return cache_[node.args_[0]].value_;
        default:
        {
            double args[3]{};
            bool   known = true;
            for (unsigned i = 0; i < node.arity_; ++i)
            {
                // Every operand was visited, so all missing fixings are reported.
                const auto arg = cache_[node.args_[i]].value_;
                known          = known && arg.has_value();
                args[i]        = arg.value_or(0);
            }
            if (!known)
            {
                return {};
            }
            double result = calculate(node, args[0], args[1], args[2]);
            if (!std::isfinite(result))
            {
                throw diagnostic(node.location_ + "non-finite result");
            }
            return result;
        }
        }
    }
    struct entry
    {
        bool                  visited_ = false;
        std::optional<double> value_;
    };
    const state&       data_;
    std::vector<entry> cache_;
};

// Shortest form that round-trips, so adjacent doubles print differently.
std::string format(double value)
{
    char buffer[32];
    auto result = std::to_chars(buffer, buffer + sizeof(buffer), value);
    return {buffer, result.ptr};
}

// Visit each supplied value that an observation may read by this cutoff.
template <class Visit>
void published(const state& data, day through, const fixings& history, Visit visit)
{
    for (const auto& node : data.code_->nodes_)
    {
        if (node.op_ != op::observe || node.available_ > through)
        {
            continue;
        }
        auto key = request(data, node).key_;
        if (auto it = history.find(key); it != history.end())
        {
            visit(key, it->second);
        }
    }
}

void check_cutoff(const state& data, day through)
{
    if (through < data.through_)
    {
        throw diagnostic("cutoff cannot move backwards");
    }
}

void collect(const state& data, node_id root, std::set<node_id>& seen, std::set<observation>& out)
{
    std::vector<node_id> pending{root};
    while (!pending.empty())
    {
        const auto id = pending.back();
        pending.pop_back();
        if (!seen.insert(id).second)
        {
            continue;
        }
        const auto& node = data.code_->nodes_[id];
        if (node.op_ == op::observe)
        {
            auto obs = request(data, node);
            if (obs.available_ > data.through_ || !data.known_.contains(obs.key_))
            {
                out.insert(std::move(obs));
            }
        }
        pending.insert(pending.end(), node.args_, node.args_ + node.arity_);
    }
}
// The observations behind an evaluated node, following only the branches taken.
// Every node reached here was visited, so this evaluates nothing new.
void trace(const state&    data,
    interpreter&           eval,
    node_id                root,
    std::set<node_id>&     seen,
    std::set<observation>& reads)
{
    std::vector<node_id> pending{root};
    while (!pending.empty())
    {
        const auto id = pending.back();
        pending.pop_back();
        if (!seen.insert(id).second)
        {
            continue;
        }
        const auto& node = data.code_->nodes_[id];
        if (node.op_ == op::observe)
        {
            reads.insert(request(data, node));
        }
        else if (node.op_ == op::logical_and || node.op_ == op::logical_or ||
                 node.op_ == op::select)
        {
            pending.push_back(node.args_[0]);
            const auto test = eval.value(node.args_[0]);
            if (!test)
            {
                continue;
            }
            if (node.op_ == op::select)
            {
                pending.push_back(node.args_[*test != 0 ? 1 : 2]);
            }
            else if ((*test != 0) != (node.op_ == op::logical_or))
            {
                pending.push_back(node.args_[1]);
            }
        }
        else
        {
            pending.insert(pending.end(), node.args_, node.args_ + node.arity_);
        }
    }
}

std::vector<traced_read> values(const state& data, const std::set<observation>& reads)
{
    std::vector<traced_read> result;
    for (const auto& item : reads)
    {
        traced_read row{item, {}};
        const auto  found = data.known_.find(item.key_);
        if (item.available_ <= data.through_ && found != data.known_.end())
        {
            row.value_ = found->second;
        }
        result.push_back(std::move(row));
    }
    return result;
}
}  // namespace

contract::contract(std::shared_ptr<const detail::state> data) : data_(std::move(data)) {}
bool contract::empty() const
{
    return data_->active_.empty();
}

bool script::is_swap() const
{
    return code_->swap_.has_value();
}

swap_terms script::bind_swap(const terms& inputs) const
{
    if (!code_->swap_)
    {
        throw diagnostic("expected a standalone swap");
    }
    auto result = *code_->swap_;
    if (inputs.size() != 2 || !inputs.contains(result.payer_) ||
        !inputs.contains(result.counterparty_))
    {
        throw diagnostic("expected both swap parties");
    }
    result.payer_        = inputs.at(result.payer_);
    result.counterparty_ = inputs.at(result.counterparty_);
    if (result.payer_.empty() || result.counterparty_.empty() ||
        result.payer_ == result.counterparty_)
    {
        throw diagnostic("expected distinct, nonempty swap parties");
    }
    return result;
}

std::vector<state_value> states(const contract& trade)
{
    const auto& data = *trade.data_;
    const auto& code = *data.code_;
    if (code.events_.empty())
    {
        return {};
    }
    const std::vector<node_id>* current = &code.events_.front().before_;
    for (const auto& item : code.events_)
    {
        if (item.date_ > data.through_)
        {
            break;
        }
        current = &item.after_;
    }
    interpreter              eval(data);
    std::vector<state_value> result;
    result.reserve(code.states_.size());
    for (std::size_t i = 0; i < code.states_.size(); ++i)
    {
        result.push_back({code.states_[i].name_, eval.value((*current)[i])});
    }
    return result;
}

std::vector<requirement> requirements(const contract& trade)
{
    const auto&              data = *trade.data_;
    interpreter              eval(data);
    std::vector<requirement> result;
    for (const auto& item : data.active_)
    {
        requirement           row{item.payment_, {}, {}, {}};
        std::set<node_id>     seen;
        std::set<observation> observations;
        for (const auto& g : item.guards_)
        {
            row.conditions_.push_back(g.expected_ ? g.text_ : "not (" + g.text_ + ")");
            collect(data, g.test_, seen, observations);
        }
        collect(data, item.amount_, seen, observations);
        row.observations_.assign(observations.begin(), observations.end());
        if (item.guards_.empty())
        {
            row.known_amount_ = eval.value(item.amount_);
        }
        result.push_back(std::move(row));
    }
    return result;
}

advancement advance(const contract& trade, day through, const fixings& history)
{
    check_cutoff(*trade.data_, through);
    auto data      = std::make_shared<state>(*trade.data_);
    data->through_ = through;
    // Keep already published inputs even when a branch is still undecided.
    published(*data,
        through,
        history,
        [&](const fixing_key& key, double value) { data->known_.try_emplace(key, value); });
    interpreter            eval(*data);
    std::vector<cash_flow> due;
    auto                   consumed = [&](obligation& item)
    {
        auto& path = item.guards_;
        for (auto it = path.begin(); it != path.end(); ++it)
        {
            auto value = eval.value(it->test_);
            if (!value)
            {
                path.erase(path.begin(), it);
                return false;
            }
            if ((*value != 0) != it->expected_)
            {
                return true;
            }
        }
        path.clear();
        auto amount = eval.value(item.amount_);
        if (!amount || item.payment_.date_ > through)
        {
            return false;
        }
        due.push_back({item.payment_, *amount});
        return true;
    };
    auto pending = std::move(data->active_);
    data->active_.clear();
    for (auto& item : pending)
    {
        if (!consumed(item))
        {
            data->active_.push_back(std::move(item));
        }
    }
    std::stable_sort(due.begin(),
        due.end(),
        [](const auto& a, const auto& b) { return a.payment_.date_ < b.payment_.date_; });
    return {std::move(due), contract(data), {eval.missing_.begin(), eval.missing_.end()}};
}

explanation explain(const contract& trade, day through, const fixings& history)
{
    check_cutoff(*trade.data_, through);
    auto data        = *trade.data_;
    data.through_    = through;
    const auto& code = *data.code_;
    published(data,
        through,
        history,
        [&](const fixing_key& key, double value) { data.known_.try_emplace(key, value); });

    explanation result;
    interpreter eval(data);
    for (const auto& item : data.active_)
    {
        traced_payment        row{item.payment_, item.location_, {}, {}, {}};
        std::set<node_id>     seen;
        std::set<observation> reads;
        bool                  holds = true;
        for (const auto& g : item.guards_)
        {
            const auto value = eval.value(g.test_);
            trace(data, eval, g.test_, seen, reads);
            row.conditions_.push_back(
                {g.text_, g.expected_, value ? std::optional{*value != 0} : std::nullopt});
            if (!value || (*value != 0) != g.expected_)
            {
                holds = false;
                break;
            }
        }
        if (holds)
        {
            row.amount_ = eval.value(item.amount_);
            trace(data, eval, item.amount_, seen, reads);
        }
        row.reads_ = values(data, reads);
        result.payments_.push_back(std::move(row));
    }
    for (const auto& item : code.events_)
    {
        if (item.date_ > through)
        {
            break;
        }
        traced_event          row{item.date_, item.label_, {}, {}};
        std::set<node_id>     seen(item.before_.begin(), item.before_.end());
        std::set<observation> reads;
        for (std::size_t i = 0; i < code.states_.size(); ++i)
        {
            const auto before = eval.value(item.before_[i]);
            const auto after  = eval.value(item.after_[i]);
            trace(data, eval, item.after_[i], seen, reads);
            row.states_.push_back({code.states_[i].name_, before, after});
        }
        row.reads_ = values(data, reads);
        result.events_.push_back(std::move(row));
    }
    return result;
}

std::vector<fixing_conflict> find_conflicts(
    const contract& trade, day through, const fixings& history)
{
    const auto& data = *trade.data_;
    check_cutoff(data, through);
    std::map<fixing_key, fixing_conflict> found;
    published(data,
        through,
        history,
        [&](const fixing_key& key, double value)
        {
            auto it = data.known_.find(key);
            if (it == data.known_.end() || it->second == value ||
                (std::isnan(it->second) && std::isnan(value)))
            {
                return;
            }
            found.try_emplace(key, fixing_conflict{key, it->second, value});
        });
    std::vector<fixing_conflict> result;
    result.reserve(found.size());
    for (const auto& [key, conflict] : found)
    {
        result.push_back(conflict);
    }
    return result;
}

advancement advance_strict(const contract& trade, day through, const fixings& history)
{
    auto found = find_conflicts(trade, through, history);
    if (!found.empty())
    {
        const auto& first = found.front();
        throw diagnostic("conflicting fixing " + first.key_.index_ + "@" +
                         iso_date(first.key_.date_) + ": stored " + format(first.stored_) +
                         ", supplied " + format(first.supplied_) + " (" +
                         std::to_string(found.size()) + " in total)");
    }
    return xscript::advance(trade, through, history);
}

std::vector<cash_flow> evaluate(const contract& trade, const fixings& scenario)
{
    auto result = xscript::advance(trade, day::max(), scenario);
    if (!result.missing_.empty())
    {
        auto& key = result.missing_.front();
        throw diagnostic("missing fixing " + key.index_ + "@" + iso_date(key.date_));
    }
    return std::move(result.due_);
}
}  // namespace xscript
