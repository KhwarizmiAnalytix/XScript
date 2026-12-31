# XScript repository proposal

Build `KhwarizmiAnalytix/XScript` as a sibling of `Instruments`. A user writes a
`.trade` file describing who pays whom, when, how much, and under which conditions.
The same contract should answer three questions.

1. Which observations and payment dates can matter?
2. Given the fixings available today, what is due and what remains conditional?
3. Given one complete market scenario, which cash flows occur?

The first release answers those questions without a pricing model. The first
integration with the existing stack is a standard EUR €STR swap.

## What to borrow

[LexiFi's public description](https://www.lexifi.com/blog/structured-thoughts/contract-description-language/)
is the design reference. It shows how dated observations, payments, bundles and
conditions describe a payoff. Applying known events leaves a smaller contract
that can be inspected again. The syntax below is a proposal for this project.

| Repository | What to study | Design decision |
|---|---|---|
| [HIPERFIT/contracts](https://github.com/HIPERFIT/contracts) and its [ICFP paper](https://hiperfit.dk/pdf/icfp15-contracts-final.pdf) | Symbolic contracts, time checks and reduction | Primary model for contract meaning. Reject payments determined by later observations. Test that advancing in steps agrees with advancing once. |
| [OpenSourceRisk/Engine](https://github.com/OpenSourceRisk/Engine/blob/master/Docs/ScriptedTrade/scriptedtrade.tex) | Scripted Trade separates script definitions, trade inputs, events and model configuration | Give templates typed parameters. Keep model choices outside the script. |
| [asavine/Scripting](https://github.com/asavine/Scripting) | C++ parser, node types, visitors, evaluator and compiler | Keep parsing, analysis and evaluation separate. Start with an interpreter that is easy to check. |
| [Derivatives-Algorithms-Lib](https://github.com/wegamekinglc/Derivatives-Algorithms-Lib) | Tree evaluation and compiled payoff evaluation in C++ | Require identical cash flows from both paths before enabling any future compiler. |

Use these as design references. Start a fresh implementation with the build
and test conventions of [Instruments](Instruments/README.md).

## First acceptance example

This two-observation note uses the early redemption pattern from LexiFi's
Athena example. The amounts and dates are illustrative. It covers the redemption
leg only. An initial purchase payment can be bundled separately.

```text
language 1
trade TwoDateNote(issuer: Party, holder: Party, index: Index, initial: PositiveNumber) {
    let principal = EUR 1000
    let first = observe(index, 2028-01-05) / initial
    let final = observe(index, 2029-01-05) / initial

    if first >= 1 then
        pay issuer -> holder on 2028-01-07 amount principal * 1.08
    else if final >= 1 then
        pay issuer -> holder on 2029-01-09 amount principal * 1.16
    else if final < 0.60 then
        pay issuer -> holder on 2029-01-09 amount principal * final
    else
        pay issuer -> holder on 2029-01-09 amount principal
    end
}
```

With `initial = 100`, these are the expected results. Each scenario produces
exactly one payment.

| First fixing | Final fixing | Due date | EUR | What it tests |
|---:|---:|---|---:|---|
| 100 | never requested | 2028-01-07 | 1,080 | Equality triggers early redemption |
| 95 | 100 | 2029-01-09 | 1,160 | Second redemption includes both coupons |
| 95 | 60 | 2029-01-09 | 1,000 | Equality preserves principal at the downside barrier |
| 95 | 55 | 2029-01-09 | 550 | Loss follows final performance |

The key test is the two-day gap after the first fixing. Once the value 100 is
known, the remaining contract is a single unconditional EUR 1,080 payment.
There are no outstanding observations. Advancing through January 7 emits the
payment and leaves an empty contract. A repeat advance emits nothing. If the
first fixing is 95, only the final observation is still needed.

## Language and runtime

- **Trade data** includes trade ID, parties, template version and bound inputs.
  Store these with the source and the versions of any conventions used.
  Identical economics may belong to different bookings.
- **Expressions** include immutable names, dates, numbers, booleans, money,
  observations, arithmetic and comparisons. Money carries its currency.
  Reject implicit FX conversion, invalid dates, undefined names and invalid
  arithmetic. An observation includes its fixing date and availability date.
- **Contracts** have four core forms in v1. An empty contract has no obligations.
  A payment has two parties, a date and a money expression. A bundle combines
  obligations and preserves duplicates. A conditional selects one contract.
  Consecutive payments form a bundle. No mutable state, arbitrary I/O or recursion.
- **Checking** validates both branches and tracks availability through expressions
  and enclosing conditions. A fixing published after a dependent payment is an
  error even when it only selects the branch. Use date-level cutoffs in v1,
  with same-day publication before payment. Reject terms needing intraday ordering.
  Include file, line, column and the offending dates in diagnostics.
- **Evaluation** requests observations lazily. A static list of possible inputs
  can include both branches. An inactive branch can never cause a missing-fixing
  error. A required published fixing that is absent blocks the affected payment.
  Future observations remain symbolic until supplied in a separate scenario.

| Proposed operation | Result |
|---|---|
| `parse(source)` | Syntax tree with source locations or diagnostics |
| `bind(tree, terms, reference_data)` | Immutable, type-checked contract with explicit dates and bound identifiers |
| `requirements(contract)` | Possible observations with dates and branch conditions, plus payment dates and currencies |
| `advance(contract, through, history)` | Newly due flows through the inclusive cutoff, remaining contract and any missing inputs |
| `evaluate(contract, scenario)` | Undiscounted flows on one supplied path, or a diagnostic if a required input is missing |

Advancing works on the previous result. Preserve stable payment identities for
replay. A payment being due says nothing about whether it settled. Keep the
original booking so corrected histories can be replayed.

## Fit with the existing libraries

Use C++20 with CMake and Bazel. Keep a single public core target,
`XScript::XScript`, and an optional `XScript::Instruments` adapter.
The lower-level repositories remain independent of XScript. Pin consistent
versions of the dependencies across both builds.

| Owner | Boundary |
|---|---|
| [DateTime](DateTime/README.md) | Reuse dates, tenors, calendars, schedule generation and day counts. |
| [Market](Market/include/fixing/fixing_series.h) | Reuse currency, benchmark identity and fixing series. Use exact-date lookup for an explicitly dated fixing. Keep scenario values separate from history. |
| [Instruments](Instruments/include/ir/swap.h) | Own swap conventions, observation rules, [resolution](Instruments/include/ir/resolver/swap.h) and pricing. |
| XScript | Own the grammar, types, contract representation, lifecycle transformations, diagnostics and CLI. |
| [XBind](XBind/README.md) and [XBench](XBench/README.md) | Expose the stable C++ API to Python first. Check results across bindings and measure repeated evaluations. |

### First native adapter

```text
language 1
trade FiveYearOIS(bank: Party, client: Party) {
    swap("EUR-FIXED-1Y-ESTR-OIS", start = 2027-01-05, end = 5Y,
         notional = [EUR 10000000, EUR 10000000],
         fixed_rate_or_spread = [0.0215, 0],
         pay_first_leg = bank, counterparty = client)
}
```

Treat `swap` as a library constructor. Map it to `instruments::ir::swap`
and call `instruments::ir::resolve`. The [selector](Instruments/data/catalog/SwapSelectors.csv)
chooses the annual fixed-leg convention for five years. The bank pays 2.15%
fixed and receives compounded €STR. Capture calendars when binding. Verify
currencies and leg order against the resolved convention.

First support standalone native swaps. Compare the script with a direct C++
construction for leg direction, dates, accruals, fixing requirements and PV
under the same market. Delegate PV to the existing pricer. Expose a clear
unsupported-operation error for embedding a swap inside a conditional until
the adapter can preserve every cash flow and observation rule. In particular,
do not approximate compounded €STR as one fixing.

## Delivery order

| Milestone | Work | Exit test |
|---|---|---|
| 1. Specify | Write the grammar, type rules and dated examples in `docs/` and `Examples/`. Add expected flows and diagnostics under `Testing/Reference/`. | Fixed payment, two-coupon bond, European call and the note above have hand-checked fixtures. |
| 2. Parse and check | Add a lexer, recursive-descent parser, typed representation and `xscript check`. | Reject mixed currencies, invalid identifiers and future-dependent payments at the right source location. |
| 3. Run the lifecycle | Implement `requirements`, `advance` and `evaluate` in C++ and the CLI. | All four note paths pass. Stepwise and one-shot runs agree. Test missing history, duplicate flows and dead branches. **Release v0.1 here.** |
| 4. Integrate rates | Add the optional swap adapter and a native comparison fixture. | The five-year swap matches direct Instruments construction, resolution and pricing. |
| 5. Extend on demand | Add bounded schedule expansion, Python via XBind and XBench coverage. Profile before adding compiled evaluation. | Repeated schedules agree with explicit bundles. Python and C++ agree on flows and errors. |

Follow the sibling layout with `include/xscript/`, `src/`, `Examples/`,
`Testing/Cxx/`, `Testing/Reference/`, `Scripts/` and `docs/`. Exercise CMake,
Bazel and installed consumers in CI. Keep general exotic pricing, optimal
exercise, continuous monitoring and trade execution outside the first release.
