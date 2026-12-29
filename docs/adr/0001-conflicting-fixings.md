# ADR 0001: conflicting fixings

Date: 2026-12-29\
Status: accepted

## Context

A snapshot keeps the first value it stores for a fixing. When a corrected value
arrived later, `advance` ignored it without saying so. A note that redeemed
early on 100 still paid 1,080 after the fixing was corrected to 95, while a
replay from the booking paid 1,000.

## Decision

`advance` keeps its behaviour, which version 1 documents. Two functions were
added:

- `find_conflicts(trade, through, history)` returns each fixing whose supplied
  value differs from the stored one.
- `advance_strict` throws if that list is not empty, and otherwise is `advance`.

Values are compared exactly. Two NaN values count as the same. Only values that
`advance` would read at the cutoff are compared.

Correction stays what it was: replay the original booking with corrected
history, then reconcile the payments already emitted. Stored history is never
edited in place.

## Consequences

Callers have to opt in. No existing signature or struct layout changed. New
integrations should call `advance_strict`. Making it the default would be an
incompatible change.

Publication vintage is not modelled. A fixing identity is still (index, date).
