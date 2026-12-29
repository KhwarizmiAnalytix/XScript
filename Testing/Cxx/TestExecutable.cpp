// SPDX-FileCopyrightText: Copyright (c) 2026 XSigma

// The numerical kernels against the reference evaluator. Built twice: with the
// block interpreter only, and with native code as well (XSCRIPT_TEST_COMPILER).

#include "TestSupport.h"
#include "xscript/executable.h"
#ifdef XSCRIPT_TEST_COMPILER
#include "xscript/compiler.h"
#endif

#include <algorithm>
#include <exception>
#include <fstream>
#include <functional>
#include <iterator>
#include <limits>
#include <memory>
#include <random>
#include <regex>
#include <thread>
#include <utility>
#include <vector>

namespace ts = xscript;
namespace ex = xscript::exec;
using ts::testing::on;
using ts::testing::rejects;
using ts::testing::require;

namespace
{
const ts::testing::weekends& calendar()
{
    static const ts::testing::weekends result;
    return result;
}

ts::script example(const std::string& name)
{
    auto          path = "Examples/" + name + ".trade";
    std::ifstream input(path);
    require(input.good(), "missing " + path);
    return ts::parse(std::string(std::istreambuf_iterator<char>{input}, {}), path);
}

// The interpreter first, then native code when this build has it.
std::vector<ts::kernel::entry_point> backends(const ex::executable& program)
{
    std::vector<ts::kernel::entry_point> result{nullptr};
#ifdef XSCRIPT_TEST_COMPILER
    static ex::compiler native({XSCRIPT_TEST_COMPILER, XSCRIPT_TEST_INCLUDE});
    static std::vector<std::shared_ptr<const ex::compiled_kernel>> loaded;
    loaded.push_back(native.compile(program));
    result.push_back(loaded.back()->entry());
#else
    static_cast<void>(program);
#endif
    return result;
}

struct outcome
{
    std::vector<ts::cash_flow> flows_;
    std::string                error_;
};

outcome reference(const ts::contract& trade, const ts::fixings& scenario)
{
    try
    {
        return {ts::evaluate(trade, scenario), {}};
    }
    catch (const ts::diagnostic& e)
    {
        return {{}, e.what()};
    }
}

outcome kernel_path(const ex::executable& program, const ex::path_results& results, std::size_t p)
{
    try
    {
        return {ex::cash_flows(program, results, p), {}};
    }
    catch (const ts::diagnostic& e)
    {
        return {{}, e.what()};
    }
}

// The line and reason of "[file:]line:column: reason", or the whole message.
std::pair<std::string, std::string> located(const std::string& message)
{
    static const std::regex pattern(R"(^(?:[^ ]*:)?([0-9]+):[0-9]+: (.*)$)");
    std::smatch             parts;
    if (std::regex_match(message, parts, pattern))
    {
        return {parts[1], parts[2]};
    }
    return {{}, message};
}

// A kernel gives the start of the failing expression, without the file, so the
// columns can differ from the reference.
void same(const outcome& expected, const outcome& actual, const std::string& name)
{
    require(expected.flows_ == actual.flows_,
        name + ": payments differ " + expected.error_ + " / " + actual.error_);
    require(located(expected.error_) == located(actual.error_),
        name + ": '" + expected.error_ + "' is not '" + actual.error_ + "'");
}

struct tally
{
    std::size_t paid_    = 0;
    std::size_t missing_ = 0;
    std::size_t failed_  = 0;
};

void differential(const std::string& name,
    const ts::contract&              trade,
    const std::vector<ts::fixings>&  scenarios,
    tally&                           counts)
{
    const auto program = ex::prepare(trade);
    ex::validate(program);
    const auto    batch = ex::make_batch(program, scenarios);
    ex::workspace space;
    for (auto entry : backends(program))
    {
        ex::run(program, batch, space, entry);
        for (std::size_t p = 0; p < scenarios.size(); ++p)
        {
            same(reference(trade, scenarios[p]), kernel_path(program, space.results_, p), name);
        }
    }
    for (const auto& scenario : scenarios)
    {
        const auto expected = reference(trade, scenario);
        const bool missing  = expected.error_.starts_with("missing");
        counts.paid_ += expected.flows_.empty() ? 0 : 1;
        counts.missing_ += missing ? 1 : 0;
        counts.failed_ += !expected.error_.empty() && !missing ? 1 : 0;
    }
}

double draw(std::mt19937& random, const ts::ir::slot& slot)
{
    auto uniform = [&](double low, double high)
    { return std::uniform_real_distribution<double>(low, high)(random); };
    switch (slot.observable_.kind_)
    {
    case ts::ir::observable_kind::fx:
        return uniform(0.8, 1.5);
    case ts::ir::observable_kind::rate:
    case ts::ir::observable_kind::cms:
        return uniform(0.0, 0.05);
    default:
        return uniform(50, 160);
    }
}

// Complete paths, then paths with gaps, then paths with unusable values.
std::vector<ts::fixings> scenarios(const ts::contract& trade, std::size_t count)
{
    const auto               slots = ts::ir::inspect(trade).slots_;
    std::mt19937             random(20280105);  // NOLINT(*random*,cert-msc*): reproducible
    std::vector<ts::fixings> result(count);
    for (std::size_t p = 0; p < count; ++p)
    {
        for (const auto& slot : slots)
        {
            const auto chance = random() % 1000;
            if (p % 3 == 1 && chance < (p % 2 == 0 ? 300U : 3U))
            {
                continue;
            }
            result[p].emplace(slot.key(), draw(random, slot));
        }
        if (p % 3 == 2 && !slots.empty())
        {
            auto& value = result[p].at(slots[random() % slots.size()].key());
            value       = p % 2 == 0 ? std::numeric_limits<double>::infinity() : -value;
        }
    }
    return result;
}

struct product
{
    std::string name_;
    ts::terms   terms_;
};

std::vector<product> products()
{
    const ts::terms parties{{"bank", "A"}, {"client", "B"}};
    auto            with = [](ts::terms base, const ts::terms& more)
    {
        base.insert(more.begin(), more.end());
        return base;
    };
    const ts::terms option{{"seller", "A"},
        {"buyer", "B"},
        {"underlying", "SX5E"},
        {"strike", "EUR 100"},
        {"expiry", "2028-01-05"},
        {"settlement", "2028-01-07"}};
    const ts::terms note{{"issuer", "A"}, {"holder", "B"}};
    const ts::terms dated{{"start", "2028-01-05"}, {"maturity", "2029-01-05"}};
    return {{"FixedPayment", parties},
        {"EuropeanCall", with(parties, {{"index", "X"}, {"strike", "100"}})},
        {"TwoDateNote", with(note, {{"index", "X"}, {"initial", "100"}})},
        {"VanillaCall", with(option, {{"units", "3"}})},
        {"VanillaPut", with(option, {{"units", "3"}})},
        {"Digital", with(option, {{"payout", "EUR 10"}})},
        {"WorstOfNote",
            with(with(note, dated),
                {{"first", "SX5E"},
                    {"second", "DAX"},
                    {"notional", "EUR 1000000"},
                    {"coupon", "0.02"},
                    {"settlement", "TARGET"}})},
        {"FxTarf",
            with(parties,
                {{"fx", "WMR"},
                    {"strike", "1.25"},
                    {"notional", "EUR 100000"},
                    {"target", "USD 12000"}})},
        {"RangeAccrual",
            with(note,
                {{"long", "EURCMS"},
                    {"short", "EURCMS"},
                    {"notional", "EUR 1000000"},
                    {"coupon", "0.04"},
                    {"lower", "0"},
                    {"upper", "0.01"},
                    {"start", "2028-01-05"},
                    {"maturity", "2028-07-05"},
                    {"calendar", "TARGET"}})},
        {"QuantoBarrier",
            {{"seller", "A"},
                {"buyer", "B"},
                {"underlying", "SPX"},
                {"notional", "EUR 1000000"},
                {"strike", "1"},
                {"barrier", "0.6"},
                {"start", "2028-01-05"},
                {"expiry", "2028-07-05"},
                {"calendar", "TARGET"}}},
        {"HybridAutocallable",
            with(note,
                {{"eq_eur", "SX5E"},
                    {"eq_usd", "SPX"},
                    {"fx", "WMR"},
                    {"cms10y", "EURCMS"},
                    {"cms2y", "EURCMS"},
                    {"notional", "EUR 1000000"},
                    {"coupon", "0.02"},
                    {"start", "2028-01-05"},
                    {"maturity", "2029-01-05"},
                    {"observation", "TARGET"},
                    {"settlement", "TARGET"}})}};
}

// Every example, from booking and again part way through its life.
void products_agree()
{
    tally counts;
    for (const auto& item : products())
    {
        const auto trade = ts::bind(example(item.name_), item.terms_, calendar());
        const auto paths = scenarios(trade, 60);
        differential(item.name_, trade, paths, counts);

        const auto later = ts::advance(trade, on("2028-03-01"), paths.front()).remaining_;
        if (!later.empty())
        {
            differential(item.name_ + " residual", later, scenarios(later, 30), counts);
        }
    }
    std::cout << "paths: " << counts.paid_ << " paid, " << counts.missing_ << " missing, "
              << counts.failed_ << " failed\n";
    require(
        counts.paid_ > 200 && counts.missing_ > 50 && counts.failed_ > 20, "coverage of outcomes");
}

// R5: the barrier knocks out, including a level exactly on it.
void quanto_barrier()
{
    const auto all     = products();
    const auto found   = std::ranges::find(all, "QuantoBarrier", &product::name_);
    const auto trade   = ts::bind(example("QuantoBarrier"), found->terms_, calendar());
    const auto program = ex::prepare(trade);
    auto       path    = [&](double middle, double last)
    {
        ts::fixings result;
        for (const auto& slot : program.slots_)
        {
            result.emplace(slot.key(),
                slot.fixing_ == on("2028-03-15")   ? middle
                : slot.fixing_ == on("2028-07-05") ? last
                                                   : 100.0);
        }
        return result;
    };
    const auto high = ts::evaluate(trade, path(61, 125));
    require(high.size() == 1 && high[0].amount_ == 250000, "quanto call");
    require(ts::evaluate(trade, path(60, 125)).empty(), "knocked out on the barrier");
    const auto flat = ts::evaluate(trade, path(100, 90));
    require(flat.size() == 1 && flat[0].amount_ == 0, "a zero amount is still paid");
    tally counts;
    differential("QuantoBarrier", trade, {path(61, 125), path(60, 125), path(100, 90)}, counts);
}

outcome single(const ts::contract& trade, const ts::fixings& scenario, const std::string& name)
{
    tally counts;
    differential(name, trade, {scenario}, counts);
    return reference(trade, scenario);
}

// As testing::snippet, with the functions of language 2.
ts::script typed(const std::string& body)
{
    return ts::parse(
        "language 2 trade Test(a: Party,b: Party,x: Index){\n" + body + "}", "test.trade");
}

// Operators which fail, on a branch that runs and on one that does not.
void statuses_and_lazy_branches()
{
    const std::string pay = "pay a -> b on 2028-01-07 amount EUR 1";
    const std::string x   = "observe(x, 2028-01-05)";
    const std::string y   = "observe(x, 2028-01-06)";
    auto              run = [&](const std::string& body, const ts::fixings& values)
    { return single(ts::bind(typed(body), ts::testing::booking_terms()), values, body); };
    const ts::fixing_key first{"X", on("2028-01-05")};
    const ts::fixing_key second{"X", on("2028-01-06")};

    auto expect = [&](const std::string& amount, double value, const std::string& reason)
    {
        const auto result = run(pay + " * " + amount + "\n", {{first, value}});
        require(!result.error_.empty() && result.error_.ends_with(reason), "status " + reason);
    };
    expect("(1 / " + x + ")", 0, "division by zero");
    expect("log(" + x + ")", 0, "logarithm of a non-positive value");
    expect("sqrt(" + x + ")", -1, "square root of a negative value");
    expect("exp(" + x + ")", 1000, "non-finite result");
    expect("clamp(1, " + x + ", 0)", 1, "clamp bounds are reversed");
    expect("pow(" + x + ", 0)", std::numeric_limits<double>::quiet_NaN(), "for X");

    // Neither the missing fixing nor the invalid operation is reached.
    const auto skipped = run("if " + x + " > 0 then\n" + pay + "\nelse\n" + pay + " * log(" + x +
                                 " - " + x + " + " + y + ")\nend\n",
        {{first, 1}});
    require(skipped.error_.empty() && skipped.flows_.size() == 1, "inactive branch");
    const auto guarded =
        run("if " + x + " > 0 or log(" + y + ") > 0 then\n" + pay + "\nend\n", {{first, 1}});
    require(guarded.error_.empty() && guarded.flows_.size() == 1, "short circuit");

    // One path that fails does not touch its neighbours.
    const auto trade = ts::bind(typed(pay + " / " + x + "\n"), ts::testing::booking_terms());
    for (std::size_t size : {1U, 3U, 17U})
    {
        std::vector<ts::fixings> batch;
        batch.reserve(size);
        for (std::size_t p = 0; p < size; ++p)
        {
            batch.push_back({{first, p % 3 == 1 ? 0.0 : 2.0}, {second, 1.0}});
        }
        tally counts;
        differential("mixed lanes", trade, batch, counts);
    }
}

// One kernel serves every booking of the same shape, from several threads.
void reuse_and_threads()
{
    auto bound = [](const std::string& units, const std::string& party)
    {
        auto terms      = products()[3].terms_;
        terms["units"]  = units;
        terms["seller"] = party;
        return ex::prepare(ts::bind(example("VanillaCall"), terms));
    };
    const auto small = bound("1", "A");
    const auto large = bound("5", "C");
    require(ex::emit_cpp(small) == ex::emit_cpp(large), "bookings share the source");
    require(ex::dump(small) == ex::dump(large), "bookings share the blocks");
#ifdef XSCRIPT_TEST_COMPILER
    ex::compiler native({XSCRIPT_TEST_COMPILER, XSCRIPT_TEST_INCLUDE});
    const auto   one = native.compile(small);
    const auto   two = native.compile(large);
    require(one == two && native.compilations() == 1, "compiled once");
    rejects(
        [&]
        {
            ex::compiler broken({XSCRIPT_TEST_COMPILER, "/nonexistent"});
            broken.compile(small);
        },
        "compilation failed");
    rejects([&] { ex::compiler({"no-such-compiler", XSCRIPT_TEST_INCLUDE}).compile(small); },
        "compiler");
    rejects(
        [&]
        {
            ex::compiler(
                {XSCRIPT_TEST_COMPILER, XSCRIPT_TEST_INCLUDE, std::chrono::seconds(30), 10})
                .compile(small);
        },
        "too large");
#endif
    const ts::fixing_key key{"equity:EUR:SX5E", on("2028-01-05")};
    for (auto entry : backends(small))
    {
        std::vector<std::thread> workers;
        std::vector<char>        agreed(4, 0);
        workers.reserve(agreed.size());
        for (std::size_t t = 0; t < agreed.size(); ++t)
        {
            workers.emplace_back(
                [&, t]
                {
                    const auto&   program = t % 2 == 0 ? small : large;
                    ex::workspace space;
                    auto          batch = ex::make_batch(program, 200);
                    bool          ok    = true;
                    for (int round = 0; round < 50; ++round)
                    {
                        const double level = 101.0 + static_cast<double>(t) + round;
                        for (std::size_t p = 0; p < batch.paths_; ++p)
                        {
                            batch.set(0, p, level);
                        }
                        ex::run(program, batch, space, entry);
                        const double units = t % 2 == 0 ? 1 : 5;
                        ok = ok && space.results_.amounts_.back() == units * (level - 100);
                    }
                    agreed[t] = ok ? 1 : 0;
                });
        }
        for (auto& worker : workers)
        {
            worker.join();
        }
        require(std::ranges::all_of(agreed, [](char x) { return x == 1; }), "independent threads");
    }
    require(small.slots_.size() == 1 && small.slots_[0].key() == key, "one observation");
}

std::size_t count(const std::string& text, std::string_view word)
{
    std::size_t result = 0;
    for (auto at = text.find(word); at != std::string::npos; at = text.find(word, at + 1))
    {
        ++result;
    }
    return result;
}

void structure()
{
    // A chain of arithmetic is one block with no shared register.
    const auto fused = ex::prepare(ts::bind(
        ts::testing::snippet("pay a -> b on 2028-01-07 amount EUR 100 * ("
                             "observe(x, 2028-01-05) / 100 - observe(x, 2028-01-06) / 100)\n"),
        ts::testing::booking_terms()));
    require(fused.blocks_.size() == 1, "fused into one block");
    require(count(ex::emit_cpp(fused), "c.set(") == 1 && count(ex::emit_cpp(fused), "c.need(") == 0,
        "one generated function");

    // A shared let is one block, however often it is read.
    const auto  shared    = ex::prepare(ts::bind(
        ts::testing::snippet("let w = observe(x, 2028-01-05) / 100\n"
                                 "if w > 1 then\npay a -> b on 2028-01-07 amount EUR 1 * w * w\nend\n"),
        ts::testing::booking_terms()));
    std::size_t divisions = 0;
    for (const auto& block : shared.blocks_)
    {
        divisions += static_cast<std::size_t>(std::ranges::count_if(block.code_,
            [](const ex::instruction& x) { return x.op_ == ts::ir::operation::divide; }));
    }
    require(divisions == 1, "shared let computed once");

    // A long unshared chain is split, so nothing recurses deeply.
    std::string sum = "observe(x, 2028-01-05)";
    for (int i = 0; i < 100; ++i)
    {
        sum += " + 1";
    }
    const auto deep = ex::prepare(
        ts::bind(ts::testing::snippet("pay a -> b on 2028-01-07 amount EUR 1 * (" + sum + ")\n"),
            ts::testing::booking_terms()));
    require(deep.blocks_.size() == 2, "long chain is split");

    auto broken = [&](const std::function<void(ex::executable&)>& damage, const std::string& why)
    {
        auto copy = shared;
        damage(copy);
        rejects([&] { ex::validate(copy); }, why);
        rejects([&] { ex::emit_cpp(copy); }, why);
    };
    broken([](auto& x) { x.blocks_.back().code_.back().dst_ = 100000; }, "executable IR");
    broken([](auto& x) { x.blocks_.back().code_.clear(); }, "does not write");
    broken([](auto& x) { x.outputs_[0].amount_ = 100000; }, "output");
    broken([](auto& x) { x.blocks_.erase(x.blocks_.begin()); }, "executable IR");
    rejects([&] { ex::make_batch(shared, std::size_t{1} << 40U); }, "too large");
    ex::workspace space;
    rejects(
        [&]
        {
            ex::run(shared, ex::path_batch{}, space);
            ex::run(shared, {1, {}, {}}, space);
        },
        "does not match");
}
}  // namespace

int main()
{
    try
    {
        structure();
        statuses_and_lazy_branches();
        quanto_barrier();
        reuse_and_threads();
        products_agree();
        std::cout << "Kernel checks passed\n";
        return 0;
    }
    catch (const std::exception& e)
    {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
