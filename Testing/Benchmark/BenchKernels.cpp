// SPDX-FileCopyrightText: Copyright (c) 2026 XSigma

// Reference evaluator, block interpreter and native kernel on the same paths.
// Run from the repository root:
//   bench_kernels [paths]

#include "../Cxx/TestSupport.h"
#include "xscript/compiler.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <fstream>
#include <functional>
#include <iomanip>
#include <iterator>
#include <random>

// CMake sets both. The fallbacks suit a run from the repository root.
#ifndef XSCRIPT_TEST_COMPILER
#define XSCRIPT_TEST_COMPILER "c++"
#define XSCRIPT_TEST_INCLUDE "include"
#endif

namespace ts = xscript;
namespace ex = xscript::exec;
namespace
{
constexpr int kRepeats = 5;

// Median milliseconds of the action.
double milliseconds(const std::function<void()>& action)
{
    std::array<double, kRepeats> samples{};
    for (auto& sample : samples)
    {
        const auto start = std::chrono::steady_clock::now();
        action();
        sample = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
                     .count();
    }
    std::ranges::sort(samples);
    return samples[kRepeats / 2];
}

void measure(const std::string& name, const ts::terms& terms, std::size_t paths)
{
    const std::string path = "Examples/" + name + ".trade";
    std::ifstream     input(path);
    ts::testing::require(input.good(), "run from the repository root");
    const std::string           source(std::istreambuf_iterator<char>{input}, {});
    const ts::testing::weekends calendar;
    const auto                  code  = ts::parse(source, path);
    const auto                  trade = ts::bind(code, terms, calendar);
    ex::executable              program;
    const double                lowering = milliseconds([&] { program = ex::prepare(trade); });

    std::mt19937                           random(1);  // NOLINT(*random*,cert-msc*)
    std::uniform_real_distribution<double> level(70, 130);
    std::vector<ts::fixings>               scenarios(paths);
    for (auto& scenario : scenarios)
    {
        for (const auto& slot : program.slots_)
        {
            scenario.emplace(slot.key(), level(random));
        }
    }
    const auto batch = ex::make_batch(program, scenarios);

    // The reference is slow for long contracts, so it gets fewer paths.
    const std::size_t few   = std::min<std::size_t>(paths, program.registers_ > 1000 ? 100 : paths);
    std::size_t       check = 0;
    const double      reference = milliseconds(
        [&]
        {
            for (std::size_t p = 0; p < few; ++p)
            {
                check += ts::evaluate(trade, scenarios[p]).size();
            }
        });

    ex::workspace space;
    const double  interpreted = milliseconds([&] { ex::run(program, batch, space); });

    std::shared_ptr<const ex::compiled_kernel> native;
    ex::compiler compiler({XSCRIPT_TEST_COMPILER, XSCRIPT_TEST_INCLUDE});
    const auto   start = std::chrono::steady_clock::now();
    native             = compiler.compile(program);
    const double cold =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    const double hit      = milliseconds([&] { native = compiler.compile(program); });
    const double compiled = milliseconds([&] { ex::run(program, batch, space, native->entry()); });

    const auto per_path = [](double ms, std::size_t count)
    { return ms * 1e6 / static_cast<double>(count); };
    const auto input_bytes = program.slots_.size() * (sizeof(double) + 1);
    const auto output_bytes =
        program.outputs_.size() * (sizeof(double) + 1) + sizeof(ts::kernel::path_status);
    const auto scratch_bytes = program.registers_ * (sizeof(double) + 2 * sizeof(std::uint32_t));
    std::cout << std::fixed << std::setprecision(1) << name << "\n  nodes " << program.registers_
              << ", blocks " << program.blocks_.size() << ", observations " << program.slots_.size()
              << ", payments " << program.outputs_.size() << "\n  lower " << lowering
              << " ms, compile " << cold << " ms, cache hit " << hit
              << " ms\n  ns per path: reference " << per_path(reference, few) << ", interpreter "
              << per_path(interpreted, paths) << ", compiled " << per_path(compiled, paths)
              << "\n  bytes per path: input " << input_bytes << ", output " << output_bytes
              << "; scratch per thread " << scratch_bytes << "\n  check=" << check << '\n';
}
}  // namespace

int main(int argc, char** argv)
{
    try
    {
        const auto paths = static_cast<std::size_t>(argc > 1 ? ts::parse_number(argv[1]) : 10000.0);
        measure("TwoDateNote",
            {{"issuer", "A"}, {"holder", "B"}, {"initial", "100"}, {"index", "X"}},
            paths);
        ts::terms worst{{"issuer", "A"},
            {"holder", "B"},
            {"first", "SX5E"},
            {"second", "DAX"},
            {"notional", "EUR 1000000"},
            {"coupon", "0.02"},
            {"start", "2028-01-05"},
            {"maturity", "2029-01-05"},
            {"settlement", "TARGET"}};
        measure("WorstOfNote", worst, paths);
        measure("HybridAutocallable",
            {{"issuer", "A"},
                {"holder", "B"},
                {"eq_eur", "SX5E"},
                {"eq_usd", "SPX"},
                {"fx", "WMR"},
                {"cms10y", "EURCMS"},
                {"cms2y", "EURCMS"},
                {"notional", "EUR 1000000"},
                {"coupon", "0.02"},
                {"start", "2028-01-05"},
                {"maturity", "2029-01-05"},
                {"observation", "TARGET"},
                {"settlement", "TARGET"}},
            paths / 10 + 1);
        return 0;
    }
    catch (const std::exception& e)
    {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
