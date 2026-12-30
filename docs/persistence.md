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

- Every calendar, convention and day count answer is stored, so `open` needs no
  calendar.
- `advance` uses `advance_strict`. A corrected fixing is a conflict.
- `open` replays the history and fails if the payments differ from the ledger.
- The format is versioned (`trade_record::kFormat`, now 2). Each emitted payment
  keeps its ID, date, payer, receiver, currency and amount, and `open` checks all
  of them against the replay. Unknown versions and malformed text are rejected.
- A version 1 record, such as the
  [fixture](../Testing/Reference/record_v1.txt), still loads, but cannot be
  opened, advanced or saved until migrated. Its ledger has no payer, receiver or
  currency, so take them from an independent system, such as the settlement one,
  and not from replaying the record:

  ```cpp
  auto record   = xscript::load(old_text);
  auto migrated = xscript::migrate_v1(record, confirmed);  // one cash_flow per emission
  ```

  Migration fails on a missing, extra or duplicate confirmation, on a different
  date or amount, or if the replay does not give the confirmed payments. Keep
  the original text. Format 2 text is not readable by 0.1 or earlier 0.2 builds.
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
`book`, `advance`, `price_black_scholes` and `price_record_black_scholes`. The
last one prices what a stored record still owes and returns values, errors and
how they were obtained. A refusal raises `RuntimeError` with the reasons. The core does not depend on it.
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
