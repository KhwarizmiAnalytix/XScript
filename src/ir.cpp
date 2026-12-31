// SPDX-FileCopyrightText: Copyright (c) 2026 XSigma

#include "model.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <set>
#include <tuple>

namespace xscript::ir
{
namespace
{
constexpr std::string_view operation_names[] = {"constant",
    "input",
    "observe",
    "add",
    "subtract",
    "multiply",
    "divide",
    "less",
    "less_equal",
    "greater",
    "greater_equal",
    "equal",
    "not_equal",
    "and",
    "or",
    "not",
    "min",
    "max",
    "abs",
    "clamp",
    "exp",
    "log",
    "sqrt",
    "pow",
    "convert",
    "inverse",
    "select",
    "state"};
constexpr std::string_view type_names[]      = {"number", "money", "fx_rate", "boolean"};
constexpr std::string_view kind_names[]      = {
    "index", "equity", "fx", "rate", "cms", "external", "exercise"};

std::string number(double value)
{
    char buffer[32];
    auto result = std::to_chars(buffer, buffer + sizeof(buffer), value);
    return {buffer, result.ptr};
}

// Booking strings are free text in version 1, so quote them.
std::string quoted_text(std::string_view text)
{
    std::string result = "\"";
    for (char c : text)
    {
        if (c == '"' || c == '\\')
        {
            result += '\\';
        }
        if (c == '\n')
        {
            result += "\\n";
        }
        else
        {
            result += c;
        }
    }
    return result + '"';
}

[[noreturn]] void invalid(const std::string& reason)
{
    throw diagnostic("invalid contract IR: " + reason);
}
}  // namespace

std::string observable::key() const
{
    switch (kind_)
    {
    case observable_kind::index:
        return id_;
    case observable_kind::equity:
        return "equity:" + currency_ + ":" + id_;
    case observable_kind::fx:
        return "fx:" + currency_ + "/" + quote_currency_ + ":" + id_;
    case observable_kind::rate:
        return "rate:" + currency_ + ":" + tenor_ + ":" + id_;
    case observable_kind::cms:
        return "cms:" + currency_ + ":" + tenor_ + ":" + id_;
    case observable_kind::external:
        return "external:" + category_ + ":" + id_;
    case observable_kind::exercise:
        return "exercise:" + id_;
    }
    return id_;
}

contract_ir inspect(const contract& trade)
{
    const auto& data = *trade.data_;
    const auto& code = *data.code_;
    contract_ir result;
    result.name_     = code.name_;
    result.language_ = code.language_;
    if (data.through_ != day::min())
    {
        result.through_ = data.through_;
    }

    // Keep what unpaid obligations reach. Ids already place operands first.
    std::vector<bool> used(code.nodes_.size());
    for (const auto& item : data.active_)
    {
        used[item.amount_] = true;
        for (const auto& g : item.guards_)
        {
            used[g.test_] = true;
        }
    }
    for (auto id = code.nodes_.size(); id-- > 0;)
    {
        for (unsigned i = 0; used[id] && i < code.nodes_[id].arity_; ++i)
        {
            used[code.nodes_[id].args_[i]] = true;
        }
    }

    using identity = std::tuple<std::string, day, day>;
    std::map<identity, const detail::expression*> observed;
    auto identify = [&](const detail::expression& node) -> identity
    { return {data.observables_->at(node.name_).key(), node.fixing_, node.available_}; };
    for (std::size_t id = 0; id < code.nodes_.size(); ++id)
    {
        if (used[id] && code.nodes_[id].op_ == operation::observe)
        {
            observed.try_emplace(identify(code.nodes_[id]), &code.nodes_[id]);
        }
    }
    std::map<identity, std::size_t> slots;
    for (const auto& [key, source] : observed)
    {
        slot entry{data.observables_->at(source->name_), source->fixing_, source->available_, {}};
        // The lifecycle admits a value only once a use has published it.
        // Projecting future cash must reuse it even for a later publication.
        if (auto it = data.known_.find(entry.key()); it != data.known_.end())
        {
            entry.known_ = it->second;
        }
        slots.emplace(key, result.slots_.size());
        result.slots_.push_back(std::move(entry));
    }

    std::vector<std::size_t> moved(code.nodes_.size());
    for (std::size_t id = 0; id < code.nodes_.size(); ++id)
    {
        if (!used[id])
        {
            continue;
        }
        const auto& source = code.nodes_[id];
        node entry{source.op_, source.type_, source.unit_, source.value_, {}, {}, {}, source.span_};
        for (unsigned i = 0; i < source.arity_; ++i)
        {
            entry.operands_.push_back(moved[source.args_[i]]);
        }
        if (source.op_ == operation::observe)
        {
            entry.slot_ = slots.at(identify(source));
        }
        else if (source.op_ == operation::state)
        {
            entry.parameter_ = source.name_;
            entry.value_     = source.value_;
        }
        else if (source.op_ == operation::input)
        {
            entry.parameter_ = source.name_;
            entry.value_     = data.numbers_.at(source.name_);
        }
        moved[id] = result.nodes_.size();
        result.nodes_.push_back(std::move(entry));
    }
    std::set<std::size_t> unpaid;
    for (const auto& item : data.active_)
    {
        payment_rule rule{
            item.payment_, moved[item.amount_], {}, item.instruction_, item.occurrence_};
        for (const auto& g : item.guards_)
        {
            rule.conditions_.push_back({moved[g.test_], g.expected_});
        }
        unpaid.insert(item.payment_.id_);
        result.payments_.push_back(std::move(rule));
    }
    for (const auto& variable : code.states_)
    {
        result.states_.push_back({variable.name_, variable.type_, variable.unit_});
    }
    auto reachable = [&](const std::vector<std::size_t>& ids)
    {
        std::vector<std::optional<std::size_t>> nodes;
        nodes.reserve(ids.size());
        for (auto id : ids)
        {
            nodes.push_back(used[id] ? std::optional{moved[id]} : std::nullopt);
        }
        return nodes;
    };
    for (const auto& source : code.events_)
    {
        event entry{source.date_,
            source.occurrence_,
            source.label_,
            reachable(source.before_),
            reachable(source.after_),
            {}};
        for (auto id : source.payments_)
        {
            if (unpaid.contains(id))
            {
                entry.payment_ids_.push_back(id);
            }
        }
        const bool relevant =
            !entry.payment_ids_.empty() ||
            std::ranges::any_of(entry.after_, [](const auto& x) { return x.has_value(); });
        if (!result.payments_.empty() && relevant)
        {
            result.events_.push_back(std::move(entry));
        }
    }
    return result;
}

void validate(const contract_ir& representation)
{
    if (representation.schema_version_ != kSchemaVersion)
    {
        invalid("unsupported schema version " + std::to_string(representation.schema_version_));
    }
    const auto& nodes = representation.nodes_;
    for (std::size_t id = 0; id < nodes.size(); ++id)
    {
        const auto& node = nodes[id];
        const auto  at   = "node " + std::to_string(id) + " ";
        if (node.op_ > operation::state || node.type_ > value_type::boolean)
        {
            invalid(at + "has an unknown operation or type");
        }
        if (node.operands_.size() != detail::arity(node.op_))
        {
            invalid(at + "has the wrong operand count");
        }
        if (node.slot_.has_value() != (node.op_ == operation::observe) ||
            (node.slot_ && *node.slot_ >= representation.slots_.size()))
        {
            invalid(at + "has a bad observation slot");
        }
        if (!std::isfinite(node.value_))
        {
            invalid(at + "has a non-finite value");
        }
        if (node.slot_)
        {
            const auto&   observed = representation.slots_[*node.slot_].observable_;
            detail::typed expected{value_type::number};
            if (observed.kind_ == observable_kind::equity)
            {
                expected = {value_type::money, {observed.currency_, {}}};
            }
            else if (observed.kind_ == observable_kind::exercise)
            {
                expected = {value_type::boolean};
            }
            else if (observed.kind_ == observable_kind::fx)
            {
                expected = {value_type::fx_rate, {observed.currency_, observed.quote_currency_}};
            }
            if (detail::typed{node.type_, node.unit_} != expected)
            {
                invalid(at + "does not have the type of its observable");
            }
        }
        std::vector<detail::typed> args;
        for (auto operand : node.operands_)
        {
            if (operand >= id)
            {
                invalid(at + "refers forward");
            }
            args.push_back({nodes[operand].type_, nodes[operand].unit_});
        }
        const detail::typed declared{node.type_, node.unit_};
        if (!args.empty() && detail::result_type(node.op_, args) != declared)
        {
            invalid(at + "has inconsistent types or units");
        }
        const bool currency = !node.unit_.currency_.empty();
        const bool quote    = !node.unit_.quote_currency_.empty();
        if (currency != (node.type_ == value_type::money || node.type_ == value_type::fx_rate) ||
            quote != (node.type_ == value_type::fx_rate))
        {
            invalid(at + "has a unit that does not match its type");
        }
    }
    for (const auto& item : representation.events_)
    {
        if (item.before_.size() != representation.states_.size() ||
            item.after_.size() != representation.states_.size())
        {
            invalid("an event needs one entry per state variable");
        }
        for (const auto* side : {&item.before_, &item.after_})
        {
            for (std::size_t i = 0; i < side->size(); ++i)
            {
                const auto node = (*side)[i];
                if (node && (*node >= nodes.size() ||
                                nodes[*node].type_ != representation.states_[i].type_ ||
                                nodes[*node].unit_ != representation.states_[i].unit_))
                {
                    invalid("an event refers to a node that is not its state");
                }
            }
        }
    }
    std::set<std::size_t> ids;
    for (const auto& rule : representation.payments_)
    {
        if (!ids.insert(rule.payment_.id_).second)
        {
            invalid("duplicate payment id");
        }
        if (rule.amount_ >= nodes.size() || nodes[rule.amount_].type_ != value_type::money ||
            nodes[rule.amount_].unit_.currency_ != rule.payment_.currency_)
        {
            invalid("payment amount must be money in the payment currency");
        }
        for (const auto& test : rule.conditions_)
        {
            if (test.node_ >= nodes.size() || nodes[test.node_].type_ != value_type::boolean)
            {
                invalid("condition must be Boolean");
            }
        }
    }
}

std::string dump(const contract_ir& representation)
{
    validate(representation);
    std::string out = "xscript-ir " + std::to_string(representation.schema_version_) +
                      " language " + std::to_string(representation.language_) + "\ntrade " +
                      quoted_text(representation.name_) + " through " +
                      (representation.through_ ? iso_date(*representation.through_) : "-") + "\n";
    for (std::size_t i = 0; i < representation.slots_.size(); ++i)
    {
        const auto& entry = representation.slots_[i];
        out += "slot " + std::to_string(i) + " " +
               std::string(kind_names[static_cast<std::size_t>(entry.observable_.kind_)]) + " " +
               quoted_text(entry.observable_.key()) + " " + iso_date(entry.fixing_) + " " +
               iso_date(entry.available_) + " " + (entry.known_ ? number(*entry.known_) : "-") +
               "\n";
    }
    for (std::size_t i = 0; i < representation.nodes_.size(); ++i)
    {
        const auto& node = representation.nodes_[i];
        out += "node " + std::to_string(i) + " " +
               std::string(operation_names[static_cast<std::size_t>(node.op_)]) + " " +
               std::string(type_names[static_cast<std::size_t>(node.type_)]);
        if (!node.unit_.currency_.empty())
        {
            out += " " + node.unit_.currency_;
        }
        if (!node.unit_.quote_currency_.empty())
        {
            out += "/" + node.unit_.quote_currency_;
        }
        if (node.op_ == operation::constant || node.op_ == operation::input ||
            node.op_ == operation::state)
        {
            out += " " + quoted_text(node.parameter_) + " " + number(node.value_);
        }
        if (node.slot_)
        {
            out += " slot " + std::to_string(*node.slot_);
        }
        for (auto operand : node.operands_)
        {
            out += " %" + std::to_string(operand);
        }
        out += '\n';
    }
    for (const auto& rule : representation.payments_)
    {
        const auto& p = rule.payment_;
        out += "pay " + std::to_string(p.id_) + " " + iso_date(p.date_) + " " +
               quoted_text(p.payer_) + " " + quoted_text(p.receiver_) + " " + p.currency_ + " %" +
               std::to_string(rule.amount_);
        for (const auto& test : rule.conditions_)
        {
            out += (test.expected_ ? " if %" : " unless %") + std::to_string(test.node_);
        }
        out += '\n';
    }
    auto list = [](const std::vector<std::optional<std::size_t>>& nodes)
    {
        std::string text;
        for (const auto& node : nodes)
        {
            text += node ? " %" + std::to_string(*node) : std::string(" -");
        }
        return text;
    };
    for (const auto& variable : representation.states_)
    {
        out += "state " + quoted_text(variable.name_) + " " +
               std::string(type_names[static_cast<std::size_t>(variable.type_)]) + " " +
               quoted_text(variable.unit_.currency_) + '\n';
    }
    for (const auto& item : representation.events_)
    {
        out += "event " + iso_date(item.date_) + " " + std::to_string(item.occurrence_) + " " +
               quoted_text(item.label_) + " before" + list(item.before_) + " after" +
               list(item.after_) + " pays";
        for (auto id : item.payment_ids_)
        {
            out += " " + std::to_string(id);
        }
        out += '\n';
    }
    return out;
}

std::string fingerprint(const contract_ir& representation)
{
    std::uint64_t hash = 14695981039346656037ULL;
    for (unsigned char c : dump(representation))
    {
        hash = (hash ^ c) * 1099511628211ULL;
    }
    std::string result(16, '0');
    for (auto i = result.size(); i-- > 0; hash >>= 4U)
    {
        result[i] = "0123456789abcdef"[hash & 15U];
    }
    return result;
}

fixings supply(const contract& trade, const observation_provider& provider, day through)
{
    fixings              result;
    std::set<fixing_key> asked;
    for (const auto& request : inspect(trade).slots_)
    {
        if (request.available_ > through || !asked.insert(request.key()).second)
        {
            continue;
        }
        if (auto value = provider.value(request))
        {
            result.emplace(request.key(), *value);
        }
    }
    return result;
}
}  // namespace xscript::ir
