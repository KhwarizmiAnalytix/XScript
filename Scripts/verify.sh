#!/bin/sh
# Run from any directory. The optional argument is an installed Instruments prefix.
set -eu
cd "$(dirname "$0")/.."
formatter=clang-format
if [ -x .lintbin/clang-format ]; then formatter=.lintbin/clang-format; fi
"$formatter" --dry-run --Werror include/xscript/*.h src/*.h src/*.cpp Testing/*/*.cpp
for mode in OFF ON; do
    dir="$PWD/build-verify-$mode"
    python3 Scripts/setup.py config.build.test.install.ninja.clangtidy \
        --build-dir="$dir" --shared="$mode" --install-prefix="$dir/prefix" \
        -DCMAKE_CXX_FLAGS="-Wall -Wextra -Wpedantic -Werror"
    "$dir/prefix/bin/xscript" check Examples/TwoDateNote.trade
    cmake -S Testing/Consumer -B "$dir/consumer" -G Ninja -DCMAKE_PREFIX_PATH="$dir/prefix" \
        -DCMAKE_CXX_CLANG_TIDY=clang-tidy
    cmake --build "$dir/consumer"
    ctest --test-dir "$dir/consumer" --output-on-failure
done
if [ "$#" -gt 0 ]; then
    python3 Scripts/setup.py config.build.test.install.ninja.clangtidy.instruments \
        --build-dir=build-integration --prefix-path="$1" -DXSCRIPT_WITH_DATETIME=ON -DXSCRIPT_WITH_COMPILER=ON -DXSCRIPT_WITH_MARKET=ON \
        --install-prefix="$PWD/build-integration/prefix"
    cmake -S Testing/Consumer -B build-integration/consumer -G Ninja -DTEST_INSTRUMENTS=ON \
        -DCMAKE_PREFIX_PATH="$PWD/build-integration/prefix;$1" -DCMAKE_CXX_CLANG_TIDY=clang-tidy
    cmake --build build-integration/consumer
    ctest --test-dir build-integration/consumer --output-on-failure
fi
