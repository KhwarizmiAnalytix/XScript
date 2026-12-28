# Review, build, and test

Date: 2026-12-28  
Scope: uncommitted working tree on `main` (`44fd81a` plus the TradeScript → XScript rename, CMake/Bazel packaging, lint/setup tooling, and test updates).  
Disposition: the core library, CLI, installed CMake consumers, and optional Instruments adapter built and passed on this macOS Clang host. Remaining items are packaging, CI, and tooling gaps rather than failing tests.

Source under review was left unchanged. This report is the only added file.

## Environment

| Item | Value |
|---|---|
| Host | macOS Darwin 27.2.0, arm64 |
| Compiler | Clang 23.1.7 (`/opt/homebrew/opt/llvm/bin/clang++`) |
| CMake generator | Ninja for `Scripts/setup.py`; Unix Makefiles for the README commands |
| Bazel | bazelisk via `Scripts/setup_bazel.py` |
| Instruments prefix | `/Users/toufikbellaj/dev/lego/XScript/build-prefix` |

Windows, Linux, GCC, and MSVC were not run locally. CI covers Ubuntu and macOS for the core CMake matrix and Ubuntu Bazel.

## What changed

The public library, headers, CLI, CMake package, and Bazel module were renamed from TradeScript to XScript (`xscript` namespace, `XScript::XScript`, `include/xscript/`). The C++ diff is mostly that rename plus brace and SPDX formatting. Swap-term checks moved from `Testing/Cxx/TestXScript.cpp` into `Testing/Cxx/TestInstruments.cpp`, which now always validates `FiveYearOIS.trade` and runs the native PV comparison only when `XSCRIPT_WITH_INSTRUMENTS` is on.

Build support added `Scripts/setup.py`, `Scripts/setup_bazel.py`, sanitizer/LTO/cache/tidy CMake helpers, lintrunner policy files, and an installed-consumer test.

No remaining `TradeScript` / `tradescript` identifiers were found in first-party sources, docs, or build files.

## Build and test evidence

All commands were run from `/Users/toufikbellaj/dev/lego/XScript`.

### CMake core

| Command | Result |
|---|---|
| `python3 Scripts/setup.py config.build.test --build-dir="$PWD/build-review" --compiler=clang` | Shared Release: 4/4 tests passed (`consumer`, `contracts`, `cli`, `swap_terms`) |
| `python3 Scripts/setup.py config.build.test --build-dir="$PWD/build-review-static" --compiler=clang --shared=OFF` | Static Release: 4/4 passed |
| `cmake -S . -B build-readme && cmake --build build-readme && ctest --test-dir build-readme --output-on-failure` | README path: 4/4 passed; `build-readme/xscript check Examples/TwoDateNote.trade` printed `TwoDateNote OK` |
| `python3 Scripts/setup.py config.build.test --build-dir="$PWD/build-review-werror" --compiler=clang --shared=OFF -DCMAKE_CXX_FLAGS="-Wall -Wextra -Wpedantic -Werror"` | 4/4 passed |
| `python3 Scripts/setup.py config.build.test.sanitizer --build-dir="$PWD/build-review-san" --compiler=clang --shared=OFF --build-type=Debug` | ASan+UBSan: 4/4 passed |
| `python3 Scripts/setup.py config.build.test.clangtidy --build-dir="$PWD/build-review-tidy" --compiler=clang --shared=OFF` | 4/4 passed |

README CLI examples against `build-review/bin/xscript` matched the documented output:

- early redemption: `pending #1 2028-01-07 A -> B EUR 1080`
- surviving path: `due #3 2029-01-09 A -> B EUR 550`

### Install and external consumer

| Command | Result |
|---|---|
| Static install to `build-review-static/prefix`, then `Testing/Consumer` with `find_package(XScript)` | `consumer` passed |
| Shared install to `build-review/prefix`, same consumer | `consumer` passed; installed CLI resolved `@rpath/libXScript.0.dylib` via `@loader_path/../lib` |

### Instruments adapter

| Command | Result |
|---|---|
| `python3 Scripts/setup.py config.build.test.install.instruments --build-dir="$PWD/build-review-native" --compiler=clang --shared=OFF --prefix-path="$PWD/build-prefix" --install-prefix="$PWD/build-review-native/prefix"` | 4/4 passed, including `native_swap`; PV `-75261.7` |
| Installed consumer with `-DTEST_INSTRUMENTS=ON` and prefix path `build-review-native/prefix;build-prefix` | `consumer` and `installed_swap` passed |

### Bazel

| Command | Result |
|---|---|
| `python3 Scripts/setup_bazel.py build.test` | First attempt failed: leftover `bazel-TradeScript` convenience symlink from the old module name was treated as source. After removing that generated symlink, `//:contracts`, `//:swap_terms`, and `//:xscript_consumer_test` passed |
| `python3 Scripts/setup_bazel.py build.clangtidy` | `values.cpp`, `main.cpp`, `parser.cpp`, `lifecycle.cpp` tidy exit 0 |

### Lint and formatting

| Command | Result |
|---|---|
| `python3 Testing/Scripts/test_setup.py` | 15 tests, OK |
| `python3 Scripts/lint.py --all-files` | Linting policy OK |
| `clang-format --dry-run --Werror include/xscript/*.h src/*.h src/*.cpp Testing/*/*.cpp` | Clean |
| `clang-tidy -p build-review-static --config-file=.clang-tidy` on first-party `.cpp` files | No findings |

`Scripts/verify.sh` was not run as a single script. Its pieces were run separately: clang-format, static and shared builds, install, and installed consumers, including the Instruments consumer.

## Findings

### 1. CMake clang-tidy ignores `.clang-tidy`

`Cmake/clang_tidy.cmake` forces `--checks=clang-analyzer-*`. That overrides the project `.clang-tidy` set (`bugprone-*`, `performance-*`, `readability-braces-around-statements`, and the other listed checks). `Scripts/verify.sh` enables this CMake path, so the documented verify flow does not apply the repository tidy config.

Bazel `setup_bazel.py build.clangtidy` does pass `--config-file=.clang-tidy`, but only for `src/*.cpp`. Tests are outside that Bazel analysis.

Manual `clang-tidy --config-file=.clang-tidy` on the first-party translation units was clean on this host.

Recommendation: make the CMake tidy invocation use `.clang-tidy`, and include tests if verify is meant to cover them.

### 2. Stale Bazel convenience symlink after the rename

`bazel test //...` failed in this checkout because `bazel-TradeScript` still pointed at an old execroot. Bazel ignores convenience links named after the current workspace (`bazel-XScript`), not the previous name. `.bazelignore` lists `build`, `out/`, `.venv/`, and `.build-backups/` only.

A clean CI checkout will not have that symlink. Local trees that previously built TradeScript will.

Recommendation: document removing leftover `bazel-*` links after the rename, or ignore `bazel-*` during the transition.

### 3. CI does not run the documented developer checks

`.github/workflows/ci.yml` builds and tests the core with CMake on Ubuntu/macOS and Bazel on Ubuntu. It does not run:

- `Scripts/verify.sh`
- sanitizers
- clang-tidy / `.clang-tidy`
- the Instruments swap integration
- Windows

`.github/workflows/lint-policy.yml` is present but disabled with `if: false`.

Recommendation: enable lint in CI, and add at least one Instruments job if the adapter is a supported release surface.

### 4. README binary path matches raw CMake, not `setup.py`

README examples use `build/xscript`. That is correct for `cmake -S . -B build`. `Scripts/setup.py` writes the CLI to `<build-dir>/bin/xscript`. CI uses the install prefix, which is consistent.

Recommendation: mention the `setup.py` layout, or keep README on the raw CMake path only.

### 5. Bazel package omits the CLI and Instruments adapter

`BUILD.bazel` builds the core library, CLI, and core tests. The Instruments adapter and CLI install are CMake-only. `bazel/distribution.bzl` installs the library and `xscript.h`. That matches the README statement that Bazel covers the core.

### 6. Tooling leftovers from the Logging template

These do not fail the build:

- `bazel/distribution.bzl` SPDX identifier is `PolyForm-Noncommercial-0.1.0` instead of `1.0.0`
- `.clang-tidy` still mentions an `AGENTS.md` int-enum ABI rule; this repository has no `AGENTS.md`, and `kind`/`op` are now `uint8_t`
- comments in `Scripts/helpers/cmake.py`, `Cmake/cache.cmake`, `Cmake/lto.cmake`, and `coverage.toml` still refer to Logging

### 7. Direct includes omitted where headers are used

`src/main.cpp` uses `std::string_view` and `std::optional` without including those headers. Tests similarly rely on transitive includes from `xscript/xscript.h`. The current Clang build and tidy runs accepted this. Adding the direct includes would make the files less dependent on the public header.

## Code review notes

The lifecycle contract looks consistent with the language guide and tests:

- parse checks types, currencies, and observation availability, including inactive branches
- `bind` rejects missing, extra, empty, and non-positive inputs
- `advance` keeps published fixings, ignores future history, refuses a backward cutoff, and does not emit a payment twice
- inactive branches are not evaluated, so a guarded division by zero stays quiet
- standalone swaps cannot be bound as cash-flow contracts

No functional defect was reproduced by the contract, CLI, sanitizer, or native-swap tests.

The brace-only edits in parser and lifecycle increase diff noise without changing behavior. They match `.clang-format` (`AllowShortIfStatementsOnASingleLine: Never`).

## Residual risk

- Not executed here: Windows, GCC, Linux locally, IWYU, coverage, `Scripts/verify.sh` as one command
- Instruments results depend on the local `build-prefix` installation
- Bazel analysis of tests was not part of `setup_bazel.py build.clangtidy`

## Conclusion

On this host, XScript builds and tests cleanly through the README CMake path, `Scripts/setup.py` static and shared builds, install/consumer checks, ASan/UBSan, Bazel core tests, lint, and the optional Instruments adapter. The rename looks complete. The main follow-ups are CMake clang-tidy using `.clang-tidy`, CI coverage of lint and Instruments, and cleanup of rename/template leftovers.
