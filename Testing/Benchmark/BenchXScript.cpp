// SPDX-FileCopyrightText: Copyright (c) 2026 XSigma

// Baseline latency of the version 1 interpreter. Run from the repository root:
//   bench_xscript [iterations]

#include "xscript/xscript.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <exception>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <string>

namespace ts = xscript;
namespace
{
constexpr int kRepeats = 5;

template <class Action> void measure(const char* name, int iterations, Action action)
{
    std::array<double, kRepeats> nanos{};
    double                       check = 0;
    for (int i = 0; i < iterations / 10 + 1; ++i)
    {
        check += action();  // warm up
    }
    for (auto& sample : nanos)
    {
        auto start = std::chrono::steady_clock::now();
        for (int i = 0; i < iterations; ++i)
        {
            check += action();
        }
        std::chrono::duration<double, std::nano> spent = std::chrono::steady_clock::now() - start;
        sample                                         = spent.count() / iterations;
    }
    std::ranges::sort(nanos);
    // Printing the accumulated result keeps the work observable.
    std::cout << std::left << std::setw(10) << name << std::right << std::fixed
              << std::setprecision(0) << std::setw(10) << nanos[kRepeats / 2] << std::setw(10)
              << nanos.front() << std::setw(10) << nanos.back() << "   check=" << check << '\n';
}
}  // namespace

int main(int argc, char** argv)
{
    try
    {
        const int     iterations = argc > 1 ? static_cast<int>(ts::parse_number(argv[1])) : 20000;
        std::ifstream input("Examples/TwoDateNote.trade");
        if (!input || iterations < 1)
        {
            std::cerr << "run from the repository root with a positive iteration count\n";
            return 1;
        }
        const std::string source(std::istreambuf_iterator<char>{input}, {});
        const ts::terms terms{{"issuer", "A"}, {"holder", "B"}, {"initial", "100"}, {"index", "X"}};
        const auto      code       = ts::parse(source);
        const auto      note       = ts::bind(code, terms);
        const ts::day   first_date = ts::parse_date("2028-01-05");
        const ts::fixings path{{{"X", first_date}, 95}, {{"X", ts::parse_date("2029-01-05")}, 55}};

        std::cout << "TwoDateNote, ns per call over " << iterations << " iterations x " << kRepeats
                  << "\noperation     median       min       max\n";
        measure("parse",
            iterations,
            [&] { return static_cast<double>(ts::parse(source).name().size()); });
        measure("bind", iterations, [&] { return ts::bind(code, terms).empty() ? 0.0 : 1.0; });
        measure("advance",
            iterations,
            [&] { return static_cast<double>(ts::advance(note, first_date, path).due_.size()); });
        measure("evaluate", iterations, [&] { return ts::evaluate(note, path).at(0).amount_; });
        return 0;
    }
    catch (const std::exception& e)
    {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
