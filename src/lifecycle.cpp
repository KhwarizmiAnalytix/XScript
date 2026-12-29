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
        auto& entry = cache_.at(id);
        if (!entry.visited_)
        {
            entry.value_   = compute(data_.code_->nodes_.at(id));
            entry.visited_ = true;
        }
        return entry.value_;
    }
    std::set<fixing_key> missing_;

private:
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
            return it->second;
        }
        case op::logical_and:
        case op::logical_or:
        {
            // The right side is not evaluated until the left one needs it.
            auto lhs = value(node.args_[0]);
            if (!lhs || (*lhs != 0) == (node.op_ == op::logical_or))
            {
                return lhs;
            }
            return value(node.args_[1]);
        }
        default:
        {
            double args[3]{};
            bool   known = true;
            for (unsigned i = 0; i < node.arity_; ++i)
            {
                // Visit every operand so all missing fixings are reported.
                auto arg = value(node.args_[i]);
                known    = known && arg.has_value();
                args[i]  = arg.value_or(0);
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

void collect(const state& data, node_id id, std::set<node_id>& seen, std::set<observation>& out)
{
    if (!seen.insert(id).second)
    {
        return;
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
    for (unsigned i = 0; i < node.arity_; ++i)
    {
        collect(data, node.args_[i], seen, out);
    }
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
