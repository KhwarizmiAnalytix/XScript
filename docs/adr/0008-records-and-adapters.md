# ADR 0008: trade records and optional adapters

Date: 2026-12-29\
Status: accepted

## Decision

- Persist inputs and history, not internal structures, and rebuild by replay.
- Store the calendar answers, so a calendar change does not move a booked date.
- Adapters are optional targets. The Python module is a separate project.
- Bumps are offered only for deterministic methods.

## Consequences

Replay depends on the parser keeping `language` semantics. There is no XGraph
adapter, as XGraph is not available, and no XBench fixtures.
