// SPDX-FileCopyrightText: Copyright (c) 2026 XSigma

#pragma once

#include "xscript/black_scholes.h"

/// Sensitivities by central bumps (forward near zero volatility), for deterministic
/// methods only. Sampled methods are refused: bumping a discontinuous payoff
/// estimated by simulation is not a validated estimator.
namespace xscript::pricing
{
struct sensitivities
{
    std::string    currency_;
    double         value_ = 0;
    double         delta_ = 0;  ///< per unit of spot
    double         gamma_ = 0;
    double         vega_  = 0;  ///< per unit of volatility
    double         rho_   = 0;  ///< per unit of rate
    pricing_result base_;
};

/// Throws if the chosen method is sampled, or the value is not in one currency.
sensitivities black_scholes_risk(const planner& pricing,
    const contract&                             trade,
    const black_scholes_inputs&                 inputs,
    const pricing_options&                      options = {});

struct adjoint_sensitivities
{
    double value_       = 0;
    double delta_       = 0;
    double vega_        = 0;
    double rho_         = 0;
    double value_error_ = 0;  ///< one standard error, as are those below
    double delta_error_ = 0;
    double vega_error_  = 0;
    double rho_error_   = 0;
};

/// Monte Carlo with reverse-mode differentiation of each path. Only for payoffs
/// that are continuous in the observations: any market-dependent comparison,
/// payment condition or contract state is refused, because a pathwise
/// derivative would miss its jump.
adjoint_sensitivities black_scholes_adjoint(
    const contract& trade, const black_scholes_inputs& inputs, const pricing_options& options = {});
}  // namespace xscript::pricing
