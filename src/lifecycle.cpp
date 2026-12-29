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
    return {{data.terms_.at(node.name_), node.fixing_}, node.available_};
}

double calculate(const expression& node, double lhs, double rhs)
{
    switch (node.op_)
    {
    case op::ADD:
        return lhs + rhs;
    case op::SUBTRACT:
        return lhs - rhs;
    case op::MULTIPLY:
        return lhs * rhs;
    case op::DIVIDE:
        if (rhs == 0)
        {
            throw diagnostic(node.location_ + "division by zero");
        }
        return lhs / rhs;
    case op::LT:
        return lhs < rhs;
    case op::LE:
        return lhs <= rhs;
    case op::GT:
        return lhs > rhs;
    case op::GE:
        return lhs >= rhs;
    case op::EQ:
        return lhs == rhs;
    case op::NE:
        return lhs != rhs;
    default:
        throw std::logic_error("expected binary operation");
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
        case op::CONSTANT:
            return node.value_;
        case op::INPUT:
            return data_.numbers_.at(node.name_);
        case op::OBSERVE:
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
            return it->second;
        }
        default:
        {
            auto lhs = value(node.left_);
            auto rhs = value(node.right_);
            if (!lhs || !rhs)
            {
                return {};
            }
            double result = calculate(node, *lhs, *rhs);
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
        if (node.op_ != op::OBSERVE || node.available_ > through)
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
    if (node.op_ == op::OBSERVE)
    {
        auto obs = request(data, node);
        if (obs.available_ > data.through_ || !data.known_.contains(obs.key_))
        {
            out.insert(std::move(obs));
        }
    }
    else if (node.op_ != op::CONSTANT && node.op_ != op::INPUT)
    {
        collect(data, node.left_, seen, out);
        collect(data, node.right_, seen, out);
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

contract bind(const script& source, const terms& inputs)
{
    if (source.is_swap())
    {
        throw diagnostic("standalone swaps require the Instruments adapter (make_swap)");
    }
    auto data    = std::make_shared<detail::state>();
    data->code_  = source.code_;
    data->terms_ = inputs;
    for (const auto& [name, type] : source.code_->parameters_)
    {
        auto it = inputs.find(name);
        if (it == inputs.end() || it->second.empty())
        {
            throw diagnostic("missing parameter '" + name + "'");
        }
        if (type == kind::NUMBER || type == kind::POSITIVE_NUMBER)
        {
            double value = parse_number(it->second);
            if (type == kind::POSITIVE_NUMBER && value <= 0)
            {
                throw diagnostic(name + " must be positive");
            }
            data->numbers_.emplace(name, value);
        }
    }
    for (const auto& [name, value] : inputs)
    {
        if (!source.code_->parameters_.contains(name))
        {
            throw diagnostic("unexpected parameter '" + name + "'");
        }
    }
    data->active_ = source.code_->payments_;
    for (auto& item : data->active_)
    {
        auto& p     = item.payment_;
        p.payer_    = inputs.at(p.payer_);
        p.receiver_ = inputs.at(p.receiver_);
        if (p.payer_ == p.receiver_)
        {
            throw diagnostic("payer and receiver must differ");
        }
    }
    // Eliminate conditions fully determined by the booking terms.
    return xscript::advance(contract(data), day::min(), {}).remaining_;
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
