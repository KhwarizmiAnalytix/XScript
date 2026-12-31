// SPDX-FileCopyrightText: Copyright (c) 2026 XSigma

#pragma once

#include "ir/resolver/swap.h"
#include "ir/swap.h"
#include "xscript/xscript.h"

namespace xscript
{
/// Register the convention calendars with DateTime before calling this adapter.
inline instruments::ir::swap make_swap(const script& code, const terms& parties)
{
    auto                            swap = code.bind_swap(parties);
    instruments::ir::values_per_leg notionals, quotes;
    for (const auto& leg : swap.legs_)
    {
        notionals.emplace_back(leg.notional_);
        quotes.emplace_back(leg.quote_);
    }
    instruments::ir::swap trade(swap.convention_,
        datetime::date(swap.start_),
        datetime::tenor(swap.tenor_),
        notionals,
        quotes,
        instruments::ir::pay_receive_enum::PAY,
        std::nullopt,
        swap.payer_,
        swap.counterparty_);
    for (std::size_t i = 0; i < swap.legs_.size(); ++i)
    {
        if (trade.legs().at(i).currency_.to_string() != swap.legs_[i].currency_)
        {
            throw diagnostic(
                "currency differs from swap convention on leg " + std::to_string(i + 1));
        }
    }
    return trade;
}
}  // namespace xscript
