// SPDX-FileCopyrightText: Copyright (c) 2026 XSigma

#include "xscript_python.h"

#include "xscript/black_scholes.h"
#include "xscript/record.h"

#include <stdexcept>

namespace xscript_python
{
namespace
{
xscript::pricing::planner reference_planner()
{
    xscript::pricing::planner planner;
    planner.add(xscript::pricing::closed_form_provider());
    planner.add(xscript::pricing::quadrature_provider());
    planner.add(xscript::pricing::pde_provider());
    planner.add(xscript::pricing::monte_carlo_provider());
    return planner;
}

std::string name_of(xscript::pricing::pricing_method method)
{
    static constexpr const char* names[] = {"automatic",
        "closed_form",
        "semi_analytical",
        "pde",
        "lattice",
        "hybrid",
        "quasi_monte_carlo",
        "monte_carlo"};
    return names[static_cast<std::size_t>(method)];
}

std::string name_of(xscript::pricing::compute_backend backend)
{
    static constexpr const char* names[] = {"automatic", "interpreter", "cpu", "cuda", "hip"};
    return names[static_cast<std::size_t>(backend)];
}
}  // namespace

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
    const xscript::pricing::black_scholes model({underlying,
        currency,
        spot,
        rate,
        dividend,
        volatility,
        xscript::parse_date(valuation_date)});
    const auto                            trade = xscript::bind(xscript::parse(source), terms);
    return reference_planner().price(trade, model).values_;
}

valuation price_record_black_scholes(const std::string& record,
    const std::string&                                  underlying,
    const std::string&                                  currency,
    const std::string&                                  valuation_date,
    double                                              spot,
    double                                              rate,
    double                                              dividend,
    double                                              volatility,
    const std::string&                                  perspective)
{
    const xscript::pricing::black_scholes model({underlying,
        currency,
        spot,
        rate,
        dividend,
        volatility,
        xscript::parse_date(valuation_date)});
    xscript::pricing::pricing_options     options;
    options.perspective_ = perspective;
    const auto result    = reference_planner().price(
        xscript::open(xscript::load(record)), model, options);
    std::string notes;
    for (const auto& note : result.notes_)
    {
        notes += note + '\n';
    }
    return {result.values_,
        result.errors_,
        {{"provider", result.provider_},
            {"method", name_of(result.method_)},
            {"backend", name_of(result.backend_)},
            {"model", result.model_id_},
            {"model_version", result.model_version_},
            {"valuation_date", xscript::iso_date(result.valuation_date_)},
            {"perspective", result.perspective_},
            {"samples", std::to_string(result.samples_)},
            {"converged", result.converged_ ? "true" : "false"},
            {"notes", notes}}};
}
}  // namespace xscript_python
