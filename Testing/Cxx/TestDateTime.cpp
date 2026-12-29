// SPDX-FileCopyrightText: Copyright (c) 2026 XSigma

// The DateTime adapter, and a scripted schedule expanded through it.

#include "TestSupport.h"
#include "calendar/calendar.h"
#include "xscript/datetime.h"

#include <exception>

namespace ts = xscript;
using ts::testing::on;
using ts::testing::rejects;
using ts::testing::require;

int main()
{
    try
    {
        datetime::calendar::register_calendar("XS",
            datetime::calendar::from_holidays(
                datetime::weekend_enum::SATURDAY_SUNDAY, {datetime::date(2028, 4, 5)}));
        const ts::datetime_reference_data data;

        require(data.business_days("XS", on("2028-04-03"), on("2028-04-07")) ==
                    std::vector<ts::day>{
                        on("2028-04-03"), on("2028-04-04"), on("2028-04-06"), on("2028-04-07")},
            "holiday skipped");
        require(data.shift("XS", on("2028-04-04"), 1) == on("2028-04-06") &&
                    data.shift("XS", on("2028-04-06"), -1) == on("2028-04-04") &&
                    data.shift("XS", on("2028-04-05"), 0) == on("2028-04-06"),
            "shift");
        // Modified following, stepping from the start so month ends do not drift.
        require(data.periodic("XS", on("2028-01-31"), on("2028-04-30"), "1M") ==
                    std::vector<ts::day>{on("2028-02-29"), on("2028-03-31"), on("2028-04-28")},
            "month ends");
        require(data.periodic("XS", on("2028-01-05"), on("2028-07-05"), "3M") ==
                    std::vector<ts::day>{on("2028-04-06"), on("2028-07-05")},
            "quarterly");
        rejects(
            [&] { data.business_days("NOPE", on("2028-04-03"), on("2028-04-07")); }, "DateTime:");

        auto trade =
            ts::bind(ts::parse("language 2 trade T(a: Party, b: Party, c: Calendar) { "
                               "schedule q = periodic(2028-01-05, 2028-07-05, 3M, c) "
                               "on q { pay a -> b on lag(event_date, 2, c) amount EUR 1 } }"),
                {{"a", "A"}, {"b", "B"}, {"c", "XS"}},
                data);
        const auto flows = ts::evaluate(trade, {});
        require(flows.size() == 2 && flows[0].payment_.date_ == on("2028-04-10") &&
                    flows[1].payment_.date_ == on("2028-07-07"),
            "scripted schedule");
        std::cout << "DateTime adapter checks passed\n";
        return 0;
    }
    catch (const std::exception& e)
    {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
