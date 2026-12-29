# ADR 0006: exercise rights and backward pricing

Date: 2026-12-29\
Status: accepted

## Decision

- A right is a Boolean observation, `exercise(party)`. The lifecycle stores the
  decision; only providers optimise it.
- The grid solves the contract's own events: it cuts each event's kernel at its
  state variables and solves one grid per reachable state, at most 256.
- State that depends on the level (running extremes, averages) is refused, not
  discretised.
- Least-squares regression fits on training paths and values on fresh ones.
- No lattice adapter: there is no lattice library to adapt.

## Consequences

The grid is one factor, one currency and zero-gamma at its boundaries. Regression
has one underlying, one right per date and no other contract state, and gives no
dual upper bound.
