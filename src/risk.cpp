// SPDX-FileCopyrightText: Copyright (c) 2026 XSigma

#include "xscript/risk.h"

namespace xscript::pricing
{
sensitivities black_scholes_risk(const planner& pricing,
    const contract&                             trade,
    const black_scholes_inputs&                 inputs,
    const pricing_options&                      options)
{
    sensitivities result;
    result.base_ = pricing.price(trade, black_scholes(inputs), options);
    if (result.base_.method_ != pricing_method::closed_form &&
        result.base_.method_ != pricing_method::semi_analytical &&
        result.base_.method_ != pricing_method::pde)
    {
        throw diagnostic(
            "sensitivities need a deterministic method, not " + result.base_.provider_);
    }
    if (result.base_.values_.size() != 1)
    {
        throw diagnostic("sensitivities need a value in one currency");
    }
    result.currency_ = result.base_.values_.begin()->first;
    result.value_    = result.base_.values_.begin()->second;

    // Every bump uses the method chosen for the base value.
    auto fixed      = options;
    fixed.method_   = result.base_.method_;
    const auto with = [&](double black_scholes_inputs::* field, double value)
    {
        auto moved   = inputs;
        moved.*field = value;
        return pricing.price(trade, black_scholes(moved), fixed).values_.at(result.currency_);
    };
    // The grid moves with the spot, so its bumps have to clear the grid noise.
    const bool   grid = fixed.method_ == pricing_method::pde;
    const double ds   = inputs.spot_ * (grid ? 1e-2 : 1e-3);
    const double up   = with(&black_scholes_inputs::spot_, inputs.spot_ + ds);
    const double down = with(&black_scholes_inputs::spot_, inputs.spot_ - ds);
    result.delta_     = (up - down) / (2 * ds);
    result.gamma_     = (up - 2 * result.value_ + down) / (ds * ds);

    // At the boundary use a second-order forward difference. Keep the
    // volatility step large enough to avoid cancellation as sigma tends to 0.
    const double dv     = inputs.volatility_ < 1e-3 ? 1e-4 : 1e-3;
    auto         at_vol = [&](double change)
    { return with(&black_scholes_inputs::volatility_, inputs.volatility_ + change); };
    result.vega_ =
        inputs.volatility_ >= dv
            ? (at_vol(dv) - at_vol(-dv)) / (2 * dv)
            : (4 * (at_vol(dv) - result.value_) - (at_vol(2 * dv) - result.value_)) / (2 * dv);
    const double dr = 1e-4;
    result.rho_     = (with(&black_scholes_inputs::rate_, inputs.rate_ + dr) -
                          with(&black_scholes_inputs::rate_, inputs.rate_ - dr)) /
                      (2 * dr);
    return result;
}
}  // namespace xscript::pricing
