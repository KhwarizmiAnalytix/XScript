// SPDX-FileCopyrightText: Copyright (c) 2026 XSigma

#include "model.h"

#include <algorithm>

namespace xscript::detail
{
bool is_currency(std::string_view word)
{
    return word.size() == 3 &&
           std::ranges::all_of(word, [](char c) { return c >= 'A' && c <= 'Z'; });
}

unsigned arity(op operation)
{
    switch (operation)
    {
    case op::constant:
    case op::input:
    case op::observe:
        return 0;
    case op::logical_not:
    case op::absolute:
    case op::exponential:
    case op::logarithm:
    case op::square_root:
    case op::inverse:
    case op::state:
        return 1;
    case op::clamp:
    case op::select:
        return 3;
    default:
        return 2;
    }
}

std::optional<typed> result_type(op operation, std::span<const typed> args)
{
    if (args.size() != arity(operation) || args.empty())
    {
        return {};
    }
    const typed& a = args.front();
    const typed  number{value_type::number};
    const typed  boolean{value_type::boolean};
    const bool   all_boolean =
        std::ranges::all_of(args, [&](const typed& x) { return x == boolean; });
    if (operation == op::logical_and || operation == op::logical_or || operation == op::logical_not)
    {
        return all_boolean ? std::optional{boolean} : std::nullopt;
    }
    if (operation == op::state)
    {
        return a;
    }
    if (operation == op::select)
    {
        return a == boolean && args[1] == args[2] ? std::optional{args[1]} : std::nullopt;
    }
    if (std::ranges::any_of(args, [](const typed& x) { return x.type_ == value_type::boolean; }))
    {
        return {};
    }
    const bool same = std::ranges::all_of(args, [&](const typed& x) { return x == a; });
    switch (operation)
    {
    case op::add:
    case op::subtract:
    case op::minimum:
    case op::maximum:
    case op::absolute:
    case op::clamp:
        return same ? std::optional{a} : std::nullopt;
    case op::less:
    case op::less_equal:
    case op::greater:
    case op::greater_equal:
    case op::equal:
    case op::not_equal:
        return same ? std::optional{boolean} : std::nullopt;
    case op::multiply:
        if (a == number)
        {
            return args[1];
        }
        return args[1] == number ? std::optional{a} : std::nullopt;
    case op::divide:
        if (args[1] == number)
        {
            return a;
        }
        return same ? std::optional{number} : std::nullopt;
    case op::exponential:
    case op::logarithm:
    case op::square_root:
    case op::power:
        return same && a == number ? std::optional{number} : std::nullopt;
    case op::convert:
        // Forward direction only: the amount is in the quote's base currency.
        if (a.type_ == value_type::money && args[1].type_ == value_type::fx_rate &&
            a.unit_.currency_ == args[1].unit_.currency_)
        {
            return typed{value_type::money, {args[1].unit_.quote_currency_, {}}};
        }
        return {};
    case op::inverse:
        if (a.type_ == value_type::fx_rate)
        {
            return typed{value_type::fx_rate, {a.unit_.quote_currency_, a.unit_.currency_}};
        }
        return {};
    default:
        return {};
    }
}
}  // namespace xscript::detail
