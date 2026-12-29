// SPDX-FileCopyrightText: Copyright (c) 2026 XSigma

#pragma once

#include "xscript/pricing.h"

namespace xscript::pricing
{
/// Reference model: one equity with constant volatility, rate and dividend
/// yield, continuously compounded, ACT/365F. It exists to check providers
/// against each other and refuses every other observable and currency.
struct black_scholes_inputs
{
    std::string underlying_;
    std::string currency_;
    double      spot_       = 0;
    double      rate_       = 0;
    double      dividend_   = 0;
    double      volatility_ = 0;
    day         valuation_date_{};
};

class black_scholes final : public path_model, public lognormal_model, public diffusion_model
{
public:
    /// Throws unless spot is positive, volatility non-negative and all finite.
    explicit black_scholes(black_scholes_inputs inputs);

    std::string              id() const override { return "black-scholes-flat"; }
    std::string              version() const override { return "1"; }
    day                      valuation_date() const override { return inputs_.valuation_date_; }
    std::optional<double>    discount(std::string_view currency, day date) const override;
    std::optional<lognormal> distribution(const ir::observable& item, day fixing) const override;
    std::optional<diffusion> process(const ir::observable& item) const override;
    std::vector<std::string> unsupported(std::span<const ir::slot> slots) const override;
    void                     simulate(std::span<const ir::slot> slots,
                            std::uint64_t                       seed,
                            std::uint64_t                       first,
                            exec::path_batch&                   batch) const override;

private:
    bool                 covers(const ir::observable& item) const;
    black_scholes_inputs inputs_;
};
}  // namespace xscript::pricing
