# ADR 0005: pricing interfaces and first providers

Date: 2026-12-29\
Status: accepted

## Context

One contract must be priced by different methods without knowing which, and no
model may enter the core.

## Decision

- Pricing is a separate library. The core does not depend on it.
- A model states its capabilities through interfaces: discounting, path
  generation and lognormal marginals. A provider checks for the ones it needs.
- The planner inspects the contract IR once, applies checks no provider may skip
  (history and payment dates, discounting), and picks by a fixed method order.
- The closed form does not match product names or expression shapes. It reduces
  the payoff to a piecewise linear function of the one observation and integrates
  each piece exactly. Anything else is refused.
- Payment currency must equal the currency of the observation. Quanto and FX
  adjustments belong to a model that supports them.
- Monte Carlo runs the contract's kernel. Random numbers are a counter-based
  generator, so results depend on the seed and path number, not on batching or
  the platform's library distributions.
- `hybrid` and the GPU backends are names only.

## Consequences

- A new provider or model needs no change to XScript.
- There is no result for more than one reporting currency, no risk and no early
  exercise.
- The planner lowers the contract on every call.
