# Version 1 semantic invariants

This page states what `language 1` contracts and the lifecycle API guarantee.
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

## Time

- Dates are calendar days. There is no time of day, time zone or holiday
  adjustment.
- Cutoffs are inclusive. A value published on a day is usable that day, before
  payment.
- A cutoff never moves backwards. It can stay the same, to supply a late value.
- A payment is emitted once, when the cutoff reaches its date and its amount
  and conditions are resolved. A late value does not change its date.
- Emitted payments are ordered by date, then by ID. Emission says nothing about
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

## Branches and evaluation

- An inactive branch is never evaluated. It needs no fixing and cannot fail.
- Until a condition resolves, nothing behind it is evaluated or reported as
  missing.
- A zero amount is a payment. A branch not taken produces no payment.
- Expressions fixed by the booking terms alone are evaluated by `bind`, so
  `EUR 1 / 0` outside a condition fails at binding.
- `requirements` lists possible payments, including those behind conditions
  that are not yet decided.

## Identity

- A payment ID is its position among the `pay` clauses in the source, starting
  at 1. Dead branches keep their numbers. IDs do not change as a contract
  reduces.
- IDs are unique within one template only. The application combines them with
  its booking ID and template version.
- A contract value is an immutable snapshot. Advancing it returns a new one and
  leaves the original usable.

## Compatibility and versioning

- The source declares `language 1`. A change that would alter the meaning of,
  or reject, an accepted `language 1` file requires a new language number.
  Version 1 files keep version 1 behaviour.
- Public functions and struct layouts are kept within a minor release. New
  behaviour arrives as a new function, such as `advance_strict`.
- Before 1.0, a minor release can break the C++ API or ABI. The release notes
  must say so. The CMake package accepts only the same minor version.
- Diagnostic text is for people and can change.
