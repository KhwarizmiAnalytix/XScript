# Evaluating many paths

`evaluate` and `advance` work on one history at a time. For many complete paths,
prepare the contract once and fill plain buffers.

```cpp
#include "xscript/executable.h"
namespace ex = xscript::exec;

const auto    program = ex::prepare(trade);          // the unpaid obligations
auto          batch   = ex::make_batch(program, paths);
for (std::size_t slot = 0; slot < program.slots_.size(); ++slot)
    for (std::size_t path = 0; path < paths; ++path)
        batch.set(slot, path, value_of(program.slots_[slot], path));

ex::workspace space;                                  // one per thread
ex::run(program, batch, space);
const auto flows = ex::cash_flows(program, space.results_, 0);
```

`program.slots_` lists what each row of the batch means: the observable, fixing
date and publication date. Values the contract already stores are filled in.

`space.results_` holds `paid_` and `amounts_` per payment and path, and a
`status_` per path. A payment of zero is paid; an absent one is not. A path that
fails or misses a fixing that it needs pays nothing.

## Native code

Configure with `-DXSCRIPT_WITH_COMPILER=ON` and link `XScript::Compiler`.

```cpp
#include "xscript/compiler.h"

ex::compiler compiler({"c++", "/path/to/XScript/include"});
const auto   native = compiler.compile(program);
ex::run(program, batch, space, native->entry());
```

`include_directory_` must hold `xscript/kernel.h`. The library compiles only the
source that `emit_cpp` produces, with strict floating point. `compile` caches
kernels in memory and can be called from several threads.

Compilation takes hundreds of milliseconds, or seconds for long daily schedules.
It pays off when the same kernel evaluates many paths.

## CUDA source

`ex::emit_cuda(program)` returns a CUDA kernel, one path per thread, built from
the same block functions and `kernel.h` as the CPU. It has only been checked by
emulating the thread indices on the host (`cuda_emulation` test). It has never
been compiled by `nvcc` or run on a GPU, there is no runtime adapter to allocate
and launch, and the planner refuses GPU backends.

## Inspecting the generated form

`ex::dump(program)` prints the blocks. `ex::emit_cpp(program)` prints the source.
