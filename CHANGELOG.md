# Changelog

## 0.2.0 (unreleased)

### Added

- Conflicting fixings can be rejected with `advance_strict`.
- Command line `book` and `open`, and `--calendar NAME=FILE` in DateTime builds.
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
- `xscript::explain` and the `explain` and `compare` commands.
- `price_record_black_scholes` in Python: residual pricing with provenance.
- Business day conventions, lags and day counts as strings: `adjust`,
  `year_fraction`, `period_start`, a convention in `periodic`, and
  `BusinessDayConvention` and `DayCount` parameters. `reference_data` gains
  `adjust` and `year_fraction`, so code that implements or records it must be
  rebuilt. Those three words are now reserved.

### Changed

- Trade record format 2 stores payer, receiver and currency with each emitted
  payment. `trade_record::emitted_` is now a `std::vector<cash_flow>`, replacing
  `emitted_payment`. Migrate version 1 records with `migrate_v1`.

### Fixed

- Build with GCC: a local helper in the contract IR collided with `std::quoted`.
- The Python package reports 0.2.0.
- Wrong prices and risk from the grid and tree for fixed payments, zero
  volatility and shared exercise decisions; narrow payoff ranges in quadrature;
  vega near zero volatility.
- State-only observations are kept by trade records; batch writes check both
  coordinates; unavailable backends are no longer reported as eligible.

### Migrating from 0.1

- `language 1` source, `parse`, `bind`, `evaluate`, `advance` and the Instruments
  adapter keep their meaning. No change to scripts is needed.
- CMake: the package is compatible within a minor version only, so change
  `find_package(XScript 0.1 ...)` to `find_package(XScript 0.2 ...)` and
  rebuild.
- `advance` still ignores a different value for a stored fixing. Prefer
  `advance_strict` or a trade record.
