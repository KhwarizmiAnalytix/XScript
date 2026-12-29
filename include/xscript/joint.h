// SPDX-FileCopyrightText: Copyright (c) 2026 XSigma

#pragma once

#include "xscript/pricing.h"

#include <utility>

/// A reference model for several correlated factors under one reporting
/// currency. Flat deterministic rates, constant volatilities, ACT/365F.
///
/// Equities and FX are lognormal, with the quanto drift for an equity quoted in
/// another currency. Observed rates (CMS and the like) are normal with a drift
/// the caller supplies, and do not feed discounting: this is not an arbitrage
/// free rate model. Every payment must be in the reporting currency.
namespace xscript::pricing
{
struct equity_factor
{
    std::string id_;
    std::string currency_;
    double      spot_       = 0;
    double      dividend_   = 0;
    double      volatility_ = 0;
};

struct currency_factor
{
    std::string code_;
    double      rate_       = 0;  ///< flat, continuously compounded
    double      spot_       = 1;  ///< reporting units per unit; 1 for the reporting one
    double      volatility_ = 0;  ///< of spot_; 0 for the reporting one
};

struct rate_factor
{
    std::string key_;  ///< observable key, such as "cms:EUR:10Y:cms10y"
    double      initial_    = 0;
    double      drift_      = 0;  ///< per year, under the reporting measure
    double      volatility_ = 0;  ///< absolute, per square root of a year
};

struct joint_inputs
{
    std::string                  reporting_;
    std::vector<currency_factor> currencies_;  ///< including the reporting one
    std::vector<equity_factor>   equities_;
    std::vector<rate_factor>     rates_;
    /// Unlisted pairs are independent. A factor is a foreign currency code, an
    /// equity observable key ("equity:EUR:SX5E") or a rate key.
    std::map<std::pair<std::string, std::string>, double> correlations_;
    day                                                   valuation_date_{};
};

class joint_model final : public path_model, public lognormal_model, public diffusion_model
{
public:
    /// Throws for inconsistent inputs or a correlation matrix that is not
    /// positive semidefinite.
    explicit joint_model(joint_inputs inputs);

    std::string              id() const override { return "joint-flat"; }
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
    struct factor
    {
        std::string name_;
        double      start_      = 0;  ///< logarithm, or the level of a rate
        double      drift_      = 0;
        double      volatility_ = 0;
    };
    // An observation is a signed sum of factors, exponentiated unless a rate.
    struct mapping
    {
        std::vector<std::pair<std::size_t, double>> terms_;
        bool                                        level_ = false;
    };
    std::optional<mapping> map(const ir::observable& item) const;
    double                 covariance(std::size_t a, std::size_t b) const;

    joint_inputs        inputs_;
    std::vector<factor> factors_;
    std::vector<double> correlation_;
    std::vector<double> root_;  ///< lower triangular, root_ root_' = correlation_
};
}  // namespace xscript::pricing
