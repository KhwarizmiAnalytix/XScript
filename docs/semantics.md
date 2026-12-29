# Semantic invariants

This page states what contracts and the lifecycle API guarantee. It applies to
`language 1` and `language 2` unless a line says otherwise.
[The language guide](language.md) describes the syntax. A later compiled
evaluator must reproduce these results, with the interpreter in
`src/lifecycle.cpp` as the reference. Each invariant is checked by
[TestSemantics.cpp](../Testing/Cxx/TestSemantics.cpp) or
[TestXScript.cpp](../Testing/Cxx/TestXScript.cpp).

## Numbers

- All values are IEEE 754 binary64. Comparisons are exact. There is no
  tolerance, so `0.1 + 0.2 == 0.3` is false.
- Operations are evaluated one at a time in source order of precedence. No
  reassociation or fused multiply-add is assumed. Do not build with fast-math.
- A barrier applies to the computed value. With `initial = 100`, the fixing
  just below 60 divides to the same double as `0.60` and does not breach
  `w < 0.60`.
- No rounding is applied to amounts. The application applies contractual
  rounding.
- Division by zero and non-finite results or fixings raise `diagnostic` when
  they are evaluated.

## Units (`language 2`)

- Money carries a currency, and an FX rate carries a currency pair. Both are
  checked by `parse`. A currency given by a parameter matches only itself, even
  if a booking binds it to the same code as a literal.
- Only `convert` changes currency, and only from the quote's base currency.
  `inverse` reverses a quote.
- `Rate` is a plain decimal number. It is not a separate dimension yet.
- A supplied FX fixing must be positive.
- `and` and `or` evaluate the right side only when the left side does not
  decide the result.

## Time

- Dates are calendar days. There is no time of day, time zone or holiday
  adjustment.
- Cutoffs are inclusive. A value published on a day is usable that day, before
  payment.
- A cutoff never moves backwards. It can stay the same, to supply a late value.
- A payment is emitted once, when the cutoff reaches its date and its amount
  and conditions are resolved. A late value does not change its date.
- Emitted payments are ordered by date. On one date they keep the order in which
  the contract lists them, which for events is execution order. Emission says nothing about
  settlement.

## Observations

- A fixing is identified by the bound index name and the fixing date. Two
  parameters bound to the same name share it.
- The publication date in `observe` says when that expression can use the
  value. It is not part of the identity. Two expressions can declare different
  publication dates for one fixing: each waits for its own date, and both read
  the same stored value.
- A snapshot stores a supplied value once any `observe` of that identity is
  published, even in a branch that is still undecided.
- The first stored value is kept. `advance` ignores a later different one.
  `find_conflicts` lists such values and `advance_strict` rejects them. See
  [ADR 0001](adr/0001-conflicting-fixings.md).

## Events (`language 2`)

- Events run in date order. Blocks that share a date run in the order they are
  declared.
- Each block sees the state left by the previous one, and its own statements run
  in order.
- `terminate` stops the rest of the block and every later event. Payments already
  issued stay pending and are paid on their dates.
- A condition or assignment may use only values published by the event date. A
  payment amount may use values published by the payment date. A payment cannot
  be dated before its event.
- A schedule is expanded once, by `bind`. Changing a calendar later does not move
  the dates of a bound contract.
- Nothing after a termination is evaluated, so later fixings are not needed.
- A state that chains through a missing fixing is unknown. `advance` can report
  the latest blocking fixing first and earlier ones once it arrives.
- `states` gives each state after the last event at or before the cutoff.
  `alive` is 0 once terminated.
- Discretionary exercise is not supported.
- Monitoring is at the scheduled dates only. It is not continuous monitoring.

## Branches and evaluation

- An inactive branch is never evaluated. It needs no fixing and cannot fail.
- Until a condition resolves, nothing behind it is evaluated or reported as
  missing.
- A zero amount is a payment. A branch not taken produces no payment.
- Expressions fixed by the booking terms alone are evaluated by `bind`, so
  `EUR 1 / 0` outside a condition fails at binding.
- `requirements` lists possible payments, including those behind conditions
  that are not yet decided.

## Exercise

- A decision is data: 1 or 0 for the party and date. Any other value is an error.
- `advance` and `evaluate` never decide. A missing decision is missing data.
- A pricing provider decides using only what is known at that date.

## Identity

- A `pay` clause is numbered by its position in the source, starting at 1. Dead
  branches keep their numbers.
- Outside events the payment ID is that number. In an `on` block it is
  `clause * 100000 + occurrence`, where occurrence counts the dates of the
  block's schedule from 1. IDs do not change as a contract reduces.
- IDs are unique within one template only. The application combines them with
  its booking ID and template version.
- A contract value is an immutable snapshot. Advancing it returns a new one and
  leaves the original usable.

## Compatibility and versioning

- The source declares `language 1`. A change that would alter the meaning of,
  or reject, an accepted `language 1` file requires a new language number.
  Version 1 files keep version 1 behaviour.
- `language 2` is provisional until the first release that includes it.
- The contract IR carries its own `kSchemaVersion`. Its dump and fingerprint can
  differ between schema versions.
- Public functions and struct layouts are kept within a minor release. New
  behaviour arrives as a new function, such as `advance_strict`.
- Before 1.0, a minor release can break the C++ API or ABI. The release notes
  must say so. The CMake package accepts only the same minor version.
- Diagnostic text is for people and can change.
