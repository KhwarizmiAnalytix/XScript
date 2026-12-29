// SPDX-FileCopyrightText: Copyright (c) 2026 XSigma

#include "TestSupport.h"
#include "xscript/market.h"

#include <exception>

namespace ts = xscript;
using ts::testing::on;
using ts::testing::require;

int main()
{
    try
    {
        const auto trade = ts::bind(
            ts::testing::snippet("pay a -> b on 2028-01-07 amount EUR 1 * "
                                 "observe(x, 2028-01-05) + EUR 1 * observe(x, 2028-01-06)\n"),
            ts::testing::booking_terms());
        const market::fixing_series series({{datetime::date(on("2028-01-05")), 7.0}});
        const auto                  lookup = [&](const ts::ir::observable& item)
        { return item.id_ == "X" ? &series : nullptr; };

        const auto found = ts::market_fixings(trade, lookup, on("2028-01-07"));
        require(found == ts::fixings{{{"X", on("2028-01-05")}, 7.0}}, "no forward fill");
        require(ts::market_fixings(trade, lookup, on("2028-01-04")).empty(), "cutoff");
        const auto step = ts::advance(trade, on("2028-01-07"), found);
        require(step.due_.empty() && step.missing_.size() == 1, "the gap stays visible");
        std::cout << "Market adapter checks passed\n";
        return 0;
    }
    catch (const std::exception& e)
    {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
