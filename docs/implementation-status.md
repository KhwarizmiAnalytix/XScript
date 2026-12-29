# Implementation status

Status against the
[technical analysis](XScript_Consolidated_Technical_Analysis.md). Baseline:
`8e5c19c3f64347a5dc7ecb389f2a83096707afb8`. CI has not run Milestone 0 yet.

| Milestone | Status | Present today | Missing |
|---|---|---|---|
| 0 Baseline and semantics | Done locally, CI not run | [Invariants](semantics.md), conflict detection, [regressions](../Testing/Cxx/TestSemantics.cpp), [benchmark](../Testing/Benchmark/BenchXScript.cpp) | A CI run of the corrected workflow |
| 1 Typed expressions and manifest | Partial | Typed immutable DAG, currency checks, source locations in diagnostics, `requirements` | Public Contract IR, schema version, richer types, mathematical functions, Boolean logic, observable descriptors, provider interface, canonical hash |
| 2 Schedules, events, state | Partial | Immutable snapshots, replay, pending payments, payment IDs, conflict policy | `language 2`, schedules, event agenda, state, termination, occurrence-aware IDs, R2 to R4 and R6 fixtures |
| 3 Executable IR and CPU | Missing | Reference interpreter, baseline benchmark | IR, verifier, code generation, batch evaluation, strict mode, cache |
| 4 Pricing registry, analytic, MC | Missing | | All |
| 5 PDE and lattice | Missing | | All |
| 6 CUDA | Missing | | All |
| 7 Exercise | Missing | | All |
| 8 Specialized and hybrid pricing | Missing | | All |
| 9 Integration, risk, release | Partial | CMake and Bazel packages, installed consumer, optional Instruments swap adapter | Persistence, Market and XGraph adapters, XBind, XBench, AAD, CI matrix |

## Milestone 0 limitations

- `advance` still ignores a conflicting value. Use `advance_strict`.
- Publication vintage is not part of a fixing identity.
- Benchmarks cover one small note on the interpreter. They are a local
  baseline, not a comparison. No XBench adapter was added.
- `lint-policy.yml` remains disabled with `if: false`, and CI runs no lint,
  sanitizer, clang-tidy, Windows or Instruments job.
