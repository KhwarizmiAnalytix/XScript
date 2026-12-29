// SPDX-FileCopyrightText: Copyright (c) 2026 XSigma

#pragma once

#include "xscript/executable.h"

#include <functional>
#include <map>
#include <memory>

/// Pricing interfaces, a deterministic planner and three providers. XScript
/// owns no model: dynamics, measure and discounting come from the caller.
/// Optional library XScript::Pricing.
namespace xscript::pricing
{
/// In the order in which `automatic` prefers them.
enum class pricing_method : std::uint8_t
{
    automatic,
    closed_form,
    semi_analytical,
    pde,
    lattice,
    hybrid,
    quasi_monte_carlo,
    monte_carlo
};

enum class compute_backend : std::uint8_t
{
    automatic,
    interpreter,
    cpu,
    cuda,
    hip
};

/// What every model supplies. Prices are in the currency of each payment.
class model
{
public:
    virtual ~model()                           = default;
    virtual std::string id() const             = 0;
    virtual std::string version() const        = 0;
    virtual day         valuation_date() const = 0;
    /// Value today of one unit paid on date, or nothing for an unknown currency.
    virtual std::optional<double> discount(std::string_view currency, day date) const = 0;
};

/// A model that can generate the observations of a contract.
class path_model : public virtual model
{
public:
    /// Why the joint paths of these observations cannot be generated. Empty if
    /// they can.
    virtual std::vector<std::string> unsupported(std::span<const ir::slot> slots) const = 0;
    /// Set every slot without a known value, for all paths of the batch. Path p
    /// is path number first + p of the run, so results do not depend on chunks.
    virtual void simulate(std::span<const ir::slot> slots,
        std::uint64_t                               seed,
        std::uint64_t                               first,
        exec::path_batch&                           batch) const = 0;
};

struct lognormal
{
    double forward_;
    double deviation_;  ///< standard deviation of the logarithm
};

/// A model under which single observations are lognormal in the pricing measure
/// of their own payment currency.
class lognormal_model : public virtual model
{
public:
    /// Nothing if the model does not cover this observable.
    virtual std::optional<lognormal> distribution(const ir::observable& item, day fixing) const = 0;
};

/// Constant coefficients of a one-factor diffusion of the observed level:
/// dS / S = (rate_ - dividend_) dt + volatility_ dW.
struct diffusion
{
    double spot_;
    double volatility_;
    double rate_;
    double dividend_;
};

/// A model that can be solved backwards on a grid.
class diffusion_model : public virtual model
{
public:
    /// Nothing if the model does not cover this observable.
    virtual std::optional<diffusion> process(const ir::observable& item) const = 0;
};

struct pricing_options
{
    pricing_method  method_    = pricing_method::automatic;
    compute_backend backend_   = compute_backend::automatic;
    std::uint64_t   samples_   = 100000;  ///< Monte Carlo paths
    std::uint64_t   seed_      = 1;
    double          tolerance_ = 1e-8;  ///< quadrature target, per unit of value
    /// The party whose value is reported: what it receives counts positive, what
    /// it pays negative. Empty is allowed only if one party receives everything.
    std::string   perspective_;
    std::uint32_t grid_points_    = 400;  ///< PDE nodes in the logarithm of the level
    std::uint32_t steps_per_year_ = 200;  ///< PDE time steps
    /// Accept a quadrature result that did not reach tolerance_.
    bool allow_approximation_ = false;
};

/// One valuation, prepared once by the planner and shared by the providers.
struct problem
{
    const ir::contract_ir&  contract_;
    const exec::executable& program_;
    const model&            model_;
    const pricing_options&  options_;
    std::string             perspective_;  ///< resolved
    /// Per payment: +1 if perspective_ receives it, -1 if it pays.
    std::span<const double> signs_;
};

struct pricing_result
{
    std::map<std::string, double> values_;  ///< present value by currency
    /// Monte Carlo standard error, or for quadrature the last refinement step,
    /// which indicates convergence and is not a bound.
    std::map<std::string, double> errors_;
    std::string                   provider_;
    pricing_method                method_  = pricing_method::automatic;
    compute_backend               backend_ = compute_backend::interpreter;
    std::string                   model_id_;
    std::string                   model_version_;
    day                           valuation_date_{};
    std::uint64_t                 samples_   = 0;
    bool                          converged_ = true;
    std::vector<std::string>      notes_;  ///< selection rationale and approximations
    std::string                   perspective_;
};

class provider
{
public:
    virtual ~provider()                   = default;
    virtual std::string    name() const   = 0;
    virtual pricing_method method() const = 0;
    /// Every reason this provider cannot price the problem. Empty if it can.
    virtual std::vector<std::string> unsupported(const problem& request) const = 0;
    virtual pricing_result           price(const problem& request) const       = 0;
};

struct candidate
{
    std::string              provider_;
    pricing_method           method_;
    std::vector<std::string> reasons_;  ///< empty if eligible
    bool                     eligible() const { return reasons_.empty(); }
};

class planner
{
public:
    /// Throws if a provider of that name is already registered.
    void add(std::shared_ptr<const provider> item);
    /// Every provider of the requested method, ordered by method, then name.
    std::vector<candidate> inspect(
        const contract& trade, const model& market, const pricing_options& options = {}) const;
    /// The first eligible candidate. Throws a diagnostic listing the reasons if
    /// there is none. Nothing is approximated by another method or model.
    pricing_result price(
        const contract& trade, const model& market, const pricing_options& options = {}) const;

private:
    std::vector<std::shared_ptr<const provider>> providers_;
};

/// Exact value of any payoff that is piecewise linear in one lognormal
/// observation: calls, puts, digitals and their combinations.
std::shared_ptr<const provider> closed_form_provider();
/// Numerical integration of any payoff of one lognormal observation.
std::shared_ptr<const provider> quadrature_provider();
/// Reference one-factor finite-difference solver for a diffusion_model: terminal
/// payoffs, discrete barriers, coupons, automatic redemption and exercise, over
/// finitely many contract states.
std::shared_ptr<const provider> pde_provider();
/// The same contracts by backward induction on a trinomial tree.
std::shared_ptr<const provider> lattice_provider();
/// Exercise rights on one underlying: a policy from regression on training
/// paths, valued on separate paths.
std::shared_ptr<const provider> regression_provider();
/// Hybrid plan: Monte Carlo with the exactly known forward of the last observed
/// level as a control variate.
std::shared_ptr<const provider> control_variate_provider();

/// Builds native code for a program, for example with exec::compiler. The entry
/// point must stay valid while the provider is in use.
using kernel_source = std::function<kernel::entry_point(const exec::executable&)>;
/// Pathwise Monte Carlo over a path_model. Without a kernel source it uses the
/// block interpreter.
std::shared_ptr<const provider> monte_carlo_provider(kernel_source native = {});
}  // namespace xscript::pricing
