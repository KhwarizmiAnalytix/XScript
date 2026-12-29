# Pricing

XScript holds no model. The optional library `XScript::Pricing` has the
interfaces, a planner and the providers below, and takes the model from the
caller.

```cpp
#include "xscript/black_scholes.h"
namespace px = xscript::pricing;

px::planner planner;
planner.add(px::closed_form_provider());
planner.add(px::quadrature_provider());
planner.add(px::monte_carlo_provider());

const px::black_scholes market({"SX5E", "EUR", 100, 0.02, 0.01, 0.20, valuation_date});
const auto result = planner.price(trade, market);      // automatic method
result.values_.at("EUR");                              // present value
result.notes_;                                         // why this provider
```

`inspect` lists every provider with the reasons it cannot price the request. An
explicit `method_` or `backend_` that is not available is an error. Nothing falls
back to another model.

| Provider | Method | Prices | Needs |
|---|---|---|---|
| `lognormal-closed-form` | closed form | Payoffs piecewise linear in one observation; payments on several dates are added one by one | `lognormal_model`, no state or events |
| `lognormal-quadrature` | semi-analytical | Any payoff of one observation | `lognormal_model`, no state or events |
| `finite-difference` (`pde_provider`) | PDE | One underlying, discrete contract states, exercise rights | `diffusion_model`, no path dependence through the level |
| `trinomial-lattice` (`lattice_provider`) | lattice | The same contracts as the grid, on a tree | `diffusion_model`, no path dependence through the level |
| `monte-carlo` | Monte Carlo | Any contract without an open right | `path_model` |
| `regression-monte-carlo` (`regression_provider`) | Monte Carlo | Exercise rights, one underlying, no contract state besides being alive | `path_model` |
| `forward-control-variate` (`control_variate_provider`) | hybrid | Monte Carlo less the exactly known forward of the last observation | paths and lognormal forwards |

Add the providers you want to the planner. Automatic selection takes the first
eligible one in the order of the Method column: closed form, semi-analytical, PDE,
lattice, hybrid, Monte Carlo.

A value is from `perspective_`'s point of view: what it receives is positive. It
may be left empty only if one party receives every payment. Values are per payment
currency and are not converted.

## Accuracy

- `errors_` is the standard error for Monte Carlo. For quadrature it is the change
  in the last refinement and for the grid the change from half the resolution.
  Neither is a bound.
- Quadrature that does not reach `tolerance_` fails, unless
  `allow_approximation_` is set; `converged_` is then false.
- The grid uses Crank-Nicolson with a damped start, cell averaging at events and
  zero gamma at its boundaries.
- The regression is Longstaff-Schwartz with a cubic in the level, fitted and
  valued on separate paths. It gives a policy, so the holder's value is biased
  low. It is not an upper bound.

## Several factors

[`xscript/joint.h`](../include/xscript/joint.h) is a second reference model:
correlated equities, FX rates and observed rates under one reporting currency,
with the quanto drift for equities quoted abroad. It prices the worst-of,
target, range-accrual, quanto-barrier and hybrid examples by Monte Carlo.

It is for checking, not for marking. Rates are flat and deterministic,
volatilities are constant, a CMS rate is a normal variable that does not feed
discounting, and every payment must be in the reporting currency.

## Sensitivities

`black_scholes_risk` in [`xscript/risk.h`](../include/xscript/risk.h) returns
delta, gamma, vega and rho by central bumps, for closed-form, quadrature and grid
valuations only. Sampled methods are refused.

`black_scholes_adjoint` differentiates each Monte Carlo path in reverse mode for
value, delta, vega and rho, with standard errors. It accepts only payoffs that
are continuous in the market: comparisons on observations, market-dependent
payment conditions and contract state are refused. It has no gamma.

## The contract must be current

Advance the contract to the valuation date with its history first. A fixing before
that date that the contract does not store, or a payment due before it, is
refused.

## Writing a model or a provider

A model implements `model` and then `path_model`, `lognormal_model` or both. A
provider implements `provider`. Both need only public headers.

A specialised pricer adds its own capability interface on top of `model` and a
provider that looks for it. The
[extension example](../Examples/Extension/SpecializedProvider.cpp) prices a
contract from a model's own density, with public headers only.

`black_scholes` is a reference model for one equity with flat inputs. It refuses
other observables and currencies. Baskets and hybrids need the joint model below
or your own.
