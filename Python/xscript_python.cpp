// SPDX-FileCopyrightText: Copyright (c) 2026 XSigma

#include "xscript_python.h"

#include "xscript/black_scholes.h"
#include "xscript/record.h"

#include <stdexcept>

namespace xscript_python
{
std::string book(const std::string&           booking_id,
    const std::string&                        source,
    const std::map<std::string, std::string>& terms)
{
    return xscript::save(xscript::book(booking_id, source, terms));
}

std::pair<std::string, std::vector<payment>> advance(const std::string& record,
    const std::string&                                                  through,
    const std::map<std::string, double>&                                history)
{
    xscript::fixings fixings;
    for (const auto& [key, value] : history)
    {
        const auto at = key.rfind('@');
        if (at == std::string::npos)
        {
            throw std::invalid_argument("history key must be <observable>@<date>: " + key);
        }
        fixings[{key.substr(0, at), xscript::parse_date(key.substr(at + 1))}] = value;
    }
    auto                 stored = xscript::load(record);
    std::vector<payment> paid;
    for (const auto& flow : xscript::advance(stored, xscript::parse_date(through), fixings))
    {
        paid.emplace_back(xscript::iso_date(flow.payment_.date_),
            flow.payment_.currency_,
            flow.payment_.payer_,
            flow.payment_.receiver_,
            flow.amount_);
    }
    return {xscript::save(stored), paid};
}

std::map<std::string, double> price_black_scholes(const std::string& source,
    const std::map<std::string, std::string>&                        terms,
    const std::string&                                               underlying,
    const std::string&                                               currency,
    const std::string&                                               valuation_date,
    double                                                           spot,
    double                                                           rate,
    double                                                           dividend,
    double                                                           volatility)
{
    xscript::pricing::planner planner;
    planner.add(xscript::pricing::closed_form_provider());
    planner.add(xscript::pricing::quadrature_provider());
    planner.add(xscript::pricing::pde_provider());
    planner.add(xscript::pricing::monte_carlo_provider());
    const xscript::pricing::black_scholes model({underlying,
        currency,
        spot,
        rate,
        dividend,
        volatility,
        xscript::parse_date(valuation_date)});
    const auto                            trade = xscript::bind(xscript::parse(source), terms);
    return planner.price(trade, model).values_;
}
}  // namespace xscript_python
