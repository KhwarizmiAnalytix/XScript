# ADR 0003: events, state and calendars

Date: 2026-12-29\
Status: accepted

## Context

Path-dependent products need ordered dated events and state. The expression graph
has no mutation, and the lifecycle, conflict checks and inspection all work on
it.

## Decision

- `bind` expands each `on` block once per date, in date order, by parsing the
  block again with that date. Assignments and branches build new nodes, so the
  graph stays pure. A branch merges with `select`, which evaluates one side.
- `alive` is a state variable. Later events select their old state when it is
  false, so nothing after a termination is evaluated.
- A `state` node marks each value at an event boundary. The IR event table lists
  these nodes before and after every event. A backward method can cut the graph
  there and treat the earlier values as inputs.
- Evaluation recurses to a fixed depth and then uses an explicit stack.
- Calendars come from a `reference_data` interface. The core does no calendar
  arithmetic. The DateTime adapter is optional.
- IR schema version 2 adds `select`, `state`, state variables, events, and the
  clause and occurrence of each payment.

## Consequences

The lifecycle API did not need a second execution path. The graph grows with the
number of events: the five-year daily hybrid has about 15,000 nodes, and binding
it takes a few milliseconds.

Events are not a loop in the IR. Code generation that wants loops has to recover
them from the event table, where occurrences of one block share a label.

Corrections still replay the original booking. A persisted snapshot format is
not defined yet.
