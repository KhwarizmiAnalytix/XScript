# Duplication review: contract IR

Date: 2026-12-30

## Scope

`include/xscript/ir.h`, `src/ir.cpp` and the code that repeats their types or
rules. Found by reading and searching the source. Nothing was built or run, and
no source was changed. This is not a whole-project clone scan.

## Conclusion

`ir.h` declares nothing twice. The duplication is between the IR and its
neighbours.

## Findings

| # | What is repeated | Where | Recommendation |
|---|---|---|---|
| 1 | Shortest round-trip `double` formatting, same `to_chars` body, four times | `src/ir.cpp:47`, `src/executable.cpp:335`, `src/lifecycle.cpp:279`, `src/record.cpp:127` | One function in `detail`, declared in `model.h`, defined in `values.cpp` |
| 2 | The ten built-in function names, three times | `src/parser.cpp:417` (inside `reserved_2`), `:699`, `:732` | One name-to-operation table used by all three |
| 3 | The unpaid-slot loop: inspect, skip `available_ > through`, look up, store by `slot.key()` | `include/xscript/market.h:20`, `src/ir.cpp:455` | `market_fixings` calls `ir::supply` with a provider that wraps `series_lookup` |
| 4 | The `"equity:" + currency + ":" + id` key format | `src/joint.cpp:108`, `ir::observable::key` at `src/ir.cpp:82` | Build the key with `observable::key()` |
| 5 | Type and unit of an observation (equity is money, FX is `fx_rate`, decision is Boolean) | `src/ir.cpp:272`, `src/parser.cpp:756` and `:740` | Optional: one helper from observable kind and currencies to `detail::typed` |
| 6 | `state_variable`, identical fields in two namespaces | `src/model.h:83`, `ir::state_variable` | `using ir::state_variable` in `detail`, as `value_type` already is |

Findings 1 to 4 are worth fixing: a change to one copy can silently disagree
with the others. In finding 4, a change to the key format would stop the joint
model from matching equities.

## Similar but not duplicates

- `detail::event`, `detail::guard` and `detail::obligation` resemble `ir::event`,
  `ir::condition` and `ir::payment_rule`, but carry different data (diagnostic
  text, unpruned node ids).
- `operation_names` (`src/ir.cpp`) and `kernel_names` (`src/executable.cpp`)
  spell the same enum differently on purpose: canonical dump text and C++
  kernel identifiers.
- The graph walks in `ir::inspect`, `pde.cpp` `reads`, `adjoint.cpp`
  `active_nodes` and `lifecycle.cpp` `collect` answer different questions.
