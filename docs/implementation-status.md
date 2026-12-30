# Implementation status

Status against the
[technical analysis](XScript_Consolidated_Technical_Analysis.md). Baseline:
`8e5c19c3f64347a5dc7ecb389f2a83096707afb8`. Milestone 0 is commit `140a9c2` and
Milestone 1 is `c791ae2`, Milestone 2 is `6eda3b2` and Milestones 3 to 9 are
`1b70785`. All checks so far were local, on one Apple silicon Mac. CI has run
none of these commits.

| Milestone | Status | Present today | Missing |
|---|---|---|---|
| 0 Baseline and semantics | Committed, CI not run | [Invariants](semantics.md), conflict detection, [regressions](../Testing/Cxx/TestSemantics.cpp), [benchmark](../Testing/Benchmark/BenchXScript.cpp) | A CI run of the corrected workflow |
| 1 Typed expressions and manifest | Committed, CI not run | `language 2` types and functions, [contract IR](../include/xscript/ir.h), observable slots, provider interface, dump and fingerprint, [R1 fixtures](../Testing/Reference/r1.csv) | A CI run |
| 2 Schedules, events, state | Committed, CI not run | Schedules, events, state, termination, occurrence-aware IDs, [event table in the IR](../include/xscript/ir.h), [DateTime adapter](../include/xscript/datetime.h), [R2, R3, R4 and R6 tests](../Testing/Cxx/TestEvents.cpp) | A CI run |
| 3 Executable IR and CPU execution | Committed, CI not run | [Executable IR](../include/xscript/executable.h), [numerical ABI](../include/xscript/kernel.h), block interpreter, [C++ compiler](../include/xscript/compiler.h), [differential tests](../Testing/Cxx/TestExecutable.cpp), [R5 example](../Examples/QuantoBarrier.trade), [benchmark](../Testing/Benchmark/BenchKernels.cpp) | A CI run |
| 4 Pricing registry, analytical and Monte Carlo | Committed, CI not run | [Interfaces and planner](../include/xscript/pricing.h), [reference model](../include/xscript/black_scholes.h), [tests](../Testing/Cxx/TestPricing.cpp), [guide](pricing.md) | A CI run |
| 5 PDE and lattice | Committed, CI not run | [Grid and tree solver](../src/pde.cpp), [R1 and state-grid tests](../Testing/Cxx/TestBackward.cpp), [lattice tests](../Testing/Cxx/TestJoint.cpp) | A CI run |
| 6 CUDA | **Not met** | Generated source, [host emulation](../Testing/Cuda) | `nvcc` build, GPU runs, runtime adapter |
| 7 Exercise | Committed, CI not run | `exercise(party)`, grid, tree and [regression](../src/simulation.cpp) providers, R7 against a tree | Upper bounds, more underlyings and states |
| 8 Specialized and hybrid pricing | Committed, with limits below | Linear decomposition, approximation policy, control-variate hybrid, [joint model](../include/xscript/joint.h), [extension example](../Examples/Extension/SpecializedProvider.cpp) | Composable plan nodes, a calibrated rate model |
| 9 Integration, risk, release | Partial | [Trade records](persistence.md), [risk and adjoint](pricing.md), Market adapter, XBind Python module, [XGraph adapter](persistence.md#xgraph), [XBench suite](../Testing/XBench), version 0.2.0 and [changelog](../CHANGELOG.md), CI jobs | GPU, a tagged release, a CI run |

## Enhancement plan progress

Uncommitted. See the [capability matrix](capability-matrix.md) for what was
checked, on what, and the proposed pilot scope.

| Items | State |
|---|---|
| XS01 to XS09 | The review cases are [regressions](../Testing/Cxx/TestConsistency.cpp) and pass |
| XS10, XS22 | Record format 2 with `migrate_v1` |
| XS11, XS12 | Matrix written and R2 qualified locally; scope and tolerances await approval |
| XS13, XS14 | `explain` and `compare`; no calendars on the command line, and branches inside event state updates are not listed as conditions |
| XS15, XS16 | Adapters, Python, XBench, macOS and Linux arm64 builds pass locally; CI not run |
| XS17 | Not done: needs the team's current process and measured effort |
| XS18 to XS21 | Not started; conditional on XS17 |

## Remaining plan

In order. Each step is done when its evidence is in the repository.

| # | Work | Closes | Done when | Needs |
|---|---|---|---|---|
| 1 | Push and make CI pass on Linux and macOS, with the compiler and sanitizer job | All | A green run | Permission to push |
| 2 | Commit the technical analysis, which this page links to | All | The link resolves in a clone | Its owner's decision |
| 3 | CUDA runtime adapter, then R0 to R6 on a device against the CPU, and reuse across batches and bumps | 6 | Differential tests and timings from real hardware | An NVIDIA GPU and `nvcc` |
| 4 | Independent references for R2 to R6 under the joint model | 8 | A second implementation agrees within its error | Nothing |
| 5 | Composable pricing-plan steps with one justified hybrid | 8 | A plan reports each component and rejects wrong assumptions | Nothing |
| 6 | Calibrated rate model behind the pricing interfaces | 8 | CMS values consistent with discounting | A choice of model and market data |
| 7 | Dual upper bound for exercise; regression with contract state and more underlyings | 7 | Bounds bracket the R7 references | Nothing |
| 8 | Adjoint sensitivities for several factors | 9 | Agreement with bumps on smooth payoffs | Step 4 |
| 9 | CI for the DateTime and Market adapters, Python module and XBench suite; Bazel package with `XScript::Pricing` | 9 | Jobs in the workflow | Step 1, sibling repositories in CI |
| 10 | CI for the XGraph adapter and a Bazel target | 9 | Jobs in the workflow | Step 1, XGraph in CI |
| 11 | Tagged 0.2.0 release | 9 | A tag with tested installation | Steps 1, 2 and 9 |

## Milestones 5 to 9 limitations

- No GPU result of any kind exists. See [ADR 0007](adr/0007-cuda-source.md).
- The XGraph adapter needs XGraph `7a491cb` or later on macOS, has no CI job and
  has no Bazel target.
- The joint model is a flat reference model. It reports one currency, and its
  rates do not feed discounting. See [ADR 0009](adr/0009-joint-model-lattice-adjoint.md).
- The grid, tree and regression handle one underlying. Under the joint model
  R2 to R6 have Monte Carlo values with no independent reference.
- Adjoint sensitivities cover one underlying under Black-Scholes and continuous
  payoffs, so none of R2 to R6.
- Regression gives a lower bound for the holder and no dual bound.
- Bump sensitivities are for the Black-Scholes reference model and
  deterministic methods.
- Records have no publication vintage, settlement status or integrity check.
  Format 2 detects a ledger that disagrees with its own terms, not a consistent
  rewrite of both.
- CI does not build the Market adapter or the Python module.
- The Bazel distribution does not include `XScript::Pricing`.
- Lint over all files cannot find DateTime headers, so it fails on
  `TestDateTime.cpp` and `market.h`. `verify.sh` builds both.

## Latest interpreter benchmark

Median of seven interleaved runs of `bench_xscript`, ns per call, same machine:

| Operation | Milestone 2 | Now |
|---|---|---|
| parse | 3,194 | 3,187 |
| bind | 788 | 810 |
| advance | 431 | 387 |
| evaluate | 421 | 400 |

The machine was under other load, so compare these two columns only.

## Milestone 4 limitations

- R2 to R6 need the joint model added after this milestone.
- The only analytical distribution is lognormal. Bachelier is not implemented.
- No quasi-Monte Carlo or currency conversion.
- Monte Carlo is single threaded.

## Milestone 3 limitations

- Kernels are scalar. There is no SIMD, threading or expression-template backend.
- Native compilation is POSIX and CMake only. Bazel builds the block interpreter.
- The benchmark is not integrated with XBench, and no materializing baseline was
  built to compare memory against.
- R5 is checked as discretely monitored cash flows. No model prices it.
- Kernel diagnostics have no file name, and their column can differ from the
  reference evaluator's.

## Milestone 3 benchmark

Apple M4 Pro, Homebrew Clang 23.1.7, `-O3` library, `-O2` kernels, one thread,
`bench_kernels`, median of five runs. The reference column is `evaluate` on the
same scenarios; it includes building each contract state.

| Contract | Nodes | Compile (ms) | Reference (ns/path) | Interpreter | Native |
|---|---|---|---|---|---|
| TwoDateNote | 17 | 298 | 377 | 49 | 53 |
| WorstOfNote | 104 | 329 | 1,899 | 248 | 145 |
| Hybrid, one year daily | 2,991 | 709 | 88,382 | 11,606 | 1,630 |
| Hybrid, five years daily | 15,056 | 2,413 | 403,140 | 84,593 | 5,679 |

Input buffers are 9 bytes per observation and path. Scratch is 16 bytes per node
and thread. Model path generation is not included.

## Milestone 2 limitations

- Events are expanded at `bind`. A contract is limited to 10,000 events, 200,000
  nodes and 100,000 payments.
- The command line tool has no calendars of its own. A DateTime build loads them
  with `--calendar`.
- There is no `when` clause. Events require a live contract.
- There are no running minimum or target primitives. They are written with state.
- `requirements` lists every past and future observation a payment depends on,
  which is long for daily schedules.
- R2 to R4 and R6 check path cash flows. No model prices them.
- `ir.h` structures changed size, so code that calls `inspect` and was built
  against Milestone 1 must be rebuilt.
- Against Milestone 1, `advance` and `evaluate` of `TwoDateNote` are 6% to 9%
  slower, as evaluation must handle long state chains. Both remain faster than
  after Milestone 0. `parse` is 5% to 6% slower than after Milestone 1.

## Milestone 1 limitations

- `parse` of `TwoDateNote` is about 6 to 8% slower than after Milestone 0, as
  nodes now carry units and spans. `advance` and `evaluate` are faster.
- `Rate` is a plain number, without its own dimension.
- `reference_data` covers calendars only. Identifiers are used as bound.
- `worst_of` and `best_of` are written as `min` and `max`. Weighted sums are
  plain arithmetic.
- The fuzz check is a fixed-seed mutation loop, not coverage-guided fuzzing.
- R1 checks path cash flows only. No model prices them.

## Milestone 0 limitations

- `advance` still ignores a conflicting value. Use `advance_strict`.
- Publication vintage is not part of a fixing identity.
- Benchmarks cover one small note on the interpreter. They are a local
  baseline, not a comparison. No XBench adapter was added.
- `lint-policy.yml` remains disabled with `if: false`, and CI runs no lint,
  sanitizer, clang-tidy, Windows or Instruments job.
