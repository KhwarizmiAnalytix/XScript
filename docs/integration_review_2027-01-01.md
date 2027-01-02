# XScript integration with PDE, Instruments, Market and DateTime

1 January 2027. XScript `466e53a`, DateTime `6685821`, Market `c7d8be3`, Instruments `f95f238`,
PDE `0515543` with 16 uncommitted files (read only, not built).

## Scope and verdict

How XScript connects to the four libraries, checked against their current sources. No source
file was changed.

- The DateTime, Market and Instruments adapters build against today's checkouts and pass.
- PDE is not integrated at all. XScript has its own grid solver.
- Market supplies past fixings only. No pricing model is built from Market curves or volatilities.
- One silent pricing inconsistency was found in the grid and lattice providers.

## Multi-factor and multi-asset check

The result is not limited to interest rates. XScript has an implementation and test coverage
for a joint reporting-currency model containing correlated currency, equity and normal-rate
factors ([joint.h](../include/xscript/joint.h), [joint.cpp](../src/joint.cpp)). It supports:

- multiple equities;
- FX as signed combinations of foreign-currency factors;
- correlated factors, with positive-semidefinite and invalid-correlation validation;
- normal rate/CMS observations by caller-supplied drift and volatility;
- Monte Carlo path generation for worst-of, FX, range-accrual, quanto-barrier and hybrid
  autocallable examples.

This support is exercised by [TestJoint.cpp](../Testing/Cxx/TestJoint.cpp), registered as the
`joint` CTest ([CMakeLists.txt](../CMakeLists.txt)). The existing core build passed the focused
`joint`, `pricing` and `backward` tests. The verification script
[verify.sh](../Scripts/verify.sh) runs CTest for every core build, so it also invokes the joint
suite unless test configuration or an existing build has changed.

The coverage is narrower in providers that are not path-based:

- The PDE/grid and lattice planners reject contracts that observe more than one underlying
  ([pde.cpp](../src/pde.cpp)); lattice is not a multi-factor joint lattice.
- The joint model itself is a flat reference model: constant volatilities and flat deterministic
  discount rates, with caller-supplied normal-rate drifts. It is not a market-data-backed term
  structure or arbitrage-free multi-curve rate model.
- The joint adjoint test suite remains one underlying/Black-Scholes; the correlated joint model
  is not claimed to provide adjoint sensitivities.
- The script does not add independent evidence for every example. It runs built-in tests and
  therefore some hybrids are implementation cross-checks rather than independent reference values.

## Current state

| Library | Link | What crosses | Tested in CI |
|---|---|---|---|
| DateTime | `XSCRIPT_WITH_DATETIME`, [datetime.h](../include/xscript/datetime.h) | calendars, business day conventions, day counts, periodic dates | yes, pinned to `6685821` |
| Market | `XSCRIPT_WITH_MARKET`, [market.h](../include/xscript/market.h) | `fixing_series::value` for observations published by the cutoff | no |
| Instruments | `XSCRIPT_WITH_INSTRUMENTS`, [instruments.h](../include/xscript/instruments.h) | a `swap(...)` statement becomes an `instruments::ir::swap` | no; `Scripts/verify.sh` runs it when given a prefix |
| PDE | none | nothing | not applicable |

All three adapters are header-only optional targets. The core library uses the standard library
only. Bazel builds none of the adapters, and the Python module exposes none.

## Verification

Current Instruments, with current Market and DateTime, was built and installed into a temporary
prefix. XScript was configured there with the three adapters on (Release, macOS arm64, native
compiler off). All 19 tests passed, including `market`, `datetime`, `cli_calendar` and
`native_swap`. XGraph was not enabled. Linux, Windows and sanitizers were not run.

The [probes of the 30 December review](../../work/xscript-review/probes.cpp) were rerun. All
thirteen findings (V1-V9, L1, L2, A1, A2) now give the expected value or a refusal.

## Findings

### 1. Grid and lattice can mix two discounting rates (high)

`model` supplies a discount curve, `diffusion_model` supplies one constant `rate_`. The solver
discounts a payment from its payment date to its event date with the curve
([pde.cpp:564-569](../src/pde.cpp#L564)) and rolls back from the event date to today with `rate_`
([pde.cpp:320](../src/pde.cpp#L320), [pde.cpp:670](../src/pde.cpp#L670)). Nothing checks that the
two agree.

Probe: curve at 5%, diffusion rate 2%, EUR 100 paid in one year if the observed level is positive.

| Provider | PV | Reported error |
|---|---|---|
| closed form | 95.1229 | 0 |
| finite difference | 98.0199 | 3.7e-7 |
| trinomial lattice | 98.0199 | 2.0e-12 |

A model whose two methods are consistent is unaffected. A model with a term structure, which is
what a Market adapter would be, cannot satisfy this with one constant `rate_`.

### 2. PDE library is not used (reuse)

[pde.cpp](../src/pde.cpp) holds its own uniform grid, theta step, Thomas solve, event handling and
trinomial tree. The first three, and event handling, exist in the PDE library:

| XScript | PDE library |
|---|---|
| `grid` | `space_grid` |
| `diffuse`, Crank-Nicolson | `pde_scheme` |
| damped steps after events | `RANNACHER` time grid |
| event operator, one grid per contract state | `pde_event::apply_`, which may replace the storage with another number of solutions |
| one factor, constant coefficients | per node and per step coefficients, ADI for several dimensions |
| trinomial tree | nothing |

Moving would allow time-dependent rates (which removes finding 1 when rate and curve come from the
same source) and, with ADI, contracts with two underlyings. Costs and differences:

- PDE brings LinearAlgebra and Logging, so it should be a dependency of an optional target, not of
  the core.
- `ZERO_GAMMA` differs. PDE uses a one-sided first derivative in the grid coordinate. XScript sets
  the second derivative in the level to zero in a log grid. Values need to be compared again.
- PDE has uncommitted interface changes today. Integrate after they are committed.
- [ADR 0006](adr/0006-backward-pricing-and-exercise.md) records why there is no lattice adapter but
  says nothing about the PDE library.

### 3. Market covers fixings only

There is no `pricing::model` over Market discount curves, volatility surfaces, equity spot or repo
curves. Callers write the model themselves. `lognormal_model` and `path_model` can carry a term
structure; `diffusion_model` cannot (finding 1). The mapping from observable to fixing series is
also left to the caller.

### 4. DateTime adapter writes its own schedule

`periodic` ([datetime.h:58](../include/xscript/datetime.h#L58)) steps tenors and adjusts dates
itself, while DateTime has `datetime::schedule::generate_unadjusted_dates`. Observed behaviour,
weekend-only calendar, modified following:

| Start, end, tenor | Result | Note |
|---|---|---|
| 2028-01-05, 2028-08-07, 3M | April, July | the final broken period is dropped, not refused |
| 2028-01-31, 2028-04-28, 1M | February, March | April dropped: its unadjusted date 30 April is after the end. Documented |
| 2028-01-05, 2029-07-05, `1Y6M` | monthly dates | only by calling `reference_data` directly; the script language refuses the tenor |

[language.md](language.md) states that stubs are not supported and tells authors to compare with
`adjust(end, rule)`. A silently missing coupon period is still the likely booking error. Using the
DateTime schedule would change dates for some inputs, so it needs a decision and record tests.

The adapter also uses `try`/`catch`, which the workspace C++ rules disallow.

### 5. Instruments adapter is narrow

`make_swap` passes numbers per leg only (no stepped notionals or rates), always `PAY` for the first
leg's payer, no trade date, no clearing house, and a tenor end only. It returns the unresolved
trade; schedules and PV stay in Instruments, and `bind` refuses a swap script. This is consistent
with the documented scope. The command line checks swap syntax only.

### 6. Smaller items

- The Market and Instruments adapters are not in [CI](../.github/workflows/ci.yml), so a sibling
  change can break them unnoticed.
- [ADR 0008](adr/0008-records-and-adapters.md) still says there is no XGraph adapter.

## Recommendations

| Order | Action | Size |
|---|---|---|
| 1 | Make the grid and lattice refuse a model whose discount curve disagrees with `rate_` at the event and payment dates. Add the probe as a test. | small |
| 2 | Add Market and Instruments jobs to CI. | small |
| 3 | Decide on the PDE provider: replace the finite-difference provider with one built on the PDE library, keeping the tree. This adds a dependency and is an owner decision. | medium |
| 4 | Add a Market-backed model, after item 3 so it can carry term structures. | medium |
| 5 | Decide whether `periodic` should follow DateTime schedules and stub rules. | small, changes dates |

## How to integrate XScript with the existing PDE framework

This is the recommended reuse design; it does not require moving XScript's contract IR,
event/state planner or lattice implementation into PDE.

### Keep existing responsibilities

- XScript continues to own: parsing and binding, contract IR, lifecycle and state,
  payment/exercise decisions, pricing provider selection, and the trinomial lattice.
- PDE continues to own: grids, coefficient arrays, time stepping, linear solves,
  RANNACHER stepping and ADI for several space dimensions.
- A new adapter should translate XScript's `problem`, `plan` and `diffusion_model`
  interfaces into PDE grids, coefficients, storage and events.

The adapter should be an optional target in the Pricing library, not in core XScript.
PDE also brings LinearAlgebra and Logging, so the core library should keep no PDE include or
link dependency. A CMake `XSCRIPT_WITH_PDE` option is the likely shape, parallel to existing
optional adapters.

### One-factor phase

Use PDE objects for the existing single-underlying path:

1. Build a PDE `time_grid` from valuation today through the latest step. Convert XScript calendar
   dates to year fractions and mark XScript event dates. Use the RANNACHER direction and
   `steps_per_year_` as the regular step.
2. Build a logarithmic `space_grid` over the same spot range and grid point count as XScript
   currently constructs. The PDE `LOG` transformation can replace XScript's hand-built log axis.
3. Build one `pde_model_coefficients` for each step. In the log-coordinate equation, set:
   - diffusion to `0.5 * volatility^2`;
   - convection to `drift - 0.5 * volatility^2`;
   - reaction to `-discountRate`.
4. Use the reporting-currency discount curve, rather than a fixed `diffusion::rate_`, to build
   reaction and convection. If a model supplies term structure, update these arrays at each time
   step. Refuse providers that do not give one common, consistent discount value at every event
   and payment date.
5. Initialize a `pde_storage` with the terminal values and boundary configuration. The existing
   lower and upper `ZERO_GAMMA` choice should be compared against PDE's implementation before
   changing the provider; the repository already differs on this detail.
6. Loop backward over PDE time nodes. Between event dates, call `pde_scheme::initialize` and
   `pde_scheme::diffuse`. At event dates, apply XScript's existing `evaluate` and `apply`
   operations to the storage.

The one-factor event application should first use a generic
`pde_event::apply_` lambda that writes one or more storage solutions. This preserves XScript's
kernel-derived payoff, exercise and state transitions. The RANNACHER time grid supplies event
moment damping; PDE's built-in barrier, exercise and jump events can be used where they exactly
match XScript semantics, but they need not replace the generic IR operator.

### Multi-factor phase

The existing `joint_model` is suitable as the first multi-factor source. It already owns a factor
list, normal or lognormal mappings, a covariance matrix and a 64-factor limit.

For each jointly covered observable, derive a PDE coordinate and coefficients:

- equities and currency factors use log coordinates;
- CMS/rate factors use level coordinates;
- FX is a signed combination of log currency factors;
- equity correlated with FX uses the joint covariance matrix;
- reporting-currency payments use the joint reporting discount curve.

Build one `space_grid` per independent factor or observable, one `pde_model_coefficients` per
dimension, and give PDE the joint covariance matrix. The PDE ADI schemes already accept constant
correlation and node/time-dependent correlation blocks. This enables the existing worst-of,
correlated digital pair, quanto and FX use cases to move from XScript MC-only support to a PDE
alternative.

The first multi-factor implementation should use one reporting currency and reject:

- continuous contract states that need extra PDE dimensions;
- payment in a currency other than the reporting currency;
- observables not mapped by `joint_model::unsupported`;
- dimensions outside the PDE grid limits.

The grid storage should represent XScript contract states as solutions first, not as additional
space dimensions. Only once generic state-aware event replacement is proven should a continuous
state be promoted to a PDE space dimension.

### Migration and acceptance

Do not remove XScript's implementation in the first change. Run both providers against:

1. closed-form Black-Scholes calls and puts;
2. the existing grid-vs-lattice probe and term-structure mismatch cases;
3. correlated two-equity digitals and worst-of contracts;
4. FX/quanto contracts in the reporting currency;
5. autocall/exercise/state contracts;
6. barriers and knock-out/knock-in contracts;
7. PDE boundary, RANNACHER and grid-convergence tests.

The finite-difference provider can switch from `diffuse` to PDE after a tolerance comparison,
while retaining the lattice provider as it is. The first integrated provider should report
explicit unsupported reasons rather than silently fall back to the old implementation.

## Not covered

XGraph, XBind, CUDA, numerical accuracy of the pricing providers beyond the probes above, and the
behaviour of the PDE library itself.
