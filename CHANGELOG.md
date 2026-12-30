# Changelog

## 0.2.0 (unreleased)

### Added

- Conflicting fixings can be rejected with `advance_strict`.
- `language 2`: typed money, dates and currencies, observables, schedules,
  events, state, `terminate` and exercise rights.
- The contract IR (`xscript/ir.h`), the executable IR and block interpreter, an
  optional C++ kernel compiler and generated CUDA source (never run on a GPU).
- `XScript::Pricing`: closed form, quadrature, Monte Carlo, finite difference,
  regression for exercise and a control variate estimator, behind a planner;
  sensitivities for the deterministic methods.
- A correlated multi-asset reference model (`xscript/joint.h`), a trinomial
  lattice provider and adjoint Monte Carlo sensitivities for continuous payoffs.
- An optional `XScript::XGraph` adapter for incremental revaluation.
- An XBench suite comparing C++, compiled and Python values.
- Persisted trade records with replay (`xscript/record.h`).
- Optional `XScript::Market` fixing adapter and a Python binding built with
  XBind.

### Migrating from 0.1

- `language 1` source, `parse`, `bind`, `evaluate`, `advance` and the Instruments
  adapter keep their meaning. No change to scripts is needed.
- CMake: the package is compatible within a minor version only, so change
  `find_package(XScript 0.1 ...)` to `find_package(XScript 0.2 ...)` and
  rebuild.
- `advance` still ignores a different value for a stored fixing. Prefer
  `advance_strict` or a trade record.
