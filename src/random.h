// SPDX-FileCopyrightText: Copyright (c) 2026 XSigma

#pragma once

#include <cmath>
#include <cstdint>
#include <numbers>

namespace xscript::pricing::detail
{
// SplitMix64 as a counter-based generator: the same on every platform.
inline std::uint64_t mix(std::uint64_t x)
{
    x += 0x9e3779b97f4a7c15ULL;
    x = (x ^ (x >> 30U)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27U)) * 0x94d049bb133111ebULL;
    return x ^ (x >> 31U);
}

/// The standard normal draw number `step` of path number `path`.
inline double normal(std::uint64_t seed, std::uint64_t path, std::uint64_t step)
{
    const auto   key    = mix(mix(seed) ^ mix(path + 0x5851f42d4c957f2dULL)) + 2 * step;
    const double scale  = 0x1.0p-53;
    const double first  = (static_cast<double>(mix(key) >> 11U) + 0.5) * scale;
    const double second = (static_cast<double>(mix(key + 1) >> 11U) + 0.5) * scale;
    return std::sqrt(-2 * std::log(first)) * std::cos(2 * std::numbers::pi * second);
}
}  // namespace xscript::pricing::detail
