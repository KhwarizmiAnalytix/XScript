# XScript — Consolidated Technical Review, Compiler Architecture and Implementation Plan

**Standalone technical specification and implementation plan for Codex**\
**Date:** 2026-12-29\
**Reference repository:** https://github.com/KhwarizmiAnalytix/XScript\
**Reviewed baseline:** `8e5c19c3f64347a5dc7ecb389f2a83096707afb8` (2026-12-28)\
**Status:** Consolidated review of the pinned baseline and proposed target architecture. Reinspect the current branch before implementation; do not assume the reviewed baseline is still HEAD. This document replaces the earlier plan for use as a single working specification; the previously saved file is not modified.

## Executive summary and reading guide

**This is the consolidated, standalone design and implementation specification for XScript.** It incorporates the repository audit, CPU/GPU code-generation discussion, cross-asset exotic requirements, PDE/MC/closed-form pricing discussion, and the distinction between runtime expression DAGs, C++ expression templates, vectorisation and financial payoff decomposition. It retains and extends the earlier implementation roadmap so Codex can use this single file instead of reconstructing the conversation.

The repository review is historical evidence for the pinned commit, not a new inspection of HEAD. Architecture, proposed APIs and language examples below are recommendations, not claims that those features already exist. The user's key design decisions are: **focus on exotic/cross-asset contracts (not native swap construction); generate efficient CPU/GPU numerical code; support multiple compatible numerical pricing methods; and use the performance philosophy of expression templates with runtime-defined contracts.**

### Questions answered by this document

| Discussion question | Consolidated design answer | Read |
|---|---|---|
| What does XScript already do well? What is missing? | Reuse the existing typed DAG and lifecycle; close replay, type, state and provider gaps. | §§2–2A |
| Why focus on exotic cross-asset payoffs instead of swaps? | Financial contract DSL, typed observables, bounded schedules and event state; native valuations remain external. | §§1, 3–3A |
| Can XScript generate CPU and GPU code? | Runtime semantic DAG → validated executable IR → fused numerical kernels, with optional backend providers. | §§4–4A, 6–6A |
| Is expression decomposition equivalent to vectorisation? | No; decomposition exposes dependencies; vectorisation applies an operator to independent lanes; fusion avoids intermediates. | §4A |
| Can XScript benefit from C++ expression templates? | Yes, as a lowering/codegen philosophy and optional compile-time numerical backend; runtime graph remains authoritative. | §4A |
| Can one contract support PDE, MC and closed form? | Yes when a compatible model and method provider can implement its semantics; the planner must detect ineligible methods. | §§5–5A |
| How can it work with other KhwarizmiAnalytix and external libraries? | Public provider/adapter contracts, dependency separation, stable market keys and immutable compiled kernels. | §§7–7A |
| What must Codex implement, and in what order? | Ten gated milestones with reference products, explicit acceptance tests and quantitative benchmark policy. | §§8–11 |

### Core design decision

```text
User-defined financial contract (runtime)
    ↓
Immutable typed contract DAG + event/state/control-flow IR
    ├── Historical interpreter: contract reduction, replay, pending obligations
    ├── Analysis: observable requirements, state-space, payoff patterns
    └── Validated executable IR
          ├── Fused CPU/SIMD numerical operators
          ├── Fused CUDA/HIP numerical operators
          └── Method-specific lowering: MC path / PDE grid / analytic dispatch
                    ↓
          External models + pricing algorithms + market providers
                    ↓
          PV, sensitivities, exposure, cash flows, provenance
```

This separation keeps the compiler reusable, makes pricer choice independent of contract text, and allows one booking template to be reused across market scenarios and hardware architectures. It also distinguishes three unrelated meanings of 'graph': the contract expression/control-flow graph, the numerical execution graph, and XGraph's application-level dependency graph.

## 0. Instructions to Codex

Implement this plan incrementally in XScript. The deliverable is an independent, model-agnostic DSL and compiler for complex, path-dependent, cross-asset derivatives. Do not interpret this plan as a requirement to implement every milestone in one PR.

1. Read the current `README.md`, `docs/language.md`, `docs/design.md`, public headers, source, tests, build configuration, repository instructions and relevant sibling library APIs. Report the exact starting commit and working-tree status. Preserve unrelated work.
2. Compare the current implementation against this plan; mark already-completed items and adjust proposed names to the actual conventions. Use the existing build/test style and avoid gratuitous layout changes.
3. Execute **one milestone at a time**, in small reviewable commits. For each milestone, first state its scope, interfaces, assumptions, and acceptance tests; implement the narrowest complete vertical slice; run the tests; then report results and remaining issues. Do not advance to the next milestone on failing tests without documenting and resolving the blocker.
4. Keep each change backward-compatible with `language 1` wherever practical. Introduce explicit language and ABI/version boundaries for incompatible changes. Preserve original v1 tests and examples.
5. Do not add a dependency merely to anticipate future use. Keep the core dependency-free (C++20 standard library); optional host adapters and backends own their external dependencies. Do not rewrite DateTime, Market, Instruments, Graph/XGraph, LinearAlgebra, Solvers, XBind or XBench inside XScript.
6. No native swap/IRS product engine expansion: generic exotic payoffs are the objective. Existing native-swap support may remain as a compatibility adapter, but it does not drive the core architecture. Do not remove it without checking users and compatibility obligations. If a complex hybrid needs a native product value as an observable, use an optional external adapter.
7. Treat correctness as more important than speed. Establish independent reference results before optimization. Never silently change contractual semantics, pricing measure, exercise rights, observation timing, settlement, precision, or numerical method. Unsupported cases return actionable diagnostics.
8. Do not invent benchmark results, test passes, or sibling APIs. Validate the actual build, inspect actual source, and clearly distinguish measured results from proposed targets. Never modify sibling repositories without explicit authorization.
9. Keep an implementation status table in the repository (e.g. `docs/implementation-status.md`) with milestone, status, commit, evidence, and known limitations. Create an ADR (architecture decision record) for significant changes to IR, time semantics, numerical semantics, and backend ABI.

Suggested first Codex prompt: **Implement Milestone 0 only, using this document as the design contract. Inspect the current repository, establish the baseline, implement the listed corrections and tests, and report exact results. Do not implement subsequent milestones yet.**

---

## 1. Product and architectural objectives

### 1.1 What XScript is

XScript describes financial contracts whose complexity makes a dedicated C++ pricer class for every product unattractive. It should compile the same product definition into numerical operators for different pricing methods, without requiring the user to rewrite the payoff.

The central goals are:

- Express rich equity, FX, rates, inflation, commodity, credit and mixed-asset payoffs.
- Model dated and conditional cash flows, bounded repetitive schedules, path-dependent state, automatic termination, barriers and discretionary exercise.
- Inspect requirements and reduce a contract against known history, retaining an auditable residual contract.
- Compile numerical contract operators for high-performance CPU and GPU execution.
- Support closed-form, semi-analytical, Monte Carlo (MC), quasi-Monte Carlo (QMC), PDE, lattice and mathematically justified combinations of these methods.
- Make models, pricing methodology, compute backend and market-data implementation independent choices.
- Allow external quantitative libraries to consume the contract representation without depending on the KhwarizmiAnalytix pricing ecosystem.

### 1.2 What XScript is not

- It is not a replacement for Instruments or a library of ordinary swaps, deposits, vanilla bonds, etc.
- It does not own curve construction, calibration, fixing databases, model dynamics, correlation calibration, random-number engines, numerical linear algebra or a general PDE solver.
- It does not promise that arbitrary contracts admit closed forms, low-dimensional PDE solutions, or useful AAD Greeks.
- It is not a general-purpose programming language: no unrestricted I/O, recursion, dynamic evaluation, arbitrary foreign calls, unbounded loops, or user-generated native code injection.
- Do not silently replace exact models/payoffs with approximations to fit a backend.

### 1.3 Independent contract, model, method and hardware axes

| Axis | Examples | Owner |
|---|---|---|
| Contract | Hybrid autocall, TARF, memory coupon, CMS range accrual | XScript |
| Financial model | Black, Heston, Cheyette, joint equity/FX/rates | External model provider |
| Numerical method | Formula, quadrature, MC, PDE, lattice | Pricing provider / orchestration |
| Hardware execution | CPU, SIMD, CUDA, HIP | Optional execution backend |

A contract is not a model; a model is not a numerical solver; a GPU is not a pricing method.

### 1.4 Target architecture

```mermaid
flowchart TD
  DSL[Versioned .trade source] --> FRONT[Parser / type checker / schedule binding]
  FRONT --> IR[Model-independent contract and event IR]
  IR --> LIFE[Historical lifecycle / residual contract]
  LIFE --> IR2[Residual contract IR and state]
  IR --> ANALYSIS[Requirement and state-space analysis]
  IR2 --> ANALYSIS
  MODEL[Model provider: dynamics / observables / measures] --> PLAN[Pricing planner and capability registry]
  ANALYSIS --> PLAN
  PLAN --> ANA[Analytical or semi-analytical adapter]
  PLAN --> MC[MC / QMC adapter]
  PLAN --> PDE[PDE / lattice adapter]
  PLAN --> HYB[Hybrid pricing plan]
  IR --> LOWER[Lowering and numerical compiler IR]
  LOWER --> CPU[Interpreter / generated C++ / optional LLVM]
  LOWER --> GPU[CUDA / optional HIP]
  CPU --> MC
  GPU --> MC
  CPU --> PDE
  GPU --> PDE
  ANA --> RESULT[PV / risk / error / provenance]
  MC --> RESULT
  PDE --> RESULT
  HYB --> RESULT
```

CPU/GPU code generation is used to compile numerical operators, not to infer model dynamics. Analytical methods may use existing scalar or vectorized implementations without a generated kernel.

## 2. Baseline to preserve and improve

The reviewed version has a small C++20 core: `include/xscript/xscript.h`, `src/parser.cpp`, `src/model.h`, `src/lifecycle.cpp`, `src/values.cpp`, and `src/main.cpp`.

- Immutable expression DAG with typed nodes, currency, source locations, static availability checks and shared `let` expressions.
- `parse`, `bind`, `requirements`, `advance`, `evaluate`; immutable snapshots, lazy selection of conditional branches and per-operation value caching.
- Fixed dates, simple typed parameters (`Party`, `Index`, `Number`, `PositiveNumber`), arithmetic and comparisons, conditional payments; a native swap adapter exists but is not the focus.
- On the reviewed commit, the core C++ tests passed when independently compiled using GCC 14.2/C++20 with warnings treated as errors. Local CMake/Bazel and native Instruments tests were not independently run. Actual CI showed a Bazel action-version resolution failure, three successful core jobs, one cancelled core job and one skipped lint job. Recheck all status before acting.
- The current `advance` stores first-seen observations using `try_emplace`. Conflicting values are ignored by design unless the caller replays the original booking; add explicit conflict handling in a compatible or versioned API. Exact floating-point comparisons are intentional but must be specified and tested.
- Existing `evaluate()` calls lifecycle `advance()` to the latest possible cutoff. Keep this reference path but introduce a separate compiled numerical execution path; avoid copying lifecycle states per simulated path.

## 2A. Deep repository assessment (pinned baseline)

### 2A.1 Source-level review and evidence

The reviewed snapshot was downloaded from the public GitHub repository; the archive recorded SHA `8e5c19c3f64347a5dc7ecb389f2a83096707afb8`, which renamed TradeScript to XScript and added shared build/lint tooling. The previous commit was `44fd81abe322cdbc864b7274b3838ffe4629b5bc`. Source files referenced here should be inspected again when Codex starts, because this specification does not presume HEAD has remained unchanged.

| File / surface | What the reviewed code implements | Assessment |
|---|---|---|
| [`src/parser.cpp`](https://github.com/KhwarizmiAnalytix/XScript/blob/8e5c19c3f64347a5dc7ecb389f2a83096707afb8/src/parser.cpp) | Lexer, precedence parser, typed expressions, money/currency validation, static temporal checks; bounded source size, expression depth/node count, guard expansion | Good starting point; v1 grammar is too limited for reusable exotic contracts. |
| [`src/model.h`](https://github.com/KhwarizmiAnalytix/XScript/blob/8e5c19c3f64347a5dc7ecb389f2a83096707afb8/src/model.h) | `program`, `expression`, `obligation`, `guard`, `state`; graph nodes stored by integer ID, guarded payments, shared program | Preserve indexed immutable graph; move towards structured, public semantic IR and explicit events/state. |
| [`src/lifecycle.cpp`](https://github.com/KhwarizmiAnalytix/XScript/blob/8e5c19c3f64347a5dc7ecb389f2a83096707afb8/src/lifecycle.cpp) | Per-operation memoized recursive interpreter, bind/requirements/advance/evaluate, snapshot copying, lazy guard evaluation and stable source payment IDs | Valuable reference semantics; replay and observation provenance need strengthening; repeated MC evaluation must avoid lifecycle copy. |
| [`src/values.cpp`](https://github.com/KhwarizmiAnalytix/XScript/blob/8e5c19c3f64347a5dc7ecb389f2a83096707afb8/src/values.cpp) | Date and finite number parsing | Sufficient for v1; extend parameter/reference data semantics without reimplementing market calendars. |
| [`include/xscript/xscript.h`](https://github.com/KhwarizmiAnalytix/XScript/blob/8e5c19c3f64347a5dc7ecb389f2a83096707afb8/include/xscript/xscript.h) | Small public API; immutable `script`/`contract`, typed-ish observation/payment records, string-map terms and fixings | Clean but opaque: external pricers need structured inspection, not only textual guards and potential payments. |
| `include/xscript/instruments.h` | Optional standalone native swap construction | Compatibility adapter only; do not extend native product construction as the main design. |
| `src/main.cpp`, `Examples/` | CLI for check, requirements, advance and evaluate; examples of fixed payments, bond, European call, two-date note and native OIS | Excellent for debugging and regression; add `inspect`, `compile`, pricing-plan and differential execution commands when their APIs exist. |
| `Testing/` and CI | C++ contract tests, swap terms, optional native comparison, consumer and CLI checks; setup-tool tests | Good seed suite; add property, fuzz, cross-method, CPU/GPU and cross-asset reference tests. |

The internal DAG stores arithmetic, observation and input nodes. Expression nodes carry operation, type, location, currency, availability, child IDs and depth. `let` aliases correctly share a single node. A payment contains a source-order ID, amount node and expanded ordered guard path. The current representation therefore captures simple contingent cash flows well. It is not yet a full event-driven decision program: state transitions, schedules, bounded loops, exercise rights and complete structured introspection are missing.

Current public entry points are:

```cpp
script parse(std::string_view source, std::string file = "<input>");
contract bind(const script&, const terms&);
std::vector<requirement> requirements(const contract&);
advancement advance(const contract&, day through, const fixings&);
std::vector<cash_flow> evaluate(const contract&, const fixings&);
```

The current `fixing_key` is essentially index string plus date, and `terms` is a string-to-string map; the value parser converts numeric parameters at binding. This is intentionally small, but a v2 market interface must distinguish canonical observable identity, quotation units, currency, reference terms, date/time and availability. `requirements()` can be the basis for dependency requests; its existing string conditions are for humans, not an adequate compiler or pricing interface.

### 2A.2 Independently verified results and CI

| Check | Result at reviewed baseline | Scope |
|---|---|---|
| Direct GCC 14.2 C++20 compilation with `-Wall -Wextra -Wpedantic -Werror -O2` | Passed | Core static library, contract test, swap-terms test, C++ consumer, CLI |
| Contract tests and core test executables | Passed | Existing note scenarios, semantics, parser diagnostics and basic construction |
| CLI two-date note | EUR 550 for first fixing 95, final fixing 55, initial 100 | Matches repository reference example |
| Python setup-tool tests | 15 passed | Tooling unit tests, not an actual Bazel build |
| Full CMake/Bazel workflow, sanitizer, native Instruments PV | Not independently executed | Required dependency/tool availability was missing on the review host; repository's own macOS report recorded additional passes. |
| GitHub Actions | Ubuntu static/shared and macOS static passed; macOS shared cancelled; Bazel failed at setup; lint skipped | Public CI status at review time, not a current CI claim. |

The [actual Bazel job](https://github.com/KhwarizmiAnalytix/XScript/actions/runs/52376286833/job/162005034999) reported that `bazel-contrib/setup-bazel@v0.15.0` could not be resolved. This was an action setup failure before compilation, not a demonstrated Bazel/C++ build failure. Revalidate the action reference and current job status before changing it. The reviewed lint policy job was disabled (`if: false`); the native adapter was not covered by the core build matrix. The repository's [build/test report](https://github.com/KhwarizmiAnalytix/XScript/blob/8e5c19c3f64347a5dc7ecb389f2a83096707afb8/docs/review-build-and-test.md) also flags a CMake clang-tidy override, stale rename-related convenience symlinks, and incomplete parity of packaged Bazel features. Treat these as items to confirm, not reasons to redesign the language.

### 2A.3 Reproducible semantic and architectural findings

**Finding A — conflicting history is silently ignored.** `advance()` uses `try_emplace` on known fixings; it intentionally retains the first value. A small independent test with a 100 redemption threshold and payouts 1080/1000 demonstrated: initial fixing 100 selects 1080; later supplying 95 to the residual snapshot still produces 1080; replay from the original booking with 95 produces 1000. The expected replay semantics are documented, but silent conflict acceptance is poor production behavior. Design a diagnostic/explicit correction policy, with v1 compatibility considered. Do not mutate history in place or pretend already-issued obligations disappear.

**Finding B — ambiguous availability declarations.** Two observations with the same bound index/date but two different declared publication dates were accepted in a test. They may reflect intentionally different observation policies, but the current key stores only one fixing value. Define the difference between event-use availability, publication identity/vintage and canonical fixing identity. Reject contradictions or represent the distinction explicitly; never resolve by accidental insertion order.

**Finding C — precision policy is observable.** A constant condition equivalent to `0.1 + 0.2 == 0.3` took the false branch under the current exact `double` policy. This is expected binary floating point, not itself a compiler defect. Contractual comparison and rounding rules must be defined and carried across code generation. Do not repair this with a global epsilon, which could change a barrier's legal/economic definition.

**Finding D — per-path evaluation is expensive by construction.** The current interpreter allocates a cache per operation, uses string/map lookups, scans all expression nodes for supplied history, copies contract state during `advance()` and copies guard paths into obligations. `evaluate()` calls `advance()` through `day::max()`. This is sensible for immutable lifecycle snapshots and simple examples, but it couples scenario pricing to history/state-management overhead. Preserve the interpreter as oracle; separate numerical execution into prepared, indexed buffers and fused operators with reusable workspace. Actual runtime cost must be measured, not inferred as a speedup percentage.

**Finding E — public contract structure is not yet sufficient for method dispatch.** The interpreter knows typed nodes internally, but an external PDE/analytical compiler cannot soundly reconstruct conditional event operators from textual requirements. Export a versioned semantic IR plus read-only visitors/inspection, not every private struct. Derive event instructions, observation slots, state layout and analytical patterns from that representation.

**Finding F — the native-swap branch cannot unify contract semantics.** Current `bind()` rejects standalone swaps and directs the caller to the adapter; native product schedule/market semantics live outside the scripted path. Do not generalize this branch into a native-instrument factory catalogue. Replace the need for special cases by generic model-consistent valuation observables/adapters only where hybrid products call for them. The normal exotic payoff core must not depend on Instruments.

### 2A.4 Severity and strategy

| Priority | Issue | Direction |
|---|---|---|
| P0 | Fixing identity/conflict, timing, deterministic diagnostics, CI baseline | Correctness gate |
| P1 | Reusable typed terms, schedules, event state and structured requirements | Exotic-contract language |
| P1 | Public semantic IR + validated executable IR, fused CPU path | Numerical engine foundation |
| P1 | Method eligibility/provider interface | Model-independent pricing |
| P2 | PDE event operators, MC, formula and semi-analytical dispatch | Multi-method pricing |
| P2 | CUDA, cache/workspace, cross-asset scenarios | Accelerated numerical execution |
| P3 | Optional HIP, LLVM, AAD, hybrid plan optimizations | Evidence-driven extensions |

Do not rewrite the parser and DAG simply to change style. Use the existing tested semantics as the first lowering target and progressively add v2 capability. The value of XScript is that the same dated, contingent contract can be inspected, reduced and compiled; preserve all three.

## 3. Language and contract semantics

### 3.1 Financial types and observables

Introduce the minimal strongly typed primitives needed for hybrid products. Do not proliferate special types without a defined semantic distinction.

| Category | Required types / rules |
|---|---|
| Scalar | Real, integer/counter, Boolean; positive/nonnegative constraints where justified |
| Financial dimensions | Money (currency-qualified), rate, dimensionless ratio, amount, FX rate with an explicit quote convention |
| Time | Date, tenor, schedule, event date; timestamp/publication if explicitly supported |
| Identifiers | Party, currency, observable ID, calendar ID, convention ID |
| Collections | Statically bounded arrays/baskets, typed tuples/records where needed |
| Observable descriptor | Kind, canonical key, currency, index/underlying, fixing/observation date, relevant tenor or other terms, availability |

Observable kinds should cover equity spot/index, FX pair, IR fixing, CMS rate, inflation index, commodity price, credit/event status, and extensible external observable types. A CMS quote, a swap rate computed from the model and a historical fixing are not interchangeable. The provider explicitly defines what each requested observation means and how it is produced.

Use integer observation slots in executable kernels, not strings. Preserve canonical IDs and source locations in the metadata for diagnostics. Support parameterized dates, tenors, notional, currency, barrier levels, spreads and baskets. Reject incompatible currency arithmetic and implicit FX conversions. FX conversion must use a correctly oriented typed FX quote and explicit conversion time/rule.

### 3.2 Event-driven state

Do not extend the expression DAG into a mutable global variable graph. Retain pure expressions and add a separate contract event representation:

- Named schedules expanded at binding with explicit, finite bounds.
- A deterministic event agenda: observation, publication, state update, coupon, automatic redemption, exercise opportunity, contractual termination, payment/settlement.
- Explicit state variables with typed initial values and event-local transitions. Examples: memory count, accrued coupon, running sum/minimum, target amount, knocked-in Boolean, alive flag.
- Defined ordering of events sharing a date/time. Observation/event/payment dates may differ; require availability compatible with the decision. If v2 is date-only, clearly reject products requiring intra-day ordering not representable by the dialect.
- A termination event stops future contractual decisions, but **does not delete previously emitted or pending obligations**, including cash flows with later settlement dates.
- State transitions are deterministic given admissible observations and the specified exercise decisions. Historical reduction must support missing fixings, late fixings and replay, with no silent forward-fill or forecast use in historical mode.
- Discrete monitoring and continuous monitoring are distinct. Continuous barriers require a method-specific continuous-monitoring capability or an explicitly requested, documented approximation. Daily monitoring is not equivalent to continuous monitoring.

Use a sequential statement model within an event, with explicitly defined `let` scope, state assignment and branch rules. Compile this semantics to SSA or a typed register IR with control flow. Disallow unbounded loops or recursion. Bound schedule expansion, IR size, expression depth, state size and emitted payment capacity.

### 3.3 Financial standard library (initial scope)

Start with `min`, `max`, `abs`, `clamp`, typed arithmetic, comparison, short-circuit Boolean operations, `exp`, `log`, `sqrt`, `pow`, basket reducers (`worst_of`, `best_of`, weighted sum), bounded reductions, and explicit FX conversion. Implement `running_sum`, `running_min/max`, memory, target and barriers using event-state primitives first, then add syntactic sugar when semantics are established. Reuse typed primitives instead of one special opcode per product.

Division by zero, invalid log/sqrt, non-finite arithmetic and missing active observations must produce deterministic error status and source mapping. Inactive branches must not accidentally evaluate an invalid expression or demand an observation. Define floating-point and contractual rounding policies per operation; do not add a global tolerance to barrier comparisons.

### 3.4 Contract identity and persistence

Separate the immutable template, bound trade, lifecycle snapshot, and numerical workspace. Use stable IDs: product/version + booking ID + event occurrence + payment instruction ID. A source-order ID alone is insufficient for repeated schedules and durable accounting. Serialize the signed-off contract source or canonical IR, language version, typed bound terms, reference-data/convention versions, known fixings and their provenance, current contractual state, pending obligations, and emitted IDs (or an external idempotent event ledger). Corrections require explicit replay/reconciliation. Persistence must not imply settlement; the settlement system owns actual settlement status.

### 3.5 Proposed DSL example (illustrative, not implemented)

```text
language 2
trade HybridAutocallable(
    issuer: Party, holder: Party,
    eq_eur: Equity, eq_usd: Equity, fx: FxRate,
    cms10y: RateIndex, cms2y: RateIndex,
    notional: Money, coupon: Rate,
    start: Date, maturity: Date
) {
    let s0_eur = observe(eq_eur, start)
    let s0_usd = observe(eq_usd, start)
    let fx0 = observe(fx, start)

    state memory: Integer = 0
    state knocked_in: Boolean = false
    state alive: Boolean = true

    schedule daily = business_days(start, maturity, observation_calendar)
    schedule quarterly = schedule(start, maturity, 3M, coupon_convention)

    # On a shared date: monitor first, then coupon, then autocall, then maturity.
    on daily when alive {
        let worst = min(observe(eq_eur) / s0_eur,
                        observe(eq_usd) / s0_usd)
        if worst < 0.60 { knocked_in = true }
    }

    on quarterly when alive {
        let worst = min(observe(eq_eur) / s0_eur,
                        observe(eq_usd) / s0_usd)
        let x = observe(fx) / fx0
        let spread = observe(cms10y) - observe(cms2y)
        memory = memory + 1

        if worst >= 0.80 and x >= 0.90 and spread >= 0.0 {
            pay issuer -> holder on adjusted_payment_date
                amount notional * coupon * memory
            memory = 0
        }
        if event_date < maturity and worst >= 1.0 and x >= 1.0 {
            pay issuer -> holder on adjusted_payment_date amount notional
            terminate  # forfeits unpaid memory; preserves pending payments
        }
    }

    on maturity when alive {
        let worst = min(observe(eq_eur) / s0_eur,
                        observe(eq_usd) / s0_usd)
        let principal_ratio = if knocked_in then clamp(worst, 0, 1) else 1
        pay issuer -> holder on adjusted_payment_date amount notional * principal_ratio
        terminate
    }
}
```

Calendar/convention identifiers and `adjusted_payment_date` represent explicit bound reference-data and lag rules, to be specified in the language grammar; they are illustrative shorthand above. Define whether initial observations must already be known at binding or are historical events, and ensure the first coupon is after inception. The FX observation is a condition in this example, not a currency conversion. Coupons are per scheduled period here, not annualized. Unpaid memory is forfeited at termination unless the product says otherwise. Quarterly maturity coupon and principal must be ordered to avoid duplicate redemption. Turn this into fully specified acceptance fixtures before introducing the syntax; do not accept ambiguities implicitly.

## 3A. Cross-asset target product analysis

### 3A.1 Product coverage and minimum primitives

| Family | Reference exotic | Additional contract semantics |
|---|---|---|
| Equity | Worst-of autocallable, cliquet, Asian, lookback | Basket returns, discrete monitoring, memory, running reductions |
| FX | Target redemption forward, FX accumulator, quanto barrier | Currency-tagged exchange quote, FX conversion, cap/overshoot, running targets |
| Rates | CMS spread range accrual, callable CMS note | Rate observables with tenor and index rules, accrual fraction, exercise |
| Commodity | Average-price or spread option | Commodity/contract identity, observation windows, averaging |
| Inflation | Conditional CPI-linked coupon | Index lag, reference month/vintage, interpolation rules supplied via provider |
| Credit | Credit-linked contingent note | Default is an event/status, not just a scalar price; trigger/recovery/settlement semantics |
| Hybrid | Equity–FX–rates autocallable or cross-asset target redemption | Correlated joint model, several observables/units, conditional state transitions and payments |

Implement generic building blocks, not one bespoke AST node or pricer class per product. `worst_of`, `range_accrual`, `memory` and `target` can be library abstractions lowered to bounded expressions and state transitions. Only introduce a fundamental new IR operation when semantics or performance require it.

### 3A.2 Specify a concrete hybrid acceptance product

Use the illustrative hybrid autocallable in §3.5 as the principal design benchmark. A fully bound test fixture should specify:

- EUR 1,000,000 principal, 2% coupon **per quarterly period**, five-year bounded schedule; no investment recommendation or market calibration implied.
- Two equity indices, initially normalized to 100%; EUR/USD quote explicitly defined as USD per EUR, normalized to its starting value; EUR CMS 10Y and 2Y rates expressed as decimals. Here FX is a condition only. If a separate quanto/FX cash-conversion feature is added, declare its quote direction and payment currency explicitly.
- Daily **discrete** knock-in monitoring: flag if worst equity performance is strictly below 60%; flag remains true.
- Quarterly coupon eligibility: worst equity at least 80%, FX relative performance at least 90%, CMS10Y–CMS2Y at least zero. Pay current plus accumulated missed coupons and reset the memory count.
- Early redemption before maturity: worst equity and relative FX both at least 100%. Coupon event executes first; if its condition fails, unpaid memory is forfeited at redemption. Principal payment is issued, and future decision events stop.
- On maturity: process the contractual maturity coupon first if applicable, then principal redemption once. If knocked in, pay principal times `clamp(worst, 0, 1)`; otherwise return principal. This example does not model continuous monitoring.
- Explicit bound observation calendar, date adjustment, payment lag, initial fixing source, publication times and same-day event order. Verify that every amount/decision uses only information available at that event. A delayed payment already issued before termination survives in pending obligations.

This specification is not a claim that the current parser supports the proposed syntax. Convert it into deterministic v2 fixtures with dates and independent reference code, so Codex cannot invent inconsistent payoff semantics.

### 3A.3 Hand-checkable path scenarios

Amounts below exclude other previously paid coupons and assume the described event ordering; all principals/coupons are undiscounted EUR amounts.

| Scenario | State and observations | Expected transition and cash flows |
|---|---|---|
| Normal coupon | Memory 0; worst 94%; FX 97%; +25bp spread | Coupon 20,000; memory resets to 0; continues |
| Missed coupon | Memory 1; worst 85%; FX 89%; +25bp | No coupon; memory becomes 2; continues |
| Memory recovery | Memory 2; worst 87%; FX 96%; +30bp | Coupon 60,000; memory resets to 0; continues |
| Autocall and coupon | Memory 2; worst 101%; FX 100%; +30bp | Coupon 60,000 and principal 1,000,000; no later decision observations required |
| Autocall without coupon | Memory 1; worst 100%; FX 100%; −1bp | No coupon; principal 1,000,000; unpaid memory forfeited; terminate |
| Exact lower barrier | During daily event worst = 60% | No new knock-in (strictly below barrier is required) |
| Knock-in then recovery | Earlier 59%; maturity worst 90%; assume no maturity coupon | Knocked-in state retains; principal 900,000 |
| No knock-in | No day below 60%; maturity worst 70%; assume no maturity coupon | Principal 1,000,000 |
| Knocked in and above par | Earlier 59%; maturity worst 105% | Principal capped at 1,000,000 |
| Early redemption with lag | Redeem today; payment date two business days later | Ends new decisions, but payable principal and any issued coupon remain pending until their payment date |

Include adversarial missing observations in inactive future branches, exact equality cases, alternatives reusing the original booking, and corrected market history. Also test multiple payment instructions at the same event, distinct IDs, and both legitimate zero-valued payment and absent-payment semantics.

### 3A.4 Why the joint model must remain independent

A hybrid note may depend on several correlated risk factors, possibly across currencies and stochastic volatility/interest rates. The observable vector at a date might be `(equity1, equity2, FX, CMS10Y, CMS2Y)`, but that vector is not necessarily the Markov state. For instance, model factors may include equity volatilities, domestic and foreign rate factors, curve states and additional variables required by the chosen dynamics. The model provider maps model state to the requested observable values.

Under a reporting-currency measure, the model supplies internally consistent correlated dynamics, FX quotation and foreign-asset drift/quanto treatment. A contractual conditional expression cannot determine the stochastic law, the measure, or the correct hybrid correlation. XScript must not create independent single-asset paths and treat their concatenation as a joint risk-neutral model. A user can replace the rate component with a Cheyette model or a different compatible model without editing the product definition; support is determined by the model/method capabilities, not the name alone.

## 4. Intermediate representations and execution contract

### 4.1 Keep two IR levels

1. **Contract IR (semantic):** immutable, versioned, typed and model-independent. Preserve financial dimensions, events, expressions, states, source spans, obligation IDs, observation manifest, monitoring semantics and exercise ownership. Expose read-only inspection APIs and stable serialization/dump format (not raw private C++ structs).
2. **Executable IR (numerical):** typed registers/SSA, basic blocks and conditional jumps, numeric slots for terms/observations/state, bounded event loops, emit-payment and error-status instructions. Designed for CPU/GPU backends. Lower from the Contract IR; never make the numerical IR the authoritative booking representation.

Possible conceptual types (adapt to actual naming conventions):

```cpp
struct observation_slot { /* canonical descriptor, availability, type */ };
struct state_slot       { /* type, initial value, layout */ };
struct event_descriptor { /* date, sequence, program entry, payment slots */ };
class contract_ir;      // read-only semantic representation
class executable_ir;    // validated typed instruction/control-flow representation
class execution_plan;   // method-specific analysis of a bound/residual contract
```

A validator checks type consistency, reachable blocks, state initialization, defined register use, finite event bounds, slot indices and execution-resource limits. Validate all derived IR before loading a compiled artifact.

### 4.2 Required analysis

- Static potential observation set, grouped by date and canonical identity.
- Runtime conditional observation dependencies; don't require final observations from paths that redeemed early.
- Contract state layout/liveness, continuous vs discrete state, maximum state ranges where derivable.
- Payment dates, currencies, stable IDs and output upper bound.
- Exercise opportunities and owner (holder, issuer or explicitly defined game semantics).
- Continuous versus discrete barrier monitoring.
- Recognizable payoff patterns, linear combinations and decompositions with exact preconditions.
- Model-independent capability requirements and potential residual cash-flow dependencies.

### 4.3 Execution semantics and numerical ABI

Reference evaluator executes semantic IR; optimized backends execute numerical IR and return equivalent results. Separate `advance_history()` from `evaluate_path()` and `evaluate_batch()`. Preserve v1 API wrappers.

The numerical ABI passes plain data/views: typed parameter buffers, observation values and validity masks, initial state, event index/metadata, output payment slots and per-path error status. Avoid `std::map`, `std::string`, virtual calls, owning pointers, allocation, exception unwinding and arbitrary I/O in kernels. Diagnostics map a compact status code + source node ID back to user-facing text on the host. Include payment existence flags: zero payment is not necessarily the same as absent payment.

Use a versioned backend ABI, explicit lengths, checked buffer layout and lifetime ownership. GPU storage/stream ownership should use existing infrastructure when available. Ensure thread-safe immutable compiled artifacts and independent evaluation workspaces.

## 4A. Expression templates, runtime decomposition, vectorisation and fusion

This section records the user's specific question about **C++ expression templates used in numerical vectorisation**, not merely breaking apart mathematical expressions. The correct architectural analogy has practical consequences for the XScript compiler.

### 4A.1 Distinguish six related ideas

| Concept | Meaning | XScript application |
|---|---|---|
| C++ expression templates | Compile-time types represent lazily composed numerical expressions; evaluation may be deferred until assignment/use | An optional generated C++ backend can use expression-template types/traits. |
| Runtime expression DAG | Nodes constructed from a parsed source at runtime represent dependencies; common subexpressions can be shared | Existing XScript mechanism and authoritative starting point. |
| Vectorisation | A single operation processes independent lanes (SIMD registers, GPU lanes or batched elements) | Paths, PDE grid points, quadrature samples, market scenarios or homogeneous trades. |
| Fusion | Combine numerical operations into a single loop/kernel or tile to avoid materializing intermediates | Primary payoff-codegen optimization, subject to control flow/data reuse. |
| Parallel scheduling | Execute independent tasks/blocks concurrently | CPU threads, GPU launches/blocks, portfolio dependency scheduling. |
| Financial decomposition | Recognize payoff algebra/distributions permitting a mathematically valid pricing decomposition | Analytical/semi-analytical registry; not equivalent to vectorisation or fusion. |

A runtime expression DAG is the natural analogue of the compile-time lazy expression tree found in Eigen/Blitz++-style designs. It is not literally a C++ expression-template type: a user-written `.trade` file is unknown when the XScript binary is compiled. Runtime compilation can produce a new C++ template instantiation later, or codegen can emit a fused loop directly. Template metaprogramming alone cannot instantiate an arbitrary new runtime expression without some dynamic interpretation/JIT/code-generation mechanism.

Expression templates also do not guarantee SIMD by themselves. Actual vectorisation depends on the evaluation strategy, data layout, supported operations, control flow, vector ISA/compiler flags, aliasing and numeric policies.

### 4A.2 Example: compile-time vs runtime representation

For `out = a + b * c - d`, a compile-time expression-template library might represent the expression as a nested type such as `Subtract<Add<Vector, Multiply<Vector, Vector>>, Vector>`. A lazy evaluator can combine operations in a single traversal rather than creating intermediate vectors `b*c` and `a+b*c`.

XScript receives the financial expression:

```text
let w = min(eq1 / initial1, eq2 / initial2)
let payoff = notional * max(w - strike, 0)
```

A DAG and a possible register lowering:

```text
r0 = LOAD_OBSERVATION eq1_slot
r1 = LOAD_OBSERVATION eq2_slot
r2 = LOAD_PARAMETER initial1_slot
r3 = LOAD_PARAMETER initial2_slot
r4 = DIVIDE r0, r2
r5 = DIVIDE r1, r3
r6 = MIN r4, r5
r7 = SUBTRACT r6, strike_slot
r8 = MAX r7, constant_zero
r9 = MULTIPLY r8, notional_slot
EMIT_PAYMENT slot, r9
```

The runtime nodes represent exactly the same computation as compile-time nested types. Shared `w` has one graph node and can be reused by both a coupon condition and a redemption amount. Crucially, a DAG may have multiple parents for a shared node; it is not necessarily a tree.

A direct generated CPU loop could be (simplified, assuming prevalidated finite inputs and positive denominators):

```cpp
for (std::size_t p = 0; p < paths; ++p) {
    const double r1 = eq1[p] / initial1;
    const double r2 = eq2[p] / initial2;
    const double w  = std::min(r1, r2);
    out[p] = notional * std::max(w - strike, 0.0);
}
```

Temporary values can be local registers rather than full-size arrays. Alternatively, a generated backend using an existing numerical library's expression templates can assign its lazy expression to `out`. These are alternative lowerings from the **same** validated IR; do not make a particular tensor/expression-template backend an unavoidable core dependency.

### 4A.3 Proposed value traits and execution dimensions

One practical way to share the generated numerical source is a small C++ traits abstraction; the generated code is compiled once for the target type, then invoked repeatedly with plain slot inputs. Example conceptual source (not a complete public API):

```cpp
template<class Ops>
struct payoff_operator {
    using value = typename Ops::value_type;

    XSCRIPT_HOST_DEVICE static value worst_of(
        value s1, value s2, value initial1, value initial2)
    {
        return Ops::min(Ops::div(s1, initial1),
                        Ops::div(s2, initial2));
    }

    XSCRIPT_HOST_DEVICE static value payoff(
        value s1, value s2, value initial1, value initial2,
        value strike, value notional)
    {
        return Ops::mul(notional,
            Ops::max(Ops::sub(worst_of(s1, s2, initial1, initial2),
                              strike), Ops::zero()));
    }
};
```

`Ops` is a backend implementation chosen by code generation. Its full contract must include value/mask types, finite checks, strict comparison behavior, explicit rounding where requested, active-lane error reporting and conversions. This source is schematic: do not mistake it for complete semantics or assume every target supports every operation. Use `double` and a simple scalar implementation first; optional existing SIMD packs, device scalar traits and validated AD types can follow. C++20 core should not presume a portable standard SIMD type is present in every compiler. Bind to a tested implementation or use compiler auto-vectorisation/intrinsics behind an optional backend.

| Execution target | Lane dimension | Typical generated function |
|---|---|---|
| Historical event | Single contract / event | Scalar reference evaluator, no speculative future access |
| CPU scalar | One path, trade or grid point | Fused arithmetic block |
| CPU SIMD | Several homogeneous paths or grid points | Value packs, masks, tail handling, reduction outside kernel |
| GPU CUDA/HIP | Many threads, usually one scalar path or grid point per thread | Device-inline operator inside a generated kernel with SoA data |
| Tensor backend | Batch of observables/scenarios | Fused or graph-compiled operator if backend supports the semantics |
| AAD | Scalar or pack with derivative representation | Compatible differentiable operations, method-specific risk semantics |
| Analytical matcher | Symbolic model-independent expression | Recognize eligible pattern; no numerical vector required |

A multi-dimensional model is not necessarily the vectorisation dimension. In a pathwise MC kernel the natural independent axis is path/scenario; contractual time is sequential within each stateful path. In a PDE kernel the natural independent axis is spatial grid point/regime at a fixed event time; backward time integration depends on the subsequent time level. Quadrature may batch independent integration nodes, and formulas can batch trades/strikes/maturity parameters. Do not vectorize across dependent time updates as if they were independent.

### 4A.4 SIMD masks, branch laziness and stateful contracts

For purely total arithmetic, a `select` over already-computed values may be valid. A financial conditional is stricter: an inactive branch can reference a missing future fixing or contain invalid arithmetic that must not execute. One cannot implement every `if` as an eager `select` or compute both branches and then choose a result.

A path-parallel conditional with an active mask should conceptually lower to:

```text
active = alive_lanes AND valid_input_lanes
condition = evaluate_guard_only_on(active)
then_mask = active AND condition
else_mask = active AND NOT condition
execute_then_block(then_mask)
execute_else_block(else_mask)
merge_state_only_for_written_lanes()
```

On GPU, guarded scalar control flow per path is a correct initial strategy; warp divergence affects performance. On SIMD CPU, masked operations must respect missing-data and invalid arithmetic semantics; use safely masked loads/ops, or split/compact lanes or fallback to scalar where necessary. A compiler must not hoist divisions, `log`, observation loads or payment instructions above the guard that authorizes them. Handling memory coupons or accrued state requires a per-lane state layout, deterministic event order and masked state assignment. Terminated lanes stop consuming later decision inputs, not merely output zero. Distinguish an inactive payment from a valid zero nominal amount.

### 4A.5 Fusion and the memory model

For one million paths, one materialized FP64 vector occupies 8,000,000 bytes (about 7.63 MiB). Ten intermediate vectors retained simultaneously occupy 80,000,000 bytes, before inputs/output. A fused elementwise kernel ideally writes one 8 MB output vector and keeps many intermediates in registers, excluding input vectors, state and workspace. Actual peak memory and bytes transferred depend on liveness, temporary-buffer reuse, cache behavior, kernel passes and backend. Do not quote the 80-to-8 MB illustration as a measured result or universal tenfold improvement.

Fusion is not always optimal. Repeated expensive shared subexpressions may be worth caching/materializing; a large monolithic kernel can increase register pressure, reduce GPU occupancy, cause spills and increase compilation latency. A PDE solver or reduction introduces scheduling dependencies that are not automatically fusible. Choose fusion regions based on dominance/control flow, liveness, operation cost, dependency fan-out, numeric legality and profiling. Begin with fused pointwise blocks, then add cost-model or profiling-guided decisions.

### 4A.6 Comparison with tensor computational graphs and XGraph

Runtime graph frameworks offer a similar concept: capture operations, optimize a graph and compile numerical kernels. XScript must additionally carry financial types, event/publication/payment dates, contractual state, currency, termination and exercise rights. A generic Tensor framework may serve as an execution backend but does not replace the semantic contract IR.

XGraph's role is different: portfolio-level dependencies and incremental recomputation of curve construction, model setup, pricing requests and prices. It should not be used as the per-path expression interpreter with nodes for each individual multiply at every MC path; that is compiler IR and kernel work. Integrate at coarse calculation boundaries. Similarly, use the existing LinearAlgebra abstractions where they provide valuable device buffers/tensors/SIMD operations but do not require heavyweight tensor allocation for every elementary payoff node.

### 4A.7 Financial decomposition is a different optimization pass

For a European call spread at the same maturity/payment convention, `(S-K1)^+ - (S-K2)^+` is a linear combination of terminal payoffs. Under compatible measure, settlement and model, a pricing provider may dispatch to two call prices and subtract. This is a valuation identity. In contrast, the expected `min(S1,S2)` is generally not `min(E[S1],E[S2])`; worst-of, barrier, early exercise and path-dependent structures cannot be independently priced merely because their expression nodes can be fused or evaluated separately. Recognize financial patterns after semantic checking and under actual model eligibility. Never use expression-template algebra to justify an invalid financial expectation transformation.

### 4A.8 Recommended compiler decision for Codex

- Retain the immutable runtime DAG rather than attempting to make the `.trade` grammar a compile-time C++ template DSL.
- Introduce two IR layers and typed operation/trait abstractions. Use a scalar fused generated C++ backend as the first verified implementation, then enable batches/SIMD. Allow an optional expression-template backend if it provides an observable benefit (via the existing numerical infrastructure or another library).
- Use direct CUDA/HIP kernels with shared numerical operator semantics for GPU execution; LLVM ORC is an optional later CPU backend, not a prerequisite.
- Make SIMD/fusion legality, branch laziness, status codes, precision and presence masks explicit. Keep compile/cache overhead separate from kernel benchmarks. Validate all paths against the reference interpreter before declaring optimization successful.

## 5. Pricing framework

### 5.1 Interfaces and method eligibility

Define a pricing adapter API that consumes a bound or residual Contract IR, model/market context, valuation date and method policy. Keep the core free of model implementation headers. Use optional adapters/plugins for sibling or external libraries; inspect existing APIs before introducing any interface duplication.

```cpp
enum class pricing_method {
    automatic, closed_form, semi_analytical, monte_carlo,
    quasi_monte_carlo, pde, lattice, hybrid
};
enum class compute_backend { automatic, interpreter, cpu, cuda, hip };
// Conceptual only: choose final types after examining sibling interfaces.
struct pricing_options {
    pricing_method method;
    compute_backend backend;
    // tolerance, time/step budget, sample budget, precision and fallback policy
};
```

Each provider declares support using **the actual contract, the actual model, the market, requested result/Greeks and execution capabilities**, not a generic product name alone. It returns eligibility, reasons, estimated cost/state dimension, required approximations and diagnostics. Explicit method requests fail clearly if unsupported. `automatic` may choose among eligible providers, but reports its choice and rationale. Opt-in approximations/fallbacks must be recorded in the pricing result. Registry ordering and selection are deterministic and testable.

Pricing results include PV by reporting currency (or currency-separated values), method, model ID/version, valuation and market snapshot, actual backend, relevant numerical diagnostics (standard error, convergence estimate, grid/step/sample settings), approximation flags, and risk method. Do not claim a rigorous error bound if only a heuristic convergence indicator is available.

### 5.2 Model and market separation

A model provider supplies capabilities appropriate to the method, e.g. path generation and simulated observables, conditional state-to-observable mapping, generator coefficients, discount/numeraire information, transition operators, characteristic functions or conditional expectation methods. Do not require every model to implement every capability.

All providers must enforce compatible pricing measure, numeraire, currency and correlation conventions. Historical observations, forecast/model observations, market quotes and model state are separate concepts. FX/foreign-asset drift or quanto adjustments belong to the joint model; do not simulate independent asset paths and assume that they constitute a valid hybrid pricing model. Obtain discount factors and if needed FX conversion consistently with payment currency and settlement time from the pricing provider.

### 5.3 Monte Carlo and QMC adapter

- Generate pathwise cash flows by executing the same contract over supplied simulated observations and event sequence. The model generates the paths or streams event observations; XScript does not own the SDE.
- A pricing adapter converts/discounts those cash flows under the selected model/numeraire, using settlement dates, and reduces to PV and statistical diagnostics.
- Keep an interface for precomputed paths and a streaming/fused execution path (model generation + payoff) only when data movement and performance justify it. Record numerical discretization and RNG/QMC configuration. No look-ahead: event execution may consume only the information available at that event.
- For autocallables, path termination eliminates future decision work while preserving already-issued payments. Use mask/slot output for general cash flows; a fused PV-only kernel is an optional representation preserving identical semantics.
- For discretionary exercise, use a solver-owned stopping policy. First implement a separately validated regression-based backward continuation algorithm (e.g. LSM) via an adapter. Distinguish exercise-policy training and independent valuation/testing. Never compute `max` against the realized future cash flows of the same path as an exercise decision (perfect-foresight bias). Provide explicit holder/issuer orientation.
- Continuous barriers, rare events and discontinuous Greeks require specialized model/method treatments; do not silently substitute discrete monitoring.

### 5.4 PDE and lattice adapter

XScript generates contract-specific numerical operators, not a general solver or model generator. For a Markov state `x` and contractual state `s`, between events the compatible model/measure supplies its PDE generator and discount term. At a discrete event, the contract supplies a transformation:

```text
V_before(x, s) = event_value(x, s, emitted_obligations)
                 + V_after(x', s')      # for continuing paths
```

`(x', s')` comes from the state-transition/model mapping and may require interpolation across continuous contractual state; discrete regimes can be separate grid slices. Termination has no post-termination continuation but includes the value of obligations already emitted by the event. Settlement-lagged or currency-converted payments must be valued at the event consistently, not added as if immediately paid. Continuous cash flows, boundaries and barrier conditions require specified model/solver capabilities.

Required outputs:

- Terminal payoff operator;
- observation/state-transition/coupon jump operators at each event time;
- automatic redemption or regime-transition operator;
- holder/issuer exercise operator for supported decision structures;
- contract-state descriptors, barrier surfaces/monitoring metadata and requirements for boundary treatment.

The model provides numerical state mapping, drift/diffusion/correlation coefficients and discount/numeraire treatment. The PDE/lattice provider owns domain selection, grid, boundary conditions (informed by product and model), discretization, time-stepping, interpolation, linear solvers, stability and refinement. XScript must not invent generic boundary conditions for arbitrary payoffs. Discretionary holder exercise is a max of exercise value and correctly valued continuation; issuer rights use the corresponding convention. Two-sided game rights require explicitly defined order/priority.

**Feasibility:** count continuous model factors + additional continuous path states, discrete state combinations, time/event counts and required grid/output memory. Do not assume a full tensor grid is feasible for large hybrid models. Initial PDE scope is low-dimensional European payoffs, one discrete barrier regime, basic coupon jumps and Bermudan exercise; then extend to additional regimes/continuous states only after benchmark validation. If Markovization or a supported mapping is unavailable, return a reason rather than attempt an incorrect PDE. Lattice can reuse backward event operators under its own transition model.

### 5.5 Closed form and semi-analytical methods

Implement a registry of **trusted product/model pattern matchers + existing analytical providers**, not a universal symbolic solution engine. Normalize the semantic expression while preserving numerical/contractual meaning: identify pure terminal payoffs, payoff symmetry, calls/puts/digitals, exact linear combinations and geometric baskets. Pattern eligibility also checks model assumptions, settlement/discounting, dividends, exercise style, observation measure/convention, currency conversions and state dependence.

Initial provider scope:

1. European call/put with an independently validated Black/Black-Scholes or Bachelier provider under matching assumptions;
2. digital payoff under a supported distribution and boundary convention;
3. exact linear combination of supported payoffs with consistent money, settlement and discounting;
4. semi-analytical provider examples using numerical quadrature or a transform with model-specific admissibility checks;
5. extensible plugin interface for specialized research methods (e.g. compatible Cheyette semi-analytical pricing using Matsumoto–Yor/Hartman–Watson, without implementing that model in XScript).

An approximation is not a closed form. Distinguish exact formula dispatch, semi-analytical numerical integration, approximation, and numerical pricing. Record quadrature/transform error diagnostics as appropriate; verify against independent references and numerical methods. No unsupported model should be silently mapped to a simpler one.

### 5.6 Hybrid pricing plans

A pricing plan may compose method-specific computations as a dependency graph, e.g. analytic or PDE continuation values queried by Monte Carlo, conditional Monte Carlo, analytic control variates, quadrature combined with low-dimensional PDE, or an external native valuation observable at exercise. Enable decomposition only if a provider establishes its mathematical validity (linearity, conditioning, filtration, numeraire and compatible state variables). Nonlinear combinations generally cannot be independently priced and summed. Error/approximation provenance must propagate through the plan. Integrate with XGraph optionally rather than inventing a second portfolio dependency graph.

## 5A. Worked multi-method pricing design

### 5A.1 One European contract, three pricing methods

Use a common EUR-settled European payoff `P(S_T) = max(S_T-K, 0)` with no settlement lag in the first reference test. Bind the same product once and choose the model/method independently. Under a Black–Scholes model with constant risk-free rate `r`, continuous dividend yield `q`, volatility `sigma` and maturity `T`, the reference price is:

$$
C = S_0 e^{-qT}\Phi(d_1)-K e^{-rT}\Phi(d_2),\quad
 d_1 = \frac{\log(S_0/K)+(r-q+\sigma^2/2)T}{\sigma\sqrt T},\quad
 d_2=d_1-\sigma\sqrt T.
$$

Closed-form adapter: recognize the call's normalized terminal expression, validate the actual model, date and settlement/currency assumptions, and invoke a trusted numerical implementation of the formula. Cover degenerate maturity/volatility/boundary cases explicitly in the formula provider rather than dividing by zero.

MC adapter: supply `S_T` paths from the same model and evaluate the same compiled operator, then discount and reduce:

$$
\widehat V_0=\frac{1}{N}\sum_{p=1}^{N}e^{-rT}\max(S_T^{(p)}-K,0).
$$

For an independent sample, report standard error from the discounted path estimates. For QMC, use appropriate randomized/scrambled replicate-based error diagnostics if uncertainty is reported; do not apply the IID standard-error formula blindly.

PDE adapter: generate `terminal(x)=max(S(x)-K, 0)`. The model provides the generator and discount term. In spot coordinates under these assumptions,

$$
V_t+\tfrac12\sigma^2S^2V_{SS}+(r-q)SV_S-rV=0,
\qquad V(T,S)=\max(S-K,0).
$$

The PDE provider derives an appropriate truncated domain and boundary treatment, grid/time-step scheme, interpolation and convergence report. XScript supplies terminal and contractual event operators only. A correctly matched model, payoff, date conventions and currency are prerequisites for cross-method equality. For constant-rate example, a convenient test is `S0=100, K=100, r=0.02, q=0.01, sigma=0.20, T=1`; the independently calculated Black–Scholes reference is approximately **8.34940577 EUR** per unit (for this no-lag fixture). Use the independent formula as the reference and justify MC/PDE tolerance using the sampling and grid errors (do not hardcode a broad tolerance just to pass).

### 5A.2 PDE event lowering for a memory autocallable

Suppose a contract has Markov model state `x` and discrete contractual state `s=(memory, knocked_in, alive)`. For a supported low-dimensional case, store value grids per discrete regime. At a coupon/autocall event:

```text
if call_guard(x, s):
    emit coupon if eligible, then principal
    target = terminated
    V_before(x, s) = event_value_of_emitted_obligations(x, s)
else:
    emit coupon if eligible; update memory / barrier state
    target = transitioned_state(x, s)
    V_before(x, s) = event_value_of_emitted_obligations(x, s)
                    + V_after(x', target)
```

An event-value function is not necessarily the nominal cash flow. A payment lag or currency conversion requires the provider's conditional value of that future obligation, consistent with model and numeraire; it must not use a realized future simulation value during a backward node operation. If emitted payments themselves depend on future contingencies, they belong in continuation state or another provider-supported valuation, not a known one-time payment. An already-issued deterministic contractual obligation may be discounted by the appropriate conditional curve/numeraire mapping. At termination, no optional future contract decisions survive, but emitted obligations still require valuation.

The operator is pointwise over model grid coordinates and relevant discrete state slices; the model-dependent PDE solve occurs between event dates. Memory states can be bounded by remaining schedule length. A knock-in barrier introduces a state regime; continuous first-passage treatment is a separate capability, while daily discrete monitoring can use dated event transitions. Additional running averages/targets may introduce continuous contract coordinates.

Illustrative dimensionality: a single-equity Black-style model may require one continuous model coordinate; a memory regime may multiply the number of grid slices. A joint equity–FX–stochastic EUR and USD rates/volatilities model may require many continuous coordinates before adding the contractual state. On a regular grid with `m_i` nodes in dimension `i` and `R` discrete regimes, the count is `R * product(m_i)`. Four factors with 80 nodes each and 10 regimes already imply 409.6 million grid values (about 3.28 GB for one FP64 field, excluding solver workspaces). This is an illustration, not a recommended discretisation. Never route arbitrarily high-dimensional products to a dense PDE just because an event operator exists; query the solver's actual capabilities and estimate resource use.

### 5A.3 Discretionary exercise is a pricing operator, not an ordinary `if`

Automatic autocall conditions are contractual functions of observable state; no discretionary decision algorithm is needed. A holder's Bermudan right requires comparison against continuation value conditioned on information available on the exercise date. For compatible single-sided rights under a common value convention, a backward exercise operator may use `max(exercise_value, continuation_value)` for holder exercise, or the appropriate minimization for an issuer's cancellation right. The actual contract contains the right, ownership, dates, notice and settlement conditions; the method provider supplies the continuation estimate.

- PDE/tree: backward solve at exercise dates and apply the event operator.
- MC: train/estimate a stopping policy from state and continuation regressions or another validated algorithm. Value using an independently evaluated policy where appropriate. Do not choose the higher of exercise and realized future payments on the same simulated path (anticipative perfect-foresight error).
- Analytical/semi-analytical: permitted only where an existing method supports the exercise structure and actual model, not simply because the terminal payoff looks analytical.

### 5A.4 Closed forms, semi-analytical methods and specialized research providers

Registry matchers should operate on normalized semantic structures with explicit guarantees. `max(S-K,0)` identifies a candidate call; it does not prove a Black–Scholes model, deterministic settlement, European exercise, or specific discounting. Predicate matching must validate every material precondition before accepting a provider. Candidate patterns include calls/puts, digitals, exchange options, geometric baskets under compatible lognormal assumptions and eligible linear combinations. Heston transform pricing and quadrature-integrated expectations are semi-analytical/numerical transform routes, not necessarily closed form. Distinguish exact formulas, numerical integration and approximations in the result.

For the user's Cheyette research, an optional provider can advertise a specialized semi-analytical route for the exact eligible contract/model/calibration assumptions, including admissibility checks and numerical Hartman–Watson/Matsumoto–Yor integration controls. XScript does not rederive the model or hardcode its formulas. A compatible PDE operator or Monte Carlo reference uses the same contract with its own solver configuration, creating a useful cross-method research benchmark. The research implementation and any validity restrictions are owned by the model/pricing provider.

### 5A.5 Pricing planner example

A conceptual dry-run interface returns reasons and allows the user to request a specific method:

```cpp
// Illustrative interface, not present in the reviewed repository.
auto bound = bind(script, terms, reference_data);
auto residual = advance_history(bound, asof, fixing_provider);

pricing_context ctx{
    .market = market_snapshot,
    .model = joint_equity_fx_rates_model,
    .valuation_date = asof,
    .reporting_currency = "EUR"
};

auto candidates = planner.inspect(residual, ctx, request);
// Example: closed_form -> unsupported (nonlinear path dependence)
//          pde -> unsupported (model/state dimensions or solver capabilities)
//          monte_carlo/cpu -> eligible
//          monte_carlo/cuda -> eligible if supported GPU backend

auto plan = planner.make_plan(residual, ctx, {
    .method = pricing_method::monte_carlo,
    .backend = compute_backend::cuda
});
auto result = executor.execute(plan, ctx);
```

This is not a request for XScript to own a cross-asset model implementation. The provider handles dynamics, model state and observable mapping. Plan capability checks must include actual requested result (PV/risk/exposure), contract, model, method, hardware, precision, approximation/resource constraints and settlement/measure assumptions. If CUDA is explicitly requested and unavailable, return a precise diagnostic unless the user enabled a fallback. Automatic method choice should be deterministic and explain why it selected a particular candidate.

### 5A.6 What different method-specific operators look like

| Product feature | MC forward execution | PDE/lattice backward execution | Formula/semi-analytical |
|---|---|---|---|
| Pure terminal payoff | Evaluate at simulated terminal state | Terminal surface | Eligible pattern + distribution |
| Known scheduled coupon | Emit discounted path cash flow | Add conditional event value | Direct value when supported |
| Memory / target | Update per-path state | Map between state slices / interpolate | Only if reducible under compatible assumptions |
| Autocall | Terminate decision path, retain obligations | Replace continuation in call region | Specialized provider if available |
| Discrete barrier | Update Boolean regime at dates | Regime transition at event | Specialized eligible formula if any |
| Continuous barrier | Specialized simulation or estimator | Boundary/first-passage conditions | Specialized method where valid |
| Bermudan exercise | Solver-owned stopping policy | Backward max/min with continuation | Specialized provider only |

A mathematical payoff decomposition can enable conditional MC, analytical control variates or PDE/MC hybrids, but only with explicit validity conditions. Keep the pricing plan inspectable, with all component model/measure mappings, approximations and numerical diagnostics. A generic compiler pass must not conflate executable decomposition with a valid expectation identity.

## 6. CPU/GPU compiler design

### 6.1 Backend progression

1. Trusted semantic interpreter (reference).
2. Compact executable IR interpreter (optional bridge for verification).
3. Portable generated C++ payoff/event operators, built ahead-of-time or by an explicit controlled compilation service, with a stable host ABI; scalar and batched CPU execution.
4. CPU parallel/SIMD execution using existing execution infrastructure; shared workspaces and numerical slots.
5. Generated CUDA kernel, initially using the same typed numerical IR emitter; precompiled or runtime compilation with NVRTC, with driver/module lifetime managed by an optional backend.
6. Optional HIP backend, after CUDA parity and benchmark evidence. Consider LLVM ORC JIT for CPU or another portable compiler only once profiling and deployment requirements justify the dependency. Do not implement assembly/PTX by hand initially.

CPU and GPU categorical/financial semantics must agree. Keep the v1 standard-library-only core build; optional CMake and Bazel targets must not force CUDA/LLVM/HIP availability in core CI. Do not claim a backend exists until it compiles and executes on actual hardware (a skipped GPU test is not a GPU pass).

### 6.2 Lowering and optimization rules

Implement only demonstrably safe transformations, with tests for control flow and floating-point edge cases:

- Parameter/constant folding when safe under the specified numeric rules.
- Common subexpression elimination with dependency and control-flow dominance; never hoist an observation or unsafe arithmetic into an inactive branch.
- Remove statically impossible branches and unreachable payment operators.
- Dense observation slots, state slots and register allocation/liveness analysis.
- Bounded event loops and reusable schedules; prefer loops to huge unrolled kernels unless benchmark justified.
- Separate immutable template data from dynamic trade parameters and market observations; avoid recompiling on quote bumps or parameter changes unless deliberately specialized.
- Predicate/compact paths or group homogeneous contracts only when beneficial; preserve missing-data and event-error semantics. Do not speculate invalid arithmetic across branches.
- Strict floating-point mode by default (no implicit `fast-math`, reassociation, or unsafe FMA contraction). Specify a reproducibility policy across target compilers; test just-above/below barrier values, exact comparisons, signed zero, finite extremes and explicit rounding. Allow approximate numeric mode only by opt-in with validation and reporting.

Generated code comes exclusively from validated IR and fixed templates; never interpolate unvalidated user text into source identifiers, includes, compiler flags, command lines or linker paths. Isolate/resource-limit compilation and artifact loading where appropriate. Cache artifacts by canonical IR hash, language/ABI versions, codegen/compiler version, target architecture, precision, relevant options and explicitly specialized parameters. Use atomic cache writes and deterministic invalidation. Do not put mutable market quotes in the cache key by default. Cache ownership belongs to XScript runtime; XGraph can reuse its handles and control invalidation of dependent pricing work.

### 6.3 Memory and execution

- Use Structure of Arrays observation layout across paths, contiguous views and integer slots. Preallocate output payment capacity from static analysis, with masks and compact error buffers. Separate state from input data.
- For a path-parallel GPU kernel, start with one thread per path, keep small states in registers where possible, and benchmark occupancy and branch divergence. Batch homogeneous templates. A model-streaming/fused kernel can later reduce storage/transfer pressure.
- PDE generates terminal/event operators for grid nodes (parallel grid points), not the MC path loop. Numerical backend owns the PDE solver and its GPU memory/linear algebra.
- Keep CPU/GPU precision policies explicit. Many GPUs have different FP64 throughput; choose GPU only with measured benefit including compilation, data transfer, model generation and reduction, not kernel time alone.
- Reuse compiled code and workspaces; allow concurrent evaluations with separate state. Provide a host-friendly status/diagnostic adapter and an explicit device-buffer API.

### 6.4 Greeks/AAD (later)

Separate differentiation of smooth numerical expressions from the estimator/adjoint of an entire pricing method, model and market calibration. Support pathwise derivatives only where valid. Discontinuous barriers, digitals, exercise boundaries and state transitions need method-specific treatment (smoothing, likelihood-ratio, conditional estimators or checked bump-and-revalue, as appropriate). Report method and approximation. Validate against analytic Greeks or convergence-controlled finite differences before claiming AAD support.

## 6A. Concrete code-generation approach and backend examples

### 6A.1 End-to-end compiler pipeline

```text
parse → semantic validation → bind parameters/reference data
      → normalize typed contract DAG and events
      → analyse dependencies/state/payment capacities/method eligibility
      → lower selected numerical operator into executable IR + control flow
      → verify IR → safe optimization/fusion → backend source/IR emitter
      → compile/load/cache → execute with indexed buffers → map diagnostics
```

A pricing method decides **which** operator to compile: an MC path operator, a PDE terminal or dated jump operator, a lattice state operator, or a numerical quadrature integrand. A hardware backend decides **how** to compile and execute it. A closed-form matcher may bypass numerical codegen entirely or compile a batch evaluator around a trusted formula. Preserve both the source location and semantic node identity through every lowering stage for test diagnostics.

### 6A.2 CPU implementation strategy

| Backend mechanism | Advantages | Costs/constraints | Recommendation |
|---|---|---|---|
| Reference semantic interpreter | Easiest to inspect/validate; no external dependency | Recursive graph overhead; map/string lookups if not lowered | Maintain as correctness oracle |
| Dense executable-IR interpreter | Low startup, indexed slots, portable; useful fallback | Dispatch overhead per operation, limited fusion unless optimized | Optional verification/bridge |
| C++ code emission + ahead-of-time build | Readable generated artifacts, standard compiler optimizations, simple reference tests | Compilation/deployment management; platform ABI differences | First compiled backend |
| C++ expression-template emission | Reuses existing vector/expression infrastructure and fusion | Backend-dependent correctness/aliasing/SIMD capabilities; potential template compile-time cost | Optional, benchmark against direct emission |
| LLVM ORC JIT | In-process native code generation and optimization | Large optional compiler dependency; target/ABI/runtime complexity | Later, when evidence supports it |

For C++ AOT, generate a pure numerical operator and an ABI wrapper (e.g. C linkage entry point receiving validated buffer views) rather than exporting arbitrary template instantiations across shared-library boundaries. Provide documented artifact compile/load instructions for trusted toolchains on supported platforms, do not shell-interpolate input scripts. Host code handles exceptions, memory lifetime and detailed diagnostics; generated kernels return bounded statuses.

For CPU optimization, evaluate independent path batches using a loop that the compiler can auto-vectorize or an optional SIMD-pack implementation. Use aligned/contiguous layout where supported, safe aliasing contracts, tail masks, multi-threaded outer batching, reusable workspaces. Avoid implying `-march=native` is portable to every runtime host. Cache by target ISA/ABI and feature set and choose supported artifacts; preserve strict numeric semantics. Do not promise SIMD speedup on branch-heavy paths without profiling.

### 6A.3 GPU implementation strategy

CUDA can compile generated source ahead-of-time with NVCC or at runtime with NVRTC, then use an optional CUDA driver/runtime adapter to manage modules, device buffers and kernel launches. HIP/HIPRTC are an optional AMD-target route when an actual deployment and validation environment justify it. These mechanisms should be optional dependencies, not replacements for the C++ core. Do not emit machine assembly or PTX manually in the first version. Keep platform/compiler options and supported operations explicit; not every host/device C++ feature is portable.

For a simple path kernel, one GPU thread evaluates one path. For a PDE terminal/event kernel, one thread evaluates one grid node/regime. The payoff code should be generated from the same pure numeric expressions/typed state semantics. Thread-block assignment, memory transfers, stream ordering and runtime module cache belong to the backend. Model path generation and full PDE time-stepping remain provider responsibilities; a fused model/payoff GPU kernel is a later opt-in optimisation which requires model-generated device code and proof of equivalent results.

### 6A.4 Concrete strict-lazy autocall kernel pattern

The existing two-date note already provides a small correctness fixture. The generator should produce a shape similar to the following (schematic C++/CUDA shared core; platform macros and finite-check traits are supplied by the backend):

```cpp
struct payment_result {
    unsigned payment_id;   // 0 signifies absent
    double amount;
    unsigned status;       // 0 success, other values identify error
};

// Observation values/validity is p-contiguous per observation slot.
struct observation_view {
    const double* values;
    const unsigned char* valid;
    std::size_t n_paths;

    XSCRIPT_HD bool read(unsigned slot, std::size_t p, double& out) const {
        const auto i = std::size_t(slot) * n_paths + p;
        if (!valid[i]) return false;
        out = values[i];
        return true;
    }
};

XSCRIPT_HD payment_result evaluate_note(
    observation_view v, std::size_t p, double initial)
{
    // Host validates initial > 0, finite, and the slot/buffer extents.
    double first;
    if (!v.read(0, p, first)) return {0, 0, missing_first};
    if (!finite(first)) return {0, 0, invalid_first};
    double ratio = first / initial;
    if (!finite(ratio)) return {0, 0, arithmetic_error};
    if (ratio >= 1.0) return {1, 1000.0 * 1.08, ok};

    // Critical: final is not accessed on an early-redeemed path.
    double final;
    if (!v.read(1, p, final)) return {0, 0, missing_final};
    if (!finite(final)) return {0, 0, invalid_final};
    ratio = final / initial;
    if (!finite(ratio)) return {0, 0, arithmetic_error};
    if (ratio >= 1.0) return {2, 1000.0 * 1.16, ok};
    if (ratio < 0.60) {
        double amount = 1000.0 * ratio;
        if (!finite(amount)) return {0, 0, arithmetic_error};
        return {3, amount, ok};
    }
    return {4, 1000.0, ok};
}
```

Identifiers `XSCRIPT_HD`, `finite` and status constants are placeholders for the validated backend ABI. Observation slot 0/1 and payment IDs correspond to the bound manifest. Host metadata restores dates, currencies and parties. The generated general IR must also preserve distinction between no payment and zero payment, multiple payments, exact event ordering, validity masks, and source-mapped error codes; the one-result structure is specific to this simple one-redemption example. Historical lifecycle checks publication/cutoff and stores pending obligations; complete-path execution receives eligible model observations or validity masks. The reference v1 calculation and multiplication order are preserved rather than algebraically changing the normalized barrier comparison.

A generated CPU wrapper loops over paths, with optional parallel/SIMD lowering; a GPU wrapper might be:

```cpp
extern "C" __global__ void evaluate_batch(
    observation_view input, double initial,
    payment_result* out, std::size_t n)
{
    const std::size_t p = std::size_t(blockIdx.x) * blockDim.x + threadIdx.x;
    if (p < n) out[p] = evaluate_note(input, p, initial);
}
```

The full contract's expiry/termination, currency, dates and errors must remain recoverable. Compare reference, scalar, CPU batch and GPU results for every paid/absent branch and missing active observation. For strict FP semantics, also test inputs immediately adjacent to barriers and exceptional finite extremes; compare branch IDs exactly. Compiler FP flags and FMA policy matter. A reduction/fused pricing kernel may accumulate PV directly if it preserves cash-flow semantics and records the measure/discount provider and numerical error behavior.

### 6A.5 Stateful cross-asset generated operators

Unlike the simple note, a full hybrid requires several payment slots and state updates. Lower the event agenda into a structured operator rather than materializing an expression vector for each node/event:

```text
state = initialize(bound_terms, initial_observations)
for event in bound_event_agenda:                 # ordered, bounded
    if state.terminated: skip decision events
    if event.type == DailyMonitor:
        read active required equity observations
        update knocked_in
    if event.type == QuarterlyCoupon:
        read active required equity/FX/CMS observations
        update memory and emit coupon when eligible
    if event.type == EarlyRedemption:
        evaluate call guard; emit principal and set terminated if true
    if event.type == Maturity:
        compute final principal under state and payoff conditions
        emit principal; terminate
    # pending cash flows are retained outside decision state
```

The reference evaluator executes this contract with historical or supplied complete observations. CPU/GPU kernels initialize one workspace per path and execute the same bound agenda. A path-specific early termination can skip future market requests if the provider supports streaming/lazy access; if full paths were already precomputed, it still prevents semantic use of inactive observations and saves some payoff work. Do not claim early redemption necessarily eliminates upstream simulation work.

### 6A.6 Artifact API and optional packaging

Proposed public surface (adapt to actual repository conventions; illustrative):

```cpp
enum class code_backend { interpreter, cpp, llvm, cuda, hip };
struct compile_options {
    code_backend target;
    bool strict_fp = true;
    // ABI version, target arch, debug/optimization policy
};

auto prepared = prepare_executable(bound_or_residual_ir, operator_kind);
auto compiled = compiler.compile(prepared, compile_options{code_backend::cuda});
compiled.evaluate_batch(input_views, output_views, evaluation_workspace);
```

`prepare_executable` lays out term/observation/state slots and generated operator kind. Numerical values of ordinary dynamic parameters and market quotes remain runtime inputs; cache by canonical IR/schedule shape and truly specialized values, not every booking's full term set. If binding or event expansion affects code shape, include that specialization in the cache key. Expose read-only metadata and a diagnostic mapping. Separate compiler service, artifact/cache lifecycle and execution runtime; the compiled handle is immutable and safe to share with independent workspaces. Explicit options for core-only build, optional CPU compilation, optional CUDA, optional HIP/LLVM, optional parallel adapters. Validate installed consumers and dependency versions in both CMake and Bazel as applicable.

### 6A.7 Performance metrics, not invented speedups

The benchmark must distinguish parsing/binding, analysis/lowering, compilation/cache lookup, first invocation, warmed invocation, data transfer, model path generation, pricing aggregation and full scenario/portfolio time. Report CPU ISA/thread count and GPU device/driver/compiler/FP64 capability, batch size, product/event count, branch-divergence profile, precision mode, random seed/model and achieved numerical accuracy. Include a cold-start and warm-cache break-even analysis. A GPU is not automatically faster for a single booking or branch-heavy heterogeneous portfolio; choose a measured backend. No performance number in these illustrative memory calculations should be reported as a measured XScript speedup until the benchmark has actually been run.

## 7. Repository integration and ownership

| Component | Owner / integration rule |
|---|---|
| DSL, contract IR, state/lifecycle, compiler, adapter contracts | XScript core |
| Calendar/schedule/day-count/reference data | Optional DateTime adapter; preserve generic core resolver interface |
| Market keys, fixing series, curves, observable providers | Optional Market adapter; no Market dependency in core |
| Native valuation observables if required | Optional Instruments (or external pricer) adapter, not new swap DSL focus |
| Model dynamics, calibration, measure, joint simulation | Model provider / external pricing library |
| PDE discretisation, matrix/linear algebra, solvers, RNG | Existing numerical/model/solver infrastructure through adapters |
| Portfolio dependency propagation and incremental recalculation | XGraph adapter; graph owns cache invalidation for market objects and prices, not contract semantics |
| Serialization | Canonical XScript schema; optional Serialization adapter |
| Binding | XBind after C++ interfaces stabilize |
| Reference fixtures, cross-language/backend validation and performance | XBench integration |

Demonstrate an external dummy provider using only public XScript headers. A third party (including a QuantLib-based integration) should be able to implement an adapter without adopting the entire KhwarizmiAnalytix stack. Do not force any sibling repo to depend on XScript or introduce circular dependencies. Dependency discovery and static vs dynamic build consistency are part of each adapter PR.

## 7A. Integration patterns and incremental repricing

### 7A.1 Separation of dependency graphs

| Graph | Granularity | Lifetime | Responsibility |
|---|---|---|---|
| XScript contract DAG/event IR | Expression, control flow, state, observation, payment | Per versioned template/bound specialization | Economic semantics and dependency analysis |
| XScript executable IR / fused kernel | Numerical registers/blocks, path or grid operator | Per compiled artifact/target | Efficient numerical execution |
| XGraph application dependency DAG | Market quotes, curves, model calibration, compiled handle, pricing plan/result, aggregation | Portfolio/application | Incremental invalidation and scheduling, not individual payoff instructions |

Use stable adapters to let XGraph reference compiled handles and required market keys. The contract compiler owns artifact caching. Market and model providers own calibrated objects and observation mappings. XGraph orchestrates dependencies, not raw GPU loops.

Example of a cross-asset portfolio:

```mermaid
flowchart TD
  QE[EUR quotes] --> CE[EUR curve / rates calibration]
  QU[USD quotes] --> CU[USD curve / rates calibration]
  QF[FX quotes and vol] --> FX[FX / hybrid model inputs]
  EQ[Equity quotes and vol] --> E[Equity model inputs]
  CE --> H[Joint EUR–USD–FX–equity model]
  CU --> H
  FX --> H
  E --> H
  T[Canonical hybrid template] --> K[Compiled payoff kernel]
  H --> O[Model path / observable provider]
  O --> P[Hybrid pricing request]
  K --> P
  CU --> U[Unrelated USD-only pricing request]
```

If a EUR-only quote changes, recalibrate the dependent EUR curve/model and reprice the hybrid because it depends on EUR risk. An independent USD curve and pure USD-only calculation should not be invalidated if their dependency graph truly excludes that quote. The compiled hybrid payoff artifact should be reusable; only market/model numerical inputs change, except where explicitly specialized on a changing value. Cross-currency curve dependencies must reflect the actual market setup; do not assume all USD objects are independent of EUR in every configuration.

### 7A.2 Market data and history

A historical fixing adapter resolves an exact canonical observation identity, publication/vintage and cutoff policy. A model observation adapter maps an event date to a simulated path or PDE state and returns unit-tagged values. A market quote used to calibrate a model is not a contractual observation by default. Curve discounting and conversion at a cash-flow settlement time belong to the pricing provider. The contract declares potential/conditional dependencies through the manifest; provider capability checks confirm how they can be supplied. Avoid exposing a map of string IDs in hot loops.

### 7A.3 External libraries and extensibility

XScript should be consumable by external pricing libraries, including an independently implemented QuantLib adapter, without adopting Market/Instruments/XGraph. A provider reads the public versioned contract IR and manifest, declares which models/methods/observables/state transitions it supports, then invokes its own numerical pricing components. For compatible external analytic engines, dispatch via registered pattern matchers; for external MC/PDE engines, consume the generated path/terminal/event operators. A simple third-party sample with no KhwarizmiAnalytix dependencies beyond XScript should demonstrate this. Do not promise that QuantLib automatically supports every exotic payoff or model; adapter support is explicit and validated case by case.

Use DateTime for calendar/schedule resolution through an adapter, LinearAlgebra and existing numerical libraries for appropriate numerical runtime/storage/solver tasks, XBind for stable public API exposure, XBench for independent reference comparisons and measured throughput. Do not require all siblings in core. Optional Instruments support is for an external/native valuation that a hybrid payoff genuinely needs, not a reason to create a DSL version of every native instrument.

## 8. Reference products and required test matrix

Keep fixtures small, deterministic, auditable and parameterized. For each, include the `.trade` source, model assumptions if priced, reference implementation independent of compiler, hand-checkable path cases, expected cash flows/state/diagnostics and expected market requirements. Do not use the generated implementation itself to create its golden output. Benchmark performance only after correctness.

| ID | Product | Essential semantics | Required method comparison where supported |
|---|---|---|---|
| R0 | Existing fixed payment, note, European call | v1 compatibility | Exact path cash flows |
| R1 | European call/put & digital | Terminal payoff, currency, settlement | Closed form vs PDE vs MC with sampling/discretization error |
| R2 | Two-equity worst-of note | Basket, memory coupon, autocall, pending payment | Interpreter vs generated CPU vs CUDA; MC reference |
| R3 | FX TARF | Running target, FX direction, bounded schedule, final coupon cap/overshoot convention | Interpreter vs independent CPU reference vs GPU |
| R4 | CMS spread range accrual | Rate units, daily accrual, schedule and observation lags | Independent cash-flow reference; MC where compatible |
| R5 | Equity-FX quanto/barrier option | Domestic measure, FX semantics, discrete/continuous monitoring distinction | Analytical/semi-analytical if eligible; low-dimensional PDE vs MC where compatible |
| R6 | Equity–FX–rates hybrid autocallable | Multi-asset correlations, knock-in, memory, early redemption, settlement | MC reference/CPU/GPU; PDE explicitly unsupported if too high-dimensional |
| R7 | Bermudan-style exotic | Holder/issuer exercise and continuation, settlement | PDE/lattice vs validated regression MC under a common tractable model |
| R8 | Semi-analytical provider fixture | Stable integration and admissibility checks | Quadrature convergence and independent reference |

### Mandatory test categories

- Parser/type/IR negative tests, bounded schedule and state checks, fuzzing, diagnostics/source spans.
- Legacy tests unchanged. Explicit barrier boundaries, contract rounding, exact zero versus no payment, same-day ordering, future data not visible, invalid arithmetic in inactive branches, late/missing observations, duplicate/conflicting history, multi-currency conversion orientation and stable IDs.
- **Metamorphic lifecycle tests:** advancing in steps vs one-shot given consistent complete history; repeated advance cannot duplicate paid obligations; original booking replay with corrected history; alternative immutable snapshots; early termination preserves future settlement of already-issued obligations.
- **Differential tests:** semantic interpreter vs numerical IR vs generated C++ vs CUDA/HIP (where enabled) on identical inputs, including status codes, required-observation masks, IDs, dates, currency and amounts. Use numeric tolerances only where justified; branch/payment IDs must agree under strict semantics.
- **Pricing tests:** analytical vs PDE grid refinement, MC statistical confidence/convergence with fixed seeds, discrete barrier/settlement checks, exercise valuation without perfect foresight, cross-asset measure/currency checks, unsupported method diagnostics. Compare PV within a tolerance justified by independent numerical and statistical error; do not require exact MC/PDE equality.
- CPU/GPU performance: report parse, bind, lower, compile, first execution, steady-state throughput, memory, GPU transfer, and full pricing time separately. Measure small/medium/large homogeneous and branch-divergent batches, with/without specialized kernels. No fabricated speedup target; establish a reproducible baseline and use a measured break-even policy.
- CI: core static/shared CMake on Linux/macOS, Windows when available, Bazel parity, installed consumers, sanitizer and parser fuzz smoke tests. Optional backend jobs use real supported dependencies/hardware; clearly mark skipped jobs. Keep compiler/action versions verified and pinned.

## 8A. Additional acceptance tests for the expression-template philosophy

These tests convert architecture discussion into observable acceptance criteria. Add them to the M1–M6 gates, not as optional performance polish.

| Test | Acceptance criterion |
|---|---|
| Shared-expression graph | A shared `let` contributes one semantic node; lowering preserves safe reuse. Duplicated expensive pure work is identified; no incorrect reuse across state writes/event boundaries. |
| Fused pointwise kernel | Representative arithmetic chain emits one loop/kernel region with no materialized full-length temporary for each operation, except an explicitly justified optimization. Confirm source/IR or profiling evidence. |
| Scalar versus batch | Identical contract/source and paths produce identical payment IDs, presence and error status, with amounts compared under documented strict precision policy. Test batch lengths below/above SIMD width and odd tails. |
| Lazy branch | Supply no final observation for a redeemed path and an invalid `log`/division in an inactive branch. Interpreter and CPU/GPU backends must not require or evaluate them. |
| Mixed lanes | Batch paths which redeem, continue, hit a barrier or fail active input validation. State, status and obligations remain isolated per lane; no cross-path contamination. |
| State chronology | Updates to memory, target or barrier state are sequential across time for a path, even when vectorised across paths. Same-day event ordering and pending payment preservation are tested. |
| Runtime template | A new user-defined contract is parsed/validated/compiled without recompiling the entire XScript library; compiled artifact reused across dynamic terms/scenarios with unchanged code shape. |
| Financial decomposition | A compatible call spread is priced as an eligible linear combination; worst-of minimum is not replaced by a minimum of separate prices. Reject wrong model/settlement/exercise structure. |
| Backend absence | Explicit request for missing GPU/unsupported method fails with reason; `automatic` reports actual chosen backend and method. |
| Model/method independence | Same R1 source accepts compatible MC, PDE and closed-form adapters; method change does not change contractual payoff. |
| Path/PDE distinction | The same semantic expression compiles for path inputs and grid inputs where model mapping exists. PDE backward event operator is not incorrectly executed as a forward MC simulation. |
| Benchmark memory | Record input/output/state/workspace and peak intermediate memory separately; compare materializing versus fused baseline without fabricating a reduction or acceleration. |

For each new test, record expected outputs and input cases in auditable fixtures, plus actual compiler/backend/CI evidence. When using optional expression-template or external tensor libraries, run the same differential suite and compare end-to-end cold and warm execution with direct fused C++. Keep the simpler approach unless the more complex backend provides a demonstrated capability or measurable advantage.

## 9. Ordered implementation milestones (one PR or coherent PR series each)

Milestone 0 is the first task. Each gate is mandatory: do not skip correctness work and start GPU or PDE implementation prematurely. Proposed file locations are indicative; prefer existing project conventions. Mark milestones complete only with verified test evidence.

### Milestone 0 — Baseline and contract semantics hardening

- [ ] Inspect HEAD/current changes; run existing tests. Fix actual infrastructure issues, including Bazel setup action ref if still present, without unrelated cleanup. Make lint/test failures actionable.
- [ ] Document v1 behavior, semantic invariants and explicit numeric/time rules. Define how incompatible changes will be versioned.
- [ ] Add targeted regression fixtures for conflicting history, duplicate publication assumptions, branch laziness, late fixings, exact barriers, payment IDs and pending payments. Preserve intended v1 replay behavior or introduce a versioned strict API; expose conflicts rather than silently ignoring them.
- [ ] Add test helpers and baseline benchmarking (at least parse/bind/evaluate; optional XBench adapter only if available).

**Gate:** Existing tests pass; new regression tests pass; compiler/build commands and known skipped tests are recorded. No ABI break without explicit documentation. No new required dependency.

### Milestone 1 — Typed financial expressions and observable manifest

- [ ] Extract read-only expression/type metadata from the existing DAG; introduce versioned Contract IR schema and validation.
- [ ] Add typed parameters (Money, Date, Tenor, integer, Boolean, currency/FX/rate where needed), explicit unit rules, mathematical functions and short-circuit Boolean logic.
- [ ] Add canonical observable descriptors/slot manifest, provider interface and reference-data boundary. Start with equity, FX, rates and CMS; keep extension for other assets.
- [ ] Add stable source spans/diagnostics, canonical dump/hash and tests; preserve v1 parse/bind semantics.

**Gate:** R0 + R1 path fixtures and typed negative tests pass. A standalone external provider can enumerate and supply model-independent observations; implicit FX/currency mismatches are rejected.

### Milestone 2 — Bounded schedules, event agenda and durable state

- [ ] Define v2 grammar, calendar/reference-data resolution rules and event ordering. Implement bounded loops/schedules via resolver adapter.
- [ ] Implement typed state transitions, path-dependent functions, automatic termination, pending obligations and stable occurrence-aware payment IDs. Add history snapshots/replay and explicit conflict policy.
- [ ] Add reference fixtures R2–R4 and R6 with explicit hand-verified cases. Do not implement discretionary exercise yet beyond representation/diagnosis.

**Gate:** Lifecycle stepwise/replay/idempotence tests and all reference path fixtures pass; no inactive future observation required; terminated paths preserve pending payments. No solver/model assumptions embedded in contract IR.

### Milestone 3 — Executable IR and CPU execution

- [ ] Lower pure expressions + event semantics into typed registers/blocks, state/observation/payment slots. Implement verifier and readable dump.
- [ ] Separate numerical path/batch evaluation from lifecycle snapshots. Add reference executable-IR interpreter (if useful) and generated portable C++ scalar kernel, then batched CPU execution with preallocated workspace.
- [ ] Add strict numeric mode, deterministic diagnostics/status, controlled compilation, immutable code cache and resource bounds.
- [ ] Measure baseline and optimized CPU performance using XBench-compatible fixtures; validate shared `let`, branch guards and sparse/conditional observations. Add fused-loop/source-IR inspection and strict-lazy masked execution tests from §8A.
- [ ] Define backend value/mask traits and vectorisation axes, then compare direct fused C++ with an optional expression-template/numerical-library backend only if it can meet semantic and benchmark gates.

**Gate:** Differential tests across all applicable R0–R6 paths are green, including failure statuses; compiler artifact reused after market quote changes; concurrent evaluation uses independent workspaces. Reproducible benchmark report with environment and settings.

### Milestone 4 — Pricing registry and first analytical / MC vertical slice

- [ ] Add capability descriptors, pricing planner interface, method/backend options, diagnostic reasons, pricing result/provenance and model/provider adapter API.
- [ ] Implement or integrate a small validated analytical European call/put provider and an independent external MC adapter under the same known reference model. Support explicit method and automatic selection. Use model-owned simulation and discounting; no generic model library in core.
- [ ] Add an analytical eligibility matcher with exact prerequisites; register a semi-analytical quadrature example with convergence checks if feasible in this PR series.
- [ ] Integrate ordinary pathwise pricing of R2–R6 through a dummy or real joint model only when measure/correlation/discount assumptions are explicit; begin with deterministic path fixtures if the joint model is unavailable.

**Gate:** R1 analytical vs MC agree within justified statistical/numerical tolerance; model incompatibility fails clearly; same source binds to both methods; a third-party provider can price without core changes. Record any intentionally unsupported hybrid simulation.

### Milestone 5 — PDE/lattice event-operator adapter

- [ ] Implement state-space analysis and provider-specific mapping to model states; estimate continuous dimension, discrete regimes and grid memory/resource limits.
- [ ] Lower terminal/dated-event operators, including coupon jumps, early redemption, state regime transitions, and settlement-aware obligation valuation. Coordinate with an existing PDE solver rather than creating a general solver in XScript.
- [ ] Start with R1 European terminal payoff on a low-dimensional model, then add a discrete barrier regime and one dated coupon/autocall example where feasible. Implement method feasibility and explicit unsupported reasons for high-dimensional hybrids.
- [ ] Add lattice adapter through the same backward operator contract if an appropriate external provider is available.

**Gate:** R1 analytical vs PDE vs MC validation is green; event semantics agree against independent reference; PDE grid/time-step refinement recorded; unsupported state-space cases are rejected, not silently simplified.

### Milestone 6 — GPU CUDA compilation and batched execution

- [ ] Generate CUDA kernels from validated executable IR; optional NVRTC/runtime or ahead-of-time compiler adapter; artifact/cache lifetime and device detection.
- [ ] Implement SoA inputs, validity mask, state/output buffers, stream/ownership, launch and per-path diagnostic mapping. Initially one thread per path; reuse generated expressions for grid-node operators if beneficial, without implementing a new PDE solver.
- [ ] Establish strict interpreter/CPU/CUDA differential tests and real GPU execution. Benchmark end-to-end including transfers and warm/cold compilation; record device capabilities and FP64 performance.
- [ ] Integrate backend selection with measured workload thresholds. Implement optional HIP only after CUDA passes and there is a concrete deployment target with real test hardware.

**Gate:** R0–R6 supported cases match CPU/reference on an actual GPU; no required dependency added to core; all GPU limitations reported. Reuse code across large batches and market bumps; no host-only pointers or exceptions in kernels.

### Milestone 7 — Discretionary exercise and general pricing analysis

- [ ] Define contractual exercise rights (holder/issuer, notice/settlement, decision information, priority for competing rights). Add versioned exercise descriptors.
- [ ] Integrate solver-owned backward continuation for PDE/lattice with appropriate max/min event operator; implement validated regression-MC exercise-policy adapter with independent evaluation, no perfect foresight.
- [ ] Add benchmark R7, convergence and exercise-policy tests; mark products unsupported if state/exercise semantics cannot be represented by the provider.
- [ ] Add rigorous eligibility diagnostics for model/state/pricing/Greek capabilities.

**Gate:** R7 PDE/lattice vs independent MC continuation benchmark under an explicit compatible model; regression policy diagnostics; no anticipative exercise; exercise rights and settlement remain identical across methods.

### Milestone 8 — Specialized analytical and hybrid pricing plans

- [ ] Extend trusted registry with semi-analytical, transform or quadrature method plugins, exact linear decomposition, explicit approximation policies and convergence metadata.
- [ ] Add composable pricing-plan nodes, model/measure/state compatibility checks and one mathematically justified hybrid example (e.g. conditional expectation or analytical control variate in MC). Do not implement heuristic decomposition of nonlinear payoffs.
- [ ] Add extension example for specialized research pricing (including Cheyette where the model and payoff match), without hardcoding the Cheyette model in XScript. Integrate XGraph through optional adapter to reuse market and priced intermediate computations.

**Gate:** R8 reference validation passes; hybrid example agrees with independent numerical reference and reports component methods/diagnostics; incorrect decomposition/provider assumptions are rejected.

### Milestone 9 — Integration, risk, performance and release hardening

- [ ] Add production-grade canonical persistence/serialization and replay provenance; schema-version migration and compatibility tests.
- [ ] Integrate Market and XGraph adapters for observable resolution and incremental portfolio revaluation. Prove a EUR market bump reuses compiled contract kernels and does not invalidate unrelated USD computations where graph dependencies are independent.
- [ ] Add XBind Python binding first (then Excel/other targets when stable), XBench cross-backend fixtures, installed-consumer docs, CI matrix and package versioning.
- [ ] Add AAD/Greek capabilities only for supported smooth computations/validated estimators; discontinuous/exercise cases require explicit methods. Validate against analytic/bump references.
- [ ] Use profiles to decide whether LLVM ORC JIT, vectorization, fusion, HIP, additional solver backends or advanced state compression are worthwhile. Measure improvements, do not add speculative dependencies.

**Gate:** Reproducible pricing, lifecycle and performance report; core can run standalone; optional adapters work individually on supported targets; method/backend selection and risk limitations are documented. Versioned release with migration notes and tested installation.

## 10. Decision log to resolve during implementation

- [ ] Actual public Contract IR API, versioning and stable identity format; do not expose private DAG internals as ABI by accident.
- [ ] Date-only first release or timestamp support; exact ordering/publication/payment rules and time zone conventions when needed.
- [ ] Historical fixings conflict policy for legacy and v2; snapshot/persistence protocol.
- [ ] Native standard-math and rounding policy; strict CPU/GPU numeric constraints and exceptions/status mapping.
- [ ] External provider ABI and build/package strategy; inspect current Market, DateTime, XGraph and solver interfaces before integration.
- [ ] CPU runtime compilation deployment strategy/security and cache eviction/versioning; LLVM optional, not default.
- [ ] Canonical observable identities and model-to-observable mapping (including FX quote orientation, CMS rate semantics, inflation lags and credit events).
- [ ] Which actual existing model/PDE/MC providers are available for the integration benchmarks; if not, use a clearly scoped reference provider for the validation case and keep generic interfaces.

## 11. Definition of done for the target system

- A single parameterized hybrid `.trade` template can be bound to many bookings, inspected, advanced against history, and evaluated with independent scenarios.
- Historical lifecycle and numerical payoff execution share semantic IR but have separate workspaces and no market-model dependence.
- The same European benchmark contract is priced via closed form, PDE and Monte Carlo without rewriting the payoff; disagreement is investigated with justified numeric/statistical criteria.
- The same cross-asset hybrid contract compiles to CPU and GPU and matches reference cash flows, state transitions and error behavior. A high-dimensional product requested under an infeasible PDE receives a precise diagnostic.
- Model and method eligibility, market requirements, compiler caches, numerical tolerances, approximations and pricing provenance are explicit and inspectable.
- XScript can be consumed by an external pricing library using the documented extension API. Native Instruments implementations remain outside the exotic payoff core. Optional dependencies do not compromise standalone build/test/install.
- Contract templates and state snapshots are versioned, deterministic/replayable and traceable. Compiled artifacts are reusable across quote bumps. Benchmark and release claims are supported by actual measurements and CI.

## 12. Design references (not implementation dependencies)

- Current XScript design: https://github.com/KhwarizmiAnalytix/XScript/blob/main/docs/design.md
- Current XScript language: https://github.com/KhwarizmiAnalytix/XScript/blob/main/docs/language.md
- LexiFi contract description concepts: https://www.lexifi.com/blog/structured-thoughts/contract-description-language/
- HIPERFIT contracts: https://github.com/HIPERFIT/contracts
- Open Source Risk Engine scripted trades: https://github.com/OpenSourceRisk/Engine
- LLVM ORC JIT (optional CPU backend): https://llvm.org/docs/ORCv2.html
- NVIDIA NVRTC (optional CUDA runtime compiler): https://docs.nvidia.com/cuda/nvrtc/index.html
- AMD HIP runtime compilation (optional GPU backend): https://rocm.docs.amd.com/projects/HIP/en/latest/reference/hip_runtime_api/modules/runtime_compilation.html

**Guiding principle:** one cross-asset contract definition; multiple compatible models; multiple mathematically valid pricing methods; multiple execution backends. Implement correctness and interoperability first, then optimize the highest-value workloads based on evidence.
