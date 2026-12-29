# ADR 0004: executable IR and CPU kernels

Date: 2026-12-29\
Status: accepted

## Context

Pricing needs many complete paths of one contract. The reference evaluator works
on strings and maps, and builds a new cache for every path.

## Decision

- `exec::lower` turns the contract IR, not private structures, into blocks. A
  value read more than once has its own block and register. A value read once is
  computed where it is used, so an arithmetic chain stays in one block.
- A block that needs a register that is not ready asks for it and runs again
  later. There is no recursion, and nothing runs before the branch that uses it.
- A value that depends on an absent observation is NaN. Every operator that would
  otherwise produce a non-finite value fails the path instead.
- `xscript/kernel.h` holds the operators, the path status and the buffer layout.
  The block interpreter and generated C++ both use it. The reference evaluator
  does not, so it remains an independent check.
- Native compilation is a separate library. It writes C++ that depends only on
  `kernel.h`, starts the host compiler without a shell, uses strict floating
  point, limits source size and time, and caches by the whole source.
- Dates, parties and observable names stay outside the source. Literals are part
  of it. Parameters and observations are inputs.

## Value, mask and vector axes

The value type is `double`. The mask is per path: a path is paid, absent, missing
or failed. The independent axis is the path. Events in one path run in order.
Kernels are scalar and loop over paths.

No expression-template or SIMD backend was added. Contracts with state branch on
almost every event, and no measurement shows a gain that would justify one.

## Consequences

- A kernel is specific to the bound contract: `bind` removes branches that the
  terms decide. Bookings share a kernel only when their source is identical.
- Kernel diagnostics give the line and column where the failing expression starts.
  They have no file name, and the column can differ from the reference message.
- A cache hit still has to emit the source to find the kernel. Keep the returned
  handle when evaluating repeatedly.
- The cache is in memory and has no eviction.
- Generated code and the library that loads it must use the same `kernel.h`.
- Compilation needs a POSIX host and a C++20 compiler at run time.
