# Design and scope

The starting point is [LexiFi's public contract description](https://www.lexifi.com/blog/structured-thoughts/contract-description-language/).
A contract can be inspected before any market values exist, and applying events
produces a smaller set of obligations. TradeScript defines its own syntax.

## Implementation

- [Parser](../src/parser.cpp) builds an immutable expression graph. Each node has
  a type, currency where applicable, source location and latest publication day.
  A payment carries its amount node and the ordered conditions required to reach
  it. A shared `let` expression has a single node regardless of use count.
- [Lifecycle](../src/lifecycle.cpp) evaluates nodes on demand and caches results
  for one operation. It removes resolved conditions and retains unpaid obligations
  with their original IDs. Caller-owned snapshots allow alternative scenarios
  without changing earlier states.
- [Swap adapter](../include/tradescript/instruments.h) maps a standalone
  constructor into Instruments. The core stays usable with just the C++ standard
  library. Compounded rates and cash-flow schedules stay in Instruments.

## Reference projects

| Project | Design influence |
|---|---|
| [HIPERFIT/contracts](https://github.com/HIPERFIT/contracts) | Time dependence and consistent stepwise reduction |
| [OpenSourceRisk/Engine](https://github.com/OpenSourceRisk/Engine/blob/master/Docs/ScriptedTrade/scriptedtrade.tex) | Separate template, trade inputs and market scenario |
| [asavine/Scripting](https://github.com/asavine/Scripting) | Separate parsing and evaluation in C++ |
| [Derivatives-Algorithms-Lib](https://github.com/wegamekinglc/Derivatives-Algorithms-Lib) | Compare future compiled evaluation against an interpreter |

## Further work

1. Add bounded schedule expansion through DateTime. Require identical results
   to explicit payment bundles for stubs and adjusted dates.
2. Expose a stable API to Python with XBind. Compare each binding with the
   reference scenarios using XBench.
3. Profile repeated scenarios before choosing a compiled evaluator. Preserve
   conditional data requirements, payment identity and error handling.

General exotic pricing, discretionary exercise, order routing, persistence and
settlement are outside this release.
