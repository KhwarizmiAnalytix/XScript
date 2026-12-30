// SPDX-FileCopyrightText: Copyright (c) 2026 XSigma

#pragma once

#include <map>
#include <string>
#include <tuple>
#include <vector>

/// The plain-type surface XBind turns into the Python module. Dates are ISO
/// text and records are the canonical text of xscript::save.
namespace xscript_python
{
/// date, currency, payer, receiver, amount
using payment = std::tuple<std::string, std::string, std::string, std::string, double>;

std::string book(const std::string&           booking_id,
    const std::string&                        source,
    const std::map<std::string, std::string>& terms);

/// history keys are "<observable>@<date>". Returns the updated record and the
/// payments not returned before.
std::pair<std::string, std::vector<payment>> advance(const std::string& record,
    const std::string&                                                  through,
    const std::map<std::string, double>&                                history);

/// Present value by currency under the Black-Scholes reference model.
std::map<std::string, double> price_black_scholes(const std::string& source,
    const std::map<std::string, std::string>&                        terms,
    const std::string&                                               underlying,
    const std::string&                                               currency,
    const std::string&                                               valuation_date,
    double                                                           spot,
    double                                                           rate,
    double                                                           dividend,
    double                                                           volatility);

/// Values by currency, their errors, and how they were obtained: provider,
/// method, backend, model, model_version, valuation_date, perspective, samples,
/// converged and notes.
using valuation = std::tuple<std::map<std::string, double>,
    std::map<std::string, double>,
    std::map<std::string, std::string>>;

/// Price what a stored record still owes. It must be advanced no later than the
/// valuation date. perspective may be empty if one party receives everything.
valuation price_record_black_scholes(const std::string& record,
    const std::string&                                  underlying,
    const std::string&                                  currency,
    const std::string&                                  valuation_date,
    double                                              spot,
    double                                              rate,
    double                                              dividend,
    double                                              volatility,
    const std::string&                                  perspective);
}  // namespace xscript_python
