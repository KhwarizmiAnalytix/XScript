# Implementation status

Status against the
[technical analysis](XScript_Consolidated_Technical_Analysis.md). Baseline:
`8e5c19c3f64347a5dc7ecb389f2a83096707afb8`. Milestone 0 is commit `140a9c2` and
Milestone 1 is `c791ae2`. Milestone 2 is the commit that adds this line. CI has
run none of them.

| Milestone | Status | Present today | Missing |
|---|---|---|---|
| 0 Baseline and semantics | Done locally, CI not run | [Invariants](semantics.md), conflict detection, [regressions](../Testing/Cxx/TestSemantics.cpp), [benchmark](../Testing/Benchmark/BenchXScript.cpp) | A CI run of the corrected workflow |
| 1 Typed expressions and manifest | Done locally, CI not run | `language 2` types and functions, [contract IR](../include/xscript/ir.h), observable slots, provider interface, dump and fingerprint, [R1 fixtures](../Testing/Reference/r1.csv) | A CI run |
| 2 Schedules, events, state | Done locally, CI not run | Schedules, events, state, termination, occurrence-aware IDs, [event table in the IR](../include/xscript/ir.h), [DateTime adapter](../include/xscript/datetime.h), [R2, R3, R4 and R6 tests](../Testing/Cxx/TestEvents.cpp) | A CI run |
| 3 Executable IR and CPU | Missing | Reference interpreter, baseline benchmark | IR, verifier, code generation, batch evaluation, strict mode, cache |
| 4 Pricing registry, analytic, MC | Missing | | All |
| 5 PDE and lattice | Missing | | All |
| 6 CUDA | Missing | | All |
| 7 Exercise | Missing | | All |
| 8 Specialized and hybrid pricing | Missing | | All |
| 9 Integration, risk, release | Partial | CMake and Bazel packages, installed consumer, optional Instruments swap adapter | Persistence, Market and XGraph adapters, XBind, XBench, AAD, CI matrix |

## Milestone 2 limitations

- Events are expanded at `bind`. A contract is limited to 10,000 events, 200,000
  nodes and 100,000 payments.
- The command line tool has no calendars, and CI does not build the DateTime
  adapter.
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
