# XScript

XScript is a C++20 library and command-line tool for describing financial
contracts. A `.trade` file specifies payments, observations and conditions.
Bind it to parties and trade parameters, inspect potential cash flows, then
apply fixings to find out what is due and what remains.

```text
language 1
trade EuropeanCall(bank: Party, client: Party, index: Index, strike: PositiveNumber) {
    let level = observe(index, 2028-01-05, 2028-01-06)
    if level > strike then
        pay bank -> client on 2028-01-07 amount EUR 1 * (level - strike)
    end
}
```

[Language guide](docs/language.md) · [Examples](Examples) · [C++ API](include/xscript/xscript.h) · [Design](docs/design.md) · [Semantics](docs/semantics.md) · [Status](docs/implementation-status.md)

## Try the two-date note

The core uses the C++ standard library. Build with CMake 3.20 or newer.

```sh
cmake -S . -B build
cmake --build build
ctest --test-dir build --output-on-failure
build/xscript check Examples/TwoDateNote.trade
build/xscript requirements Examples/TwoDateNote.trade issuer=A holder=B index=X initial=100
build/xscript advance Examples/TwoDateNote.trade issuer=A holder=B index=X initial=100 \
    --through 2028-01-05 X@2028-01-05=100
```

The first fixing triggers early redemption. The cash is due two days later.

```text
pending #1 2028-01-07 A -> B EUR 1080
```

`explain` takes the same arguments as `advance` and shows, for each payment, the
conditions tested, the fixings read and, for contracts with events, the state
before and after. `compare OLD NEW` binds two templates with the same terms and
history and reports the first condition that differs, the changed payments and
the changed future inputs. It covers that history only, and calls a match
uncertain when several payments share a date, parties and currency. The command
line has no calendars of its own. In a build with `-DXSCRIPT_WITH_DATETIME=ON`,
`--calendar NAME=FILE` loads one from holiday rules, such as
[EUTA](Examples/EUTA.holidays), for the years 1970 to 2199. `book` then prints the
trade record:

```bash
build/xscript book Examples/AutocallNote.trade --calendar EUTA=Examples/EUTA.holidays \
    --id T1 issuer=A holder=B index=SX5E "notional=EUR 1000000" coupon=0.08 \
    start=2028-01-14 maturity=2029-01-14 roll=MODFOLLOWING,EUTA \
    pay_lag=2BD,EUTA day_count=ACT/360 > T1.record
build/xscript open T1.record
```

`open` rebuilds the trade from the record and shows its terms and outstanding
payments. It needs no calendar, because the record holds what the calendar
answered at booking.

```bash
build/xscript compare Examples/TwoDateNote.trade revised.trade issuer=A holder=B \
    index=X initial=100 --through 2029-01-09 X@2028-01-05=95 X@2029-01-05=60
```

For a path that survives to the second fixing, run

```sh
build/xscript evaluate Examples/TwoDateNote.trade issuer=A holder=B index=X initial=100 \
    X@2028-01-05=95 X@2029-01-05=55
```

```text
due #3 2029-01-09 A -> B EUR 550
```

Each CLI invocation starts from the original booking. Use the C++ API to
continue from a previous result. The CLI returns 0 on success, 1 for an error
and 2 when `advance` needs missing history. Monetary results are undiscounted,
with no settlement rounding. The examples use fictional data.

## Use from C++

Install with `cmake --install build --prefix "$PWD/build/prefix"`. Use
`find_package(XScript CONFIG REQUIRED)` and link `XScript::XScript`.
See [the installed consumer](Testing/Consumer).

```cpp
#include <xscript/xscript.h>

namespace ts = xscript;
auto code = ts::parse(source, "TwoDateNote.trade");
auto note = ts::bind(code, {{"issuer","A"}, {"holder","B"}, {"index","X"}, {"initial","100"}});
auto fixing = ts::parse_date("2028-01-05");
auto first = ts::advance(note, fixing, {{{"X", fixing}, 100}});
auto pending = ts::requirements(first.remaining_);
auto paid = ts::advance(first.remaining_, ts::parse_date("2028-01-07"), {});
// paid.due_ contains one payment. paid.remaining_.empty() is true.
```

`language 2` adds money, date and currency parameters, typed equity, FX and rate
observables, mathematical functions, Boolean logic, schedules, contract state and
dated events. `xscript/ir.h` exposes
the bound contract to external pricing code. See [the language
guide](docs/language.md), [VanillaCall.trade](Examples/VanillaCall.trade) and
[HybridAutocallable.trade](Examples/HybridAutocallable.trade). Contracts with
calendar schedules are bound from C++ with `datetime_reference_data`
(`-DXSCRIPT_WITH_DATETIME=ON`) or your own `reference_data`.

To evaluate many paths, or to compile a contract to native code, see
[evaluating many paths](docs/execution.md). For present values, see
[pricing](docs/pricing.md).

`advance` keeps the first value stored for a fixing. To reject a later,
different value, call `advance_strict`. See [the semantics](docs/semantics.md).

## Native swaps

[FiveYearOIS.trade](Examples/FiveYearOIS.trade) uses the optional CMake adapter
for [Instruments](https://github.com/KhwarizmiAnalytix/Instruments). Build it
against a consistent installation of Instruments and its dependencies.

```sh
cmake -S . -B build-native -DXSCRIPT_WITH_INSTRUMENTS=ON -DCMAKE_PREFIX_PATH="$PREFIX"
cmake --build build-native
ctest --test-dir build-native --output-on-failure
```

For an installed adapter, request `find_package(XScript CONFIG REQUIRED COMPONENTS Instruments)`
and link `XScript::Instruments`. Register the calendars referenced by the
Instruments catalog before constructing a swap.

```cpp
#include <xscript/instruments.h>

auto swap = xscript::make_swap(xscript::parse(source), {{"bank","A"}, {"client","B"}});
auto resolved = instruments::ir::resolve(swap);
```

The CLI checks swap syntax and bindings. The C++ adapter validates the native
convention and leg currencies. Use Instruments for schedule resolution and PV.
[The integration test](Testing/Cxx/TestInstruments.cpp) compares a scripted swap
with a direct construction using weekend-only calendars and a flat 2% test curve.

## More

- [Pricing](docs/pricing.md) and [execution](docs/execution.md)
- [Trade records, Market fixings and Python](docs/persistence.md)
- [What is and is not done](docs/implementation-status.md)

## Development

- Run `bazel test //...` for the core and `bazel run //:xscript -- --help` for the CLI.
- Run `build/bench_xscript` from the repository root (or
  `bazel run -c opt //:bench_xscript`) for interpreter latency in a Release build.
- Run `Scripts/verify.sh` with Ninja, Clang, clang-format and clang-tidy available to
  check formatting, static analysis, static and shared builds, CLI tests and installed
  consumers. Supply an absolute Instruments installation prefix as the first argument
  to also run the swap integration.
