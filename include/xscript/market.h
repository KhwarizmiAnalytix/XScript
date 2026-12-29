// SPDX-FileCopyrightText: Copyright (c) 2026 XSigma

#pragma once

#include "date.h"
#include "fixing/fixing_series.h"
#include "xscript/ir.h"

#include <functional>

namespace xscript
{
/// The series holding an observable's published values, or null. The mapping
/// from observable identity to market index is the caller's decision.
using series_lookup = std::function<const market::fixing_series*(const ir::observable&)>;

/// Fixings of the contract's observations from Market series, for dates
/// published by the cutoff. A date without a publication is left missing:
/// nothing is carried forward.
inline fixings market_fixings(const contract& trade, const series_lookup& series, day through)
{
    fixings result;
    for (const auto& slot : ir::inspect(trade).slots_)
    {
        if (slot.available_ > through)
        {
            continue;
        }
        if (const auto* found = series(slot.observable_))
        {
            if (const auto value = found->value(datetime::date(slot.fixing_)))
            {
                result.emplace(slot.key(), *value);
            }
        }
    }
    return result;
}
}  // namespace xscript
