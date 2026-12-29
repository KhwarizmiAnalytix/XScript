# ADR 0009: joint reference model, lattice and adjoint

Date: 2026-12-29\
Status: accepted

## Decision

- The joint model is one more model behind the pricing interfaces, outside the
  core. It reports one currency and discounts only that currency.
- Rates are a normal factor with a drift the caller gives. Calling it a rate
  model would claim an arbitrage-free link to discounting that it does not have.
- The lattice reuses the grid's event operators and states and changes only the
  step between events. It is therefore not an independent check of them.
- Adjoint differentiation runs over the contract IR, with values from the kernel,
  and refuses any discontinuity instead of smoothing it.

## Consequences

Values under the joint model are reference values, checked by formulas for
quanto, FX, a correlated digital pair and the independent-factor hybrid coupon.
The path-dependent products have no independent reference value.
