# ADR 0007: CUDA source without a backend

Date: 2026-12-29\
Status: accepted

## Decision

Generate CUDA from the CPU kernel source so that there is one set of semantics.
Do not offer it as a backend: no GPU or `nvcc` was available, so nothing has been
compiled or run on a device. No allocation or launch code was written that could
not be executed.

## Consequences

Milestone 6 is open. Closing it needs a runtime adapter, differential tests of
R0 to R6 on a GPU, and reuse across batches and bumps measured there.
