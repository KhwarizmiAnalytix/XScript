# Implementation status

Status against the
[technical analysis](XScript_Consolidated_Technical_Analysis.md). Baseline:
`8e5c19c3f64347a5dc7ecb389f2a83096707afb8`. Milestone 0 is commit `140a9c2`
and Milestone 1 follows it. CI has run neither.

| Milestone | Status | Present today | Missing |
|---|---|---|---|
| 0 Baseline and semantics | Done locally, CI not run | [Invariants](semantics.md), conflict detection, [regressions](../Testing/Cxx/TestSemantics.cpp), [benchmark](../Testing/Benchmark/BenchXScript.cpp) | A CI run of the corrected workflow |
| 1 Typed expressions and manifest | Done locally, CI not run | `language 2` types and functions, [contract IR](../include/xscript/ir.h), observable slots, provider interface, dump and fingerprint, [R1 fixtures](../Testing/Reference/r1.csv) | A CI run |
| 2 Schedules, events, state | Partial | Immutable snapshots, replay, pending payments, payment IDs, conflict policy | Schedules, event agenda, state, termination, occurrence-aware IDs, value-level `if`, R2 to R4 and R6 fixtures |
| 3 Executable IR and CPU | Missing | Reference interpreter, baseline benchmark | IR, verifier, code generation, batch evaluation, strict mode, cache |
| 4 Pricing registry, analytic, MC | Missing | | All |
| 5 PDE and lattice | Missing | | All |
| 6 CUDA | Missing | | All |
| 7 Exercise | Missing | | All |
| 8 Specialized and hybrid pricing | Missing | | All |
| 9 Integration, risk, release | Partial | CMake and Bazel packages, installed consumer, optional Instruments swap adapter | Persistence, Market and XGraph adapters, XBind, XBench, AAD, CI matrix |

## Milestone 1 limitations

- `parse` of `TwoDateNote` is about 6 to 8% slower than after Milestone 0, as
  nodes now carry units and spans. `advance` and `evaluate` are faster.
- `Rate` is a plain number, without its own dimension.
- There is no reference-data interface. Identifiers are used as bound.
- A date cannot be offset. A settlement lag needs its own `Date` parameter.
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
