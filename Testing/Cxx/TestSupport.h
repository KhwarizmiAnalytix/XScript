// SPDX-FileCopyrightText: Copyright (c) 2026 XSigma

#pragma once

#include "xscript/xscript.h"

#include <chrono>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace xscript::testing
{
inline void require(bool ok, const std::string& reason)
{
    if (!ok)
    {
        throw std::runtime_error(reason);
    }
}

/// The action must throw a diagnostic whose message contains `expected`.
template <class Action> void rejects(Action action, std::string_view expected)
{
    try
    {
        action();
    }
    catch (const diagnostic& e)
    {
        require(std::string_view(e.what()).find(expected) != std::string_view::npos,
            "unexpected error: " + std::string(e.what()));
        return;
    }
    throw std::runtime_error("expected diagnostic: " + std::string(expected));
}

/// A template over parties a, b and index x, bound to A, B and X by booking_terms().
inline script snippet(const std::string& body)
{
    return parse("language 1 trade Test(a: Party,b: Party,x: Index){\n" + body + "}", "test.trade");
}

inline terms booking_terms()
{
    return {{"a", "A"}, {"b", "B"}, {"x", "X"}};
}

inline day on(std::string_view text)
{
    return parse_date(text);
}

/// Saturdays and Sundays only, with modified following. A test double, not a
/// market calendar.
class weekends : public reference_data
{
public:
    std::vector<day> business_days(std::string_view, day start, day end) const override
    {
        std::vector<day> result;
        for (auto date = start; date <= end; date += std::chrono::days(1))
        {
            if (open(date))
            {
                result.push_back(date);
            }
        }
        return result;
    }
    std::vector<day> periodic(
        std::string_view, day start, day end, std::string_view tenor) const override
    {
        const auto       count  = static_cast<int>(parse_number(tenor.substr(0, tenor.size() - 1)));
        const auto       months = std::chrono::months(count * (tenor.back() == 'Y' ? 12 : 1));
        std::vector<day> result;
        for (int i = 1;; ++i)
        {
            const std::chrono::year_month_day first{start};
            const auto                        moved = first + months * i;
            const day                         date =
                moved.ok() ? day(moved) : day(moved.year() / moved.month() / std::chrono::last);
            if (date > end)
            {
                return result;
            }
            result.push_back(adjust(date));
        }
    }
    day shift(std::string_view, day date, int count) const override
    {
        if (count == 0)
        {
            return adjust(date);
        }
        const auto step = std::chrono::days(count > 0 ? 1 : -1);
        for (int left = count > 0 ? count : -count; left > 0;)
        {
            date += step;
            left -= open(date) ? 1 : 0;
        }
        return date;
    }

private:
    static bool open(day date)
    {
        const std::chrono::weekday weekday{date};
        return weekday != std::chrono::Saturday && weekday != std::chrono::Sunday;
    }
    static day adjust(day date)
    {
        auto next = date;
        while (!open(next))
        {
            next += std::chrono::days(1);
        }
        if (std::chrono::year_month_day{next}.month() == std::chrono::year_month_day{date}.month())
        {
            return next;
        }
        while (!open(date))
        {
            date -= std::chrono::days(1);
        }
        return date;
    }
};
}  // namespace xscript::testing
