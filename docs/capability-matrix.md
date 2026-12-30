# Capability matrix and pilot scope

Assessment of 2026-12-30 for items XS11, XS12, XS14, XS16 and XS17 of the
enhancement plan. It describes the uncommitted working tree on top of `cfe175d`.
The pilot scope below is **proposed**; no owner has approved it or the
acceptance values.

## Pilot scope (proposed)

| Template | Lifecycle | Valuation | Independent evidence |
|---|---|---|---|
| R0 `TwoDateNote`, `EuropeanCall` (untyped `Index`) | Supported | None: no provider covers an untyped index | Six change-comparison cases |
| R1 `VanillaCall` | Supported | Closed form, Black-Scholes | QuantLib, one market point and a zero-volatility case |
| R1 `VanillaPut`, `Digital` | Supported | Closed form, **outside pilot** | Internal tests only |
| R2 `WorstOfNote` | Supported | Monte Carlo, `joint-flat` model, one currency | Separate payoff and QuantLib-based simulation |
| R3 to R6 | Supported for path cash flows | **Excluded** | No independent price |
| R7 exercise, R8 discontinuities | Internal tests | **Excluded** | Outside this assessment |

Excluded for every template: CUDA and HIP, sensitivities, swaps through the
Instruments adapter, live issuance, settlement and price publication.

Nothing in the library enforces this scope. A pilot caller has to request only
the rows above, with an explicit `method_`, since `automatic` can select an
unqualified method as the templates and providers change.

## What the planner accepts

From a probe of `planner::inspect` with every provider registered:

| Template | Eligible providers |
|---|---|
| `VanillaCall`, `VanillaPut`, `Digital` | closed form, quadrature, finite difference, trinomial lattice, control variate, Monte Carlo |
| `WorstOfNote` | control variate, Monte Carlo |
| `TwoDateNote`, `EuropeanCall` | none |

`backend_ = cpu` is eligible only for a provider built with a kernel compiler.
Native and interpreted Monte Carlo gave the same `WorstOfNote` values on three
seeds of 200,000 paths, on macOS.

## R2 qualification

Proposed acceptance values, fixed before the first run: difference at most
EUR 2,000 and 4 combined standard errors, combined standard error at most
EUR 500, on EUR 1 million notional. 328,049 checks, no failures.

- Lifecycle: all 2,401 grid paths, plus ties at the barriers and at the call, a
  switch of the weaker asset, a fixing never supplied and one supplied late, at
  every cutoff on and before each observation and payment date. Cash, pending
  obligations and blocked state matched; replay from a saved record paid nothing
  twice.
- Residual values: alive (three states), called and pending, called and settled,
  matured and pending.
- Stressed values: low and high volatility, negative and positive carry, low and
  high correlation, and high volatility with low correlation; three seeds and a
  million paths each.

Limits: one flat model, a weekend-only calendar (the settlement lag crosses a
weekend, no holiday), and stresses applied to the unissued note only.

## Builds checked

| Platform | Configuration | Result |
|---|---|---|
| macOS, Apple silicon, LLVM Clang | Core, address and undefined sanitizers, Bazel | Pass |
| macOS | Compiler, Instruments, Market, DateTime and XGraph adapters against current sibling sources; installed consumer | Pass |
| macOS | Python module from a clean environment; XBench values from C++ and Python | Pass |
| Linux arm64 container, Ubuntu 24.04, GCC 13.3 | Static and shared with compiler; installed consumers | Pass after renaming a helper in `ir.cpp` |
| Linux arm64 container, Clang | CI's sanitizer command | Pass |

Not run: x86-64, Linux Bazel, Linux adapters and Python module, Windows, CUDA,
and GitHub CI itself.

## Change comparison and XS17

`compare` reproduces the plan's six `TwoDateNote` cases, a changed redemption
trigger and a moved settlement date. Two gaps remain for the pilot:

- The command line has no calendars, so it cannot compare or explain
  `WorstOfNote`, the primary product. A holiday move and a coupon trigger change
  on that note have not been compared.
- XS17 is **not done**. It needs the team's current implementation and measured
  authoring, review, test and integration hours. No saving is claimed, and there
  is no basis yet to expand, narrow or stop.

## Evidence

The drivers and their output are in `work/xscript-review/`, outside this
repository: `r2-qualification.cpp`, `matrix-probe.cpp` and
`change-comparisons.txt`. They need a home under version control before a clone
can reproduce this page.

## Recommendations

1. Approve or change the scope and acceptance values above.
2. Decide whether the command line should accept a calendar, which XS17 needs
   for `WorstOfNote`.
3. Move the qualification into `Testing/`, with QuantLib kept out of the build.
4. Commit, then let CI run.
