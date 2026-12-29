// SPDX-FileCopyrightText: Copyright (c) 2026 XSigma

#pragma once

#include "calendar/calendar.h"
#include "tenor/tenor.h"
#include "xscript/xscript.h"

#include <chrono>
#include <exception>
#include <string>

namespace xscript
{
/// Reference data from DateTime. Register calendars with DateTime before binding.
/// Period dates step from the start date and are adjusted modified following.
class datetime_reference_data final : public reference_data
{
private:
    static auto named(std::string_view calendar)
    {
        return datetime::calendar::from_string(std::string(calendar));
    }
    static day modified_following(const datetime::calendar& holidays, const datetime::date& date)
    {
        if (holidays.is_business_day(date))
        {
            return date.to_sys_days();
        }
        const auto next = holidays.next_business_day(date);
        return (next.month() == date.month() ? next : holidays.previous_business_day(date))
            .to_sys_days();
    }
    // Callers of bind expect diagnostic for bad booking data.
    template <class Action> static auto guarded(Action action) -> decltype(action())
    {
        try
        {
            return action();
        }
        catch (const std::exception& e)
        {
            throw diagnostic(std::string("DateTime: ") + e.what());
        }
    }

public:
    std::vector<day> business_days(std::string_view calendar, day start, day end) const override
    {
        return guarded(
            [&]
            {
                std::vector<day> result;
                // DateTime excludes the last date; this interface includes it.
                for (const auto& date : named(calendar)->business_days(
                         datetime::date(start), datetime::date(end + std::chrono::days(1))))
                {
                    result.push_back(date.to_sys_days());
                }
                return result;
            });
    }

    std::vector<day> periodic(
        std::string_view calendar, day start, day end, std::string_view tenor) const override
    {
        return guarded(
            [&]
            {
                const auto holidays = named(calendar);
                // Multiply the count so month ends do not drift from the start date.
                const int        count = std::stoi(std::string(tenor.substr(0, tenor.size() - 1)));
                const auto       unit  = tenor.substr(tenor.size() - 1);
                std::vector<day> result;
                for (int i = 1; result.size() <= 10000; ++i)
                {
                    const auto date =
                        datetime::date(start) +
                        datetime::tenor::from_string(std::to_string(count * i) + std::string(unit));
                    if (date.to_sys_days() > end)
                    {
                        break;
                    }
                    result.push_back(modified_following(*holidays, date));
                }
                return result;
            });
    }

    day shift(std::string_view calendar, day date, int count) const override
    {
        return guarded(
            [&]
            {
                const auto holidays = named(calendar);
                const auto from     = datetime::date(date);
                if (count != 0)
                {
                    return holidays->add_business_days(from, count).to_sys_days();
                }
                return (holidays->is_business_day(from) ? from : holidays->next_business_day(from))
                    .to_sys_days();
            });
    }
};
}  // namespace xscript
