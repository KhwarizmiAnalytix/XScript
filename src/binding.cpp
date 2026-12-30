// SPDX-FileCopyrightText: Copyright (c) 2026 XSigma

#include "model.h"

#include <algorithm>

namespace xscript
{
namespace
{
using namespace detail;

bool digit(char c)
{
    return c >= '0' && c <= '9';
}

bool observable_type(kind type)
{
    return type == kind::INDEX || type >= kind::EQUITY;
}

bool valid_tenor(std::string_view text)
{
    return text.size() >= 2 && text.size() <= 6 && text.front() != '0' &&
           std::string_view("DWMY").find(text.back()) != std::string_view::npos &&
           std::ranges::all_of(text.substr(0, text.size() - 1), digit);
}

// Ids are part of the canonical key, so separators are not allowed in them.
bool valid_id(std::string_view text)
{
    return text.size() <= 128 && std::ranges::all_of(text,
                                     [](char c)
                                     {
                                         return digit(c) || (c >= 'a' && c <= 'z') ||
                                                (c >= 'A' && c <= 'Z') || c == '_' || c == '.' ||
                                                c == '-';
                                     });
}

// A literal unit or tenor, or the value bound to the parameter it names.
std::string resolve(const std::string& text, const program& code, const terms& inputs, kind type)
{
    auto found = code.parameters_.find(text);
    return found != code.parameters_.end() && found->second.type_ == type ? inputs.at(text) : text;
}

ir::observable describe(
    const program& code, const terms& inputs, const parameter& declared, const std::string& id)
{
    ir::observable result;
    result.id_             = id;
    result.currency_       = resolve(declared.currency_, code, inputs, kind::CURRENCY);
    result.quote_currency_ = resolve(declared.quote_, code, inputs, kind::CURRENCY);
    result.tenor_          = resolve(declared.tenor_, code, inputs, kind::TENOR);
    result.category_       = declared.category_;
    switch (declared.type_)
    {
    case kind::EQUITY:
        result.kind_ = ir::observable_kind::equity;
        break;
    case kind::FX_PAIR:
        result.kind_ = ir::observable_kind::fx;
        break;
    case kind::RATE_INDEX:
        result.kind_ = ir::observable_kind::rate;
        break;
    case kind::CMS_RATE:
        result.kind_ = ir::observable_kind::cms;
        break;
    case kind::EXTERNAL:
        result.kind_ = ir::observable_kind::external;
        break;
    default:
        result.kind_ = ir::observable_kind::index;
        break;
    }
    return result;
}

void check_value(const std::string& name,
    const parameter&                declared,
    const program&                  code,
    const terms&                    inputs,
    std::map<std::string, double>&  numbers)
{
    const auto& text    = inputs.at(name);
    auto        invalid = [&](const std::string& expected)
    { throw diagnostic(name + " must be " + expected + ", got '" + text + "'"); };
    switch (declared.type_)
    {
    case kind::NUMBER:
    case kind::POSITIVE_NUMBER:
    case kind::INTEGER:
    case kind::FX_VALUE:
    {
        double value = parse_number(text);
        if (declared.type_ == kind::INTEGER &&
            !std::ranges::all_of(text.substr(text.starts_with('-') ? 1 : 0), digit))
        {
            invalid("an integer");
        }
        if ((declared.type_ == kind::POSITIVE_NUMBER || declared.type_ == kind::FX_VALUE) &&
            value <= 0)
        {
            throw diagnostic(name + " must be positive");
        }
        numbers.emplace(name, value);
        break;
    }
    case kind::BOOLEAN:
        if (text != "true" && text != "false")
        {
            invalid("true or false");
        }
        numbers.emplace(name, text == "true" ? 1 : 0);
        break;
    case kind::MONEY:
    {
        auto currency = resolve(declared.currency_, code, inputs, kind::CURRENCY);
        if (text.size() < 5 || text.compare(0, 4, currency + " ") != 0)
        {
            invalid("'" + currency + " <amount>'");
        }
        numbers.emplace(name, parse_number(std::string_view(text).substr(4)));
        break;
    }
    case kind::DATE:
        parse_date(text);
        break;
    case kind::CALENDAR:
    case kind::BUSINESS_DAY_CONVENTION:
    case kind::DAY_COUNT:
        // The reference data that reads the name validates it.
        if (text.size() > 128 || text.find_first_of("\"\n") != std::string::npos)
        {
            invalid("a calendar, convention or day count name");
        }
        break;
    case kind::TENOR:
        if (!valid_tenor(text))
        {
            invalid("a tenor such as 3M or 10Y");
        }
        break;
    case kind::CURRENCY:
        if (!is_currency(text))
        {
            invalid("a three-letter currency code");
        }
        break;
    default:
        if (code.language_ > 1 && observable_type(declared.type_) && !valid_id(text))
        {
            invalid("an identifier of letters, digits, '.', '_' or '-'");
        }
        break;
    }
}

// Substitute bound dates and currencies, then repeat the checks parse deferred.
std::shared_ptr<const program> instantiate(const program& source, const terms& inputs)
{
    auto result = std::make_shared<program>(source);
    auto unit   = [&](std::string& text) { text = resolve(text, source, inputs, kind::CURRENCY); };
    for (const auto& refs : source.date_refs_)
    {
        auto& node = result->nodes_[refs.node_];
        if (!refs.fixing_.empty())
        {
            node.fixing_ = parse_date(inputs.at(refs.fixing_));
        }
        node.available_ =
            refs.available_.empty() ? node.available_ : parse_date(inputs.at(refs.available_));
    }
    for (auto& node : result->nodes_)
    {
        unit(node.unit_.currency_);
        unit(node.unit_.quote_currency_);
        if (node.type_ == value_type::fx_rate && node.unit_.currency_ == node.unit_.quote_currency_)
        {
            throw diagnostic(node.location_ + "FX rate needs two different currencies");
        }
        if (node.op_ == op::observe && node.available_ < node.fixing_)
        {
            throw diagnostic(node.location_ + "publication precedes fixing");
        }
        // Operands come first, so one pass is enough.
        for (unsigned i = 0; i < node.arity_; ++i)
        {
            node.available_ =
                i == 0 ? result->nodes_[node.args_[0]].available_
                       : std::max(node.available_, result->nodes_[node.args_[i]].available_);
        }
    }
    for (auto& variable : result->states_)
    {
        unit(variable.unit_.currency_);
    }
    for (auto& item : result->payments_)
    {
        if (!item.date_ref_.empty())
        {
            item.payment_.date_ = parse_date(inputs.at(item.date_ref_));
        }
        unit(item.payment_.currency_);
        day available = result->nodes_[item.amount_].available_;
        for (const auto& condition : item.guards_)
        {
            available = std::max(available, result->nodes_[condition.test_].available_);
        }
        if (available > item.payment_.date_)
        {
            throw diagnostic(item.location_ + "payment on " + iso_date(item.payment_.date_) +
                             " depends on information available " + iso_date(available));
        }
    }
    return result;
}

std::shared_ptr<detail::state> bound_state(const std::shared_ptr<const program>& source,
    const terms&                                                                 inputs,
    const reference_data*                                                        calendars)
{
    const auto& code = *source;
    auto        data = std::make_shared<detail::state>();
    for (const auto& [name, declared] : code.parameters_)
    {
        auto it = inputs.find(name);
        if (it == inputs.end() || it->second.empty())
        {
            throw diagnostic("missing parameter '" + name + "'");
        }
        if (declared.type_ == kind::CURRENCY || declared.type_ == kind::TENOR)
        {
            check_value(name, declared, code, inputs, data->numbers_);
        }
    }
    for (const auto& [name, value] : inputs)
    {
        if (!code.parameters_.contains(name))
        {
            throw diagnostic("unexpected parameter '" + name + "'");
        }
    }
    auto observables = std::make_shared<std::map<std::string, ir::observable>>();
    for (const auto& [name, declared] : code.parameters_)
    {
        check_value(name, declared, code, inputs, data->numbers_);
        if (observable_type(declared.type_))
        {
            observables->emplace(name, describe(code, inputs, declared, inputs.at(name)));
        }
    }
    // A party that holds a right is observed for its decisions.
    for (const auto& [name, declared] : code.parameters_)
    {
        if (declared.type_ == kind::PARTY)
        {
            ir::observable right;
            right.kind_ = ir::observable_kind::exercise;
            right.id_   = inputs.at(name);
            observables->emplace(name, std::move(right));
        }
    }
    data->observables_ = std::move(observables);
    if (code.language_ == 1)
    {
        data->code_ = source;
    }
    else if (code.dynamic_)
    {
        const booking bound{inputs, calendars};
        data->code_ = instantiate(parse_program(code.source_, code.file_, &bound), inputs);
    }
    else
    {
        data->code_ = instantiate(code, inputs);
    }
    data->active_ = data->code_->payments_;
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
    return data;
}
}  // namespace

contract bind(const script& source, const terms& inputs)
{
    if (source.is_swap())
    {
        throw diagnostic("standalone swaps require the Instruments adapter (make_swap)");
    }
    // Eliminate conditions fully determined by the booking terms.
    return xscript::advance(contract(bound_state(source.code_, inputs, nullptr)), day::min(), {})
        .remaining_;
}

contract bind(const script& source, const terms& inputs, const reference_data& calendars)
{
    if (source.is_swap())
    {
        throw diagnostic("standalone swaps require the Instruments adapter (make_swap)");
    }
    return xscript::advance(contract(bound_state(source.code_, inputs, &calendars)), day::min(), {})
        .remaining_;
}
}  // namespace xscript
