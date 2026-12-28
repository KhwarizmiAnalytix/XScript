#!/bin/sh
# Run from any directory. The optional argument is an installed Instruments prefix.
set -eu
cd "$(dirname "$0")/.."
clang-format --dry-run --Werror include/tradescript/*.h src/*.h src/*.cpp Testing/*/*.cpp
for mode in OFF ON; do
    dir="$PWD/build-verify-$mode"
    cmake -S . -B "$dir" -G Ninja -DBUILD_SHARED_LIBS="$mode" \
        -DCMAKE_CXX_FLAGS="-Wall -Wextra -Wpedantic -Werror" \
        -DCMAKE_CXX_CLANG_TIDY=clang-tidy -DCMAKE_INSTALL_PREFIX="$dir/prefix"
    cmake --build "$dir"
    ctest --test-dir "$dir" --output-on-failure
    cmake --install "$dir"
    "$dir/prefix/bin/tradescript" check Examples/TwoDateNote.trade
    cmake -S Testing/Consumer -B "$dir/consumer" -G Ninja -DCMAKE_PREFIX_PATH="$dir/prefix" \
        -DCMAKE_CXX_CLANG_TIDY=clang-tidy
    cmake --build "$dir/consumer"
    ctest --test-dir "$dir/consumer" --output-on-failure
done
if [ "$#" -gt 0 ]; then
    cmake -S . -B build-integration -G Ninja -DTRADESCRIPT_WITH_INSTRUMENTS=ON \
        -DCMAKE_PREFIX_PATH="$1" -DCMAKE_CXX_CLANG_TIDY=clang-tidy
    cmake --build build-integration
    ctest --test-dir build-integration --output-on-failure
    cmake --install build-integration --prefix "$PWD/build-integration/prefix"
    cmake -S Testing/Consumer -B build-integration/consumer -G Ninja -DTEST_INSTRUMENTS=ON \
        -DCMAKE_PREFIX_PATH="$PWD/build-integration/prefix;$1" -DCMAKE_CXX_CLANG_TIDY=clang-tidy
    cmake --build build-integration/consumer
    ctest --test-dir build-integration/consumer --output-on-failure
fi
