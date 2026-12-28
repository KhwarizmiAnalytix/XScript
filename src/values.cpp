// SPDX-FileCopyrightText: Copyright (c) 2026 XSigma

#include "xscript/xscript.h"

#include <charconv>
#include <cmath>

namespace xscript
{
day parse_date(std::string_view text)
{
    auto invalid = [&]
    { return diagnostic("invalid date '" + std::string(text) + "' (expected YYYY-MM-DD)"); };
    if (text.size() != 10 || text[4] != '-' || text[7] != '-')
    {
        throw invalid();
    }
    auto digits = [&](std::size_t start, std::size_t length)
    {
        unsigned value = 0;
        for (char c : text.substr(start, length))
        {
            if (c < '0' || c > '9')
            {
                throw invalid();
            }
            value = value * 10 + static_cast<unsigned>(c - '0');
        }
        return value;
    };
    auto year = static_cast<int>(digits(0, 4));
    auto date = std::chrono::year(year) / digits(5, 2) / digits(8, 2);
    if (year == 0 || !date.ok())
    {
        throw invalid();
    }
    return day(date);
}

std::string iso_date(day date)
{
    std::chrono::year_month_day ymd(date);
    auto                        pad = [](unsigned n) { return std::to_string(100 + n).substr(1); };
    return std::to_string(10000 + static_cast<int>(ymd.year())).substr(1) + "-" +
           pad(static_cast<unsigned>(ymd.month())) + "-" + pad(static_cast<unsigned>(ymd.day()));
}

double parse_number(std::string_view text)
{
    if (text.empty())
    {
        throw diagnostic("expected finite number");
    }
    double      value  = 0;
    const auto* begin  = text.data();
    const auto* end    = begin + text.size();
    auto        result = std::from_chars(begin, end, value);
    if (result.ec != std::errc{} || result.ptr != end || !std::isfinite(value))
    {
        throw diagnostic("expected finite number, got '" + std::string(text) + "'");
    }
    return value;
}
}  // namespace xscript
