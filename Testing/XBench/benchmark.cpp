// SPDX-FileCopyrightText: Copyright (c) 2026 XSigma

// Values shared across backends and languages, checked by XBench.

#include "xscript/black_scholes.h"
#include "xscript/compiler.h"

#include <xbench/xbench.h>

#include <cstdio>
#include <exception>
#include <numeric>

namespace ex = xscript::exec;
namespace px = xscript::pricing;

int main()
try
{
    const auto trade = xscript::bind(
        xscript::parse("language 2 trade Call(seller: Party, buyer: Party, underlying: "
                       "Equity<EUR>) { pay seller -> buyer on 2028-01-05 amount "
                       "max(observe(underlying, 2028-01-05) - EUR 100, EUR 0) }"),
        {{"seller", "A"}, {"buyer", "B"}, {"underlying", "SX5E"}});
    px::planner planner;
    planner.add(px::closed_form_provider());
    const px::black_scholes model(
        {"SX5E", "EUR", 100, 0.02, 0.01, 0.20, xscript::parse_date("2027-01-05")});

    const auto program = ex::prepare(trade);
    auto       batch   = ex::make_batch(program, 4096);
    model.simulate(program.slots_, 1, 0, batch);
    ex::compiler  compiler({XSCRIPT_BENCH_COMPILER, XSCRIPT_BENCH_INCLUDE});
    const auto    native = compiler.compile(program);
    ex::workspace space;
    const auto    paths = [&](xscript::kernel::entry_point entry)
    {
        ex::run(program, batch, space, entry);
        const auto& amounts = space.results_.amounts_;
        return std::accumulate(amounts.begin(), amounts.end(), 0.0) / 4096;
    };

    xbench::runner bench("xscript", "cpp");
    bench.run("call_price", [&] { return planner.price(trade, model).values_.at("EUR"); });
    bench.run("paths_interpreter", [&] { return paths(nullptr); });
    bench.run("paths_native", [&] { return paths(native->entry()); });
    bench.write();
}
catch (const std::exception& error)
{
    std::fprintf(stderr, "XScript benchmark failed: %s\n", error.what());
    return 1;
}
catch (...)
{
    std::fputs("XScript benchmark failed with an unknown exception\n", stderr);
    return 1;
}
