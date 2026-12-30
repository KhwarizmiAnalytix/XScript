# Persistence and adapters

## Trade records

[`xscript/record.h`](../include/xscript/record.h) keeps what rebuilds a booking:
source, terms, the calendar answers given at booking, the accepted fixings, the
cutoff and the payments emitted.

```cpp
auto record = xscript::book("T-1", source, inputs, &calendars);
auto due = xscript::advance(record, today, history);   // each payment once
std::string text = xscript::save(record);
auto contract = xscript::open(xscript::load(text));    // no calendar needed
```

- `advance` uses `advance_strict`. A corrected fixing is a conflict.
- `open` replays the history and fails if the payments differ from the ledger.
- The format is versioned (`trade_record::kFormat`, now 1). Unknown versions and
  malformed text are rejected. The
  [version 1 fixture](../Testing/Reference/record_v1.txt) must stay readable.
- A record says what was emitted, not what was settled. It is not tamper proof,
  and storing it atomically is the application's job.

## Market fixings

With `-DXSCRIPT_WITH_MARKET=ON`, target `XScript::Market` and
[`xscript/market.h`](../include/xscript/market.h) read a contract's fixings from
`market::fixing_series`. You map each observable to a series. Nothing is carried
forward over a missing date.

## XGraph

With `-DXSCRIPT_WITH_XGRAPH=ON`, target `XScript::XGraph` and
[`xscript/xgraph.h`](../include/xscript/xgraph.h) make a contract's residual and
its price into nodes of an
[XGraph](https://github.com/KhwarizmiAnalytix/XGraph) application graph. XGraph
decides what to recompute; no expression of a contract becomes a node. The
[test](../Testing/Cxx/TestXGraph.cpp) shows that a EUR quote rebuilds only the
EUR model and price, reuses the compiled kernel and leaves USD results in place.

On macOS, use XGraph `7a491cb` or later. Earlier revisions link the shared library
against Homebrew's `libc++`, so an XScript diagnostic thrown inside a node
arrives as "unknown exception".

## Python

[`Python/`](../Python) is a standalone project that
[XBind](https://github.com/KhwarizmiAnalytix/XBind) turns into a module with
`book`, `advance` and `price_black_scholes`. The core does not depend on it.
Install XScript, then from a copy of the directory:

```bash
xbind init .
CMAKE_PREFIX_PATH=/path/to/xscript/prefix python -m pip install ./bindings
python test_binding.py   # run the repository's copy, which finds Examples/
```

XScript should be built with position-independent code. CI does not build it.

## XBench

[`Testing/XBench`](../Testing/XBench) is a standalone suite: the closed-form call
from C++ and Python, and the same paths interpreted and compiled, against one
[reference](../Testing/XBench/reference/xscript.json). CI does not run it, and no
speed baseline is committed.

```bash
cmake -S Testing/XBench -B build-xbench -DCMAKE_PREFIX_PATH=/path/to/prefix \
      -DXBench_DIR="$(xbench cmake-dir)"
cmake --build build-xbench
xbench run --reference Testing/XBench/reference/xscript.json --values-only \
    --runner cpp=build-xbench/xscript_xbench \
    --runner "python=python Testing/XBench/benchmark.py"
```
