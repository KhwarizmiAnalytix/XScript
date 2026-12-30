// SPDX-FileCopyrightText: Copyright (c) 2026 XSigma

// XScript inside an XGraph portfolio graph: a EUR quote reprices only what
// depends on EUR, compiled kernels are reused, and a fixing moves one trade.

#include "TestSupport.h"
#include "xgraph_session.h"
#include "xscript/black_scholes.h"
#include "xscript/xgraph.h"

#ifdef XSCRIPT_TEST_COMPILER
#include "xscript/compiler.h"
#endif

#include <atomic>
#include <cmath>
#include <exception>
#include <fstream>
#include <iterator>

namespace ts = xscript;
namespace px = xscript::pricing;
namespace xg = xscript::graph;
using ts::testing::on;
using ts::testing::require;

namespace
{
std::atomic<int> eur_models{0};
std::atomic<int> usd_models{0};

ts::contract call(const std::string& currency, const std::string& underlying)
{
    return ts::bind(ts::parse("language 2 trade T(seller: Party, buyer: Party, underlying: "
                              "Equity<" +
                              currency +
                              ">) { pay seller -> buyer on 2028-01-05 amount "
                              "max(observe(underlying, 2028-01-05) - " +
                              currency + " 100, " + currency + " 0) }"),
        {{"seller", "A"}, {"buyer", "B"}, {"underlying", underlying}});
}

// A model node: rebuilt only when its own quote changes.
xgraph::node_id add_model(xgraph::xgraph_builder& builder,
    const std::string&                            underlying,
    const std::string&                            currency,
    std::atomic<int>&                             builds,
    xgraph::node_id                               spot)
{
    const auto node = builder.add_node("model " + currency,
        xgraph::call(
            [underlying = underlying, currency = currency, &builds](
                const double& level) -> xg::model_ptr
            {
                ++builds;
                return std::make_shared<px::black_scholes>(px::black_scholes_inputs{
                    underlying, currency, level, 0.02, 0.01, 0.2, on("2027-01-05")});
            }));
    builder.depends_on(node, spot);
    return node;
}

template <class T> const T& read(const xgraph::xgraph_session& session, xgraph::node_id id)
{
    const std::any* value = session.result(id);
    require(value != nullptr, "no result");
    return std::any_cast<const T&>(*value);
}

double value(const xgraph::xgraph_session& session, xgraph::node_id id, const char* currency)
{
    return read<px::pricing_result>(session, id).values_.at(currency);
}
}  // namespace

int main(int argc, char** argv)
{
    try
    {
        auto planner = std::make_shared<px::planner>();
#ifdef XSCRIPT_TEST_COMPILER
        require(argc == 3, "usage: <compiler> <include directory>");
        auto compiler =
            std::make_shared<ts::exec::compiler>(ts::exec::compile_options{argv[1], argv[2]});
        // The compiler caches each kernel and keeps it loaded.
        planner->add(px::monte_carlo_provider([&](const ts::exec::executable& program)
            { return compiler->compile(program)->entry(); }));
#else
        static_cast<void>(argc);
        static_cast<void>(argv);
        planner->add(px::monte_carlo_provider());
#endif
        px::pricing_options options;
        options.samples_ = 20000;

        xgraph::xgraph_builder builder;
        const auto             eur_spot  = builder.add_input("EUR spot");
        const auto             usd_spot  = builder.add_input("USD spot");
        const auto             eur_model = add_model(builder, "SX5E", "EUR", eur_models, eur_spot);
        const auto             usd_model = add_model(builder, "SPX", "USD", usd_models, usd_spot);
        const auto             eur_trade = xg::add_trade(builder, "EUR call");
        const auto             usd_trade = xg::add_trade(builder, "USD call");

        // A note with a lifecycle: its history is an input of its own.
        std::ifstream     file("Examples/TwoDateNote.trade");
        const std::string source(std::istreambuf_iterator<char>{file}, {});
        const auto        note    = ts::bind(ts::parse(source),
                      {{"issuer", "A"}, {"holder", "B"}, {"index", "X"}, {"initial", "100"}});
        const auto        history = builder.add_input("fixings");
        const auto residual = xg::add_residual(builder, "note", note, history, on("2028-01-05"));

        const auto eur_price =
            xg::add_price(builder, "EUR price", planner, eur_trade, eur_model, options);
        const auto usd_price =
            xg::add_price(builder, "USD price", planner, usd_trade, usd_model, options);
        const auto eur_total = xg::add_total(builder, "EUR total", "EUR", {eur_price});
        const auto usd_total = xg::add_total(builder, "USD total", "USD", {usd_price});

        std::shared_ptr<xgraph::xgraph_dependency_graph> graph;
        require(builder.build(graph).ok(), "build");
        xgraph::xgraph_executor executor;
        xgraph::xgraph_session  session(graph, executor);
        session.set_input(eur_spot, 100.0);
        session.set_input(usd_spot, 100.0);
        session.set_input(eur_trade, call("EUR", "SX5E"));
        session.set_input(usd_trade, call("USD", "SPX"));
        session.set_input(history, ts::fixings{});
        const std::vector<xgraph::node_id> targets{eur_total, usd_total, residual};
        const auto                         first = session.evaluate(targets);
        require(first.ok(), first.message());
        require(eur_models == 1 && usd_models == 1, "each model once");

        // The graph gives the same number as pricing directly.
        const px::black_scholes direct({"SX5E", "EUR", 100, 0.02, 0.01, 0.2, on("2027-01-05")});
        require(value(session, eur_price, "EUR") ==
                    planner->price(call("EUR", "SX5E"), direct, options).values_.at("EUR"),
            "same as direct");
#ifdef XSCRIPT_TEST_COMPILER
        const auto compiled = compiler->compilations();
#endif
        const auto* usd_before = session.result(usd_price);
        const auto  scenario   = session;  // shares every result

        // A EUR bump.
        session.set_input(eur_spot, 101.0);
        require(session.result(eur_price) == nullptr && session.result(eur_total) == nullptr,
            "EUR dropped");
        require(session.result(usd_price) == usd_before && session.result(residual) != nullptr,
            "USD kept");
        require(session.evaluate(targets).ok(), "bumped");
        require(eur_models == 2 && usd_models == 1, "only the EUR model is rebuilt");
        require(value(session, eur_price, "EUR") > value(scenario, eur_price, "EUR"),
            "higher spot, higher call");
        require(
            read<double>(session, usd_total) == read<double>(scenario, usd_total), "USD unchanged");
#ifdef XSCRIPT_TEST_COMPILER
        require(compiler->compilations() == compiled, "the EUR kernel is reused");
#endif

        // A fixing moves the note and nothing else.
        session.set_input(history, ts::fixings{{{"X", on("2028-01-05")}, 105}});
        require(session.result(eur_price) != nullptr && session.result(residual) == nullptr,
            "only the note");
        require(session.evaluate(targets).ok(), "fixing");
        require(read<ts::contract>(session, residual).empty() == false && eur_models == 2 &&
                    usd_models == 1,
            "no repricing");

        // A conflicting fixing fails its node and leaves the prices alone.
        ts::advancement done = ts::advance(note, on("2028-01-05"), {{{"X", on("2028-01-05")}, 90}});
        xgraph::xgraph_builder again;
        const auto             input = again.add_input("fixings");
        const auto next = xg::add_residual(again, "note", done.remaining_, input, on("2028-01-05"));
        std::shared_ptr<xgraph::xgraph_dependency_graph> other;
        require(again.build(other).ok(), "build");
        xgraph::xgraph_session conflicted(other, executor);
        conflicted.set_input(input, ts::fixings{{{"X", on("2028-01-05")}, 95}});
        const auto status = conflicted.evaluate({next});
        require(!status.ok() && status.message().find("conflicting fixing") != std::string::npos,
            "conflict reported");

        std::cout << "XGraph checks passed\n";
        return 0;
    }
    catch (const std::exception& e)
    {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
