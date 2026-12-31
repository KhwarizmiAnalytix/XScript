// SPDX-FileCopyrightText: Copyright (c) 2026 XSigma

// The DateTime adapter, and a scripted schedule expanded through it.

#include "TestSupport.h"
#include "calendar/calendar.h"
#include "xscript/datetime.h"
#include "xscript/record.h"

#include <cmath>
#include <exception>
#include <fstream>
#include <iterator>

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
        // Strings go to DateTime's from_string: conventions, lags and day counts.
        datetime::calendar::register_calendar("XE",
            datetime::calendar::from_holidays(datetime::weekend_enum::SATURDAY_SUNDAY,
                {datetime::date(2028, 4, 14),
                    datetime::date(2028, 4, 17),
                    datetime::date(2028, 5, 1)}));
        require(data.adjust("FOLLOWING,XE", on("2028-04-30")) == on("2028-05-02") &&
                    data.adjust("MODFOLLOWING,XE", on("2028-04-30")) == on("2028-04-28") &&
                    data.adjust("2BD,XE", on("2028-04-28")) == on("2028-05-03") &&
                    data.adjust("-2BD,XE", on("2028-05-03")) == on("2028-04-28") &&
                    data.adjust("NONE", on("2028-04-30")) == on("2028-04-30"),
            "rules");
        require(data.year_fraction("ACT/360", on("2027-04-30"), on("2027-07-30")) == 91.0 / 360,
            "day count");
        rejects([&] { data.adjust("SIDEWAYS,XE", on("2028-04-30")); }, "DateTime:");
        rejects([&] { data.year_fraction("ACT/999", on("2028-01-01"), on("2028-02-01")); },
            "DateTime:");

        std::ifstream     file("Examples/AutocallNote.trade");
        const std::string source{std::istreambuf_iterator<char>{file}, {}};
        ts::terms         terms{{"issuer", "A"},
                    {"holder", "B"},
                    {"index", "SX5E"},
                    {"notional", "EUR 1000000"},
                    {"coupon", "0.08"},
                    {"start", "2027-04-30"},
                    {"maturity", "2028-04-30"},
                    {"roll", "MODFOLLOWING,XE"},
                    {"pay_lag", "2BD,XE"},
                    {"day_count", "ACT/360"}};
        const auto        note  = ts::bind(ts::parse(source), terms, data);
        const auto        level = [](const char* date, double value)
        { return std::pair{ts::fixing_key{"equity:EUR:SX5E", on(date)}, value}; };
        const auto paid = ts::evaluate(note,
            {level("2027-04-30", 100),
                level("2027-07-30", 95),
                level("2027-10-29", 65),
                level("2028-01-31", 105)});
        require(paid.size() == 3 && paid[0].payment_.date_ == on("2027-08-03") &&
                    std::abs(paid[0].amount_ - 80000 * 91.0 / 360) < 1e-6 &&
                    paid[1].payment_.date_ == on("2028-02-02") &&
                    std::abs(paid[1].amount_ - 80000 * 94.0 / 360) < 1e-6 &&
                    paid[2].amount_ == 1000000,
            "coupons and early redemption");
        const auto held = ts::evaluate(note,
            {level("2027-04-30", 100),
                level("2027-07-30", 65),
                level("2027-10-29", 65),
                level("2028-01-31", 65),
                level("2028-04-28", 110)});
        require(held.size() == 2 && held[0].payment_.date_ == on("2028-05-03") &&
                    std::abs(held[0].amount_ - 80000 * 88.0 / 360) < 1e-6 &&
                    held[1].amount_ == 1000000,
            "final period on the adjusted maturity");

        // A booked trade reopens with no calendar.
        auto record = ts::book("A-1", source, terms, &data);
        record      = ts::load(ts::save(record));
        require(ts::open(record).empty() == false, "replayed booking");
        const auto first = ts::advance(
            record, on("2027-08-03"), {level("2027-04-30", 100), level("2027-07-30", 95)});
        require(first.size() == 1 && first[0].amount_ == paid[0].amount_, "stored day count");

        std::cout << "DateTime adapter checks passed\n";
        return 0;
    }
    catch (const std::exception& e)
    {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
