// SPDX-FileCopyrightText: Copyright (c) 2026 XSigma

// The grid solver and exercise: against Black-Scholes, Monte Carlo and a
// binomial tree written here.

#include "TestSupport.h"
#include "xscript/black_scholes.h"

#include <algorithm>
#include <cmath>
#include <exception>
#include <iterator>
#include <numbers>
#include <vector>

namespace ts = xscript;
namespace px = xscript::pricing;
using ts::testing::on;
using ts::testing::rejects;
using ts::testing::require;

namespace
{
using method = px::pricing_method;

px::black_scholes_inputs inputs()
{
    return {"SX5E", "EUR", 100, 0.02, 0.01, 0.20, on("2027-01-05")};
}

px::planner planner()
{
    px::planner result;
    result.add(px::closed_form_provider());
    result.add(px::quadrature_provider());
    result.add(px::pde_provider());
    result.add(px::monte_carlo_provider());
    result.add(px::regression_provider());
    result.add(px::control_variate_provider());
    return result;
}

px::pricing_options with(method choice, std::uint64_t samples = 200000)
{
    px::pricing_options result;
    result.method_  = choice;
    result.samples_ = samples;
    return result;
}

ts::contract trade(const std::string& body, const ts::terms& more = {})
{
    ts::terms terms{{"seller", "A"}, {"buyer", "B"}, {"underlying", "SX5E"}};
    terms.insert(more.begin(), more.end());
    return ts::bind(ts::parse("language 2\ntrade T(seller: Party, buyer: Party, "
                              "underlying: Equity<EUR>) {\n" +
                                  body + "}\n",
                        "backward.trade"),
        terms);
}

double value(const px::pricing_result& result)
{
    return result.values_.at("EUR");
}

// ---------------------------------------------------------------- R1 on a grid
void european()
{
    const px::black_scholes market(inputs());
    const auto              all  = planner();
    const std::string       head = "let s = observe(underlying, 2028-01-05)\n"
                                   "pay seller -> buyer on 2028-01-05 amount ";
    for (const auto& amount : {"max(s - EUR 100, EUR 0)",
             "max(EUR 100 - s, EUR 0)",
             "if s >= EUR 100 then EUR 10 else EUR 0"})
    {
        const auto contract    = trade(head + amount + "\n");
        const auto exact       = all.price(contract, market, with(method::closed_form));
        auto       coarse      = with(method::pde);
        coarse.grid_points_    = 100;
        coarse.steps_per_year_ = 50;
        const auto rough       = all.price(contract, market, coarse);
        const auto fine        = all.price(contract, market, with(method::pde));
        require(std::abs(value(fine) - value(exact)) < 2e-3,
            std::string(amount) + " grid " + std::to_string(value(fine)) + " exact " +
                std::to_string(value(exact)));
        require(
            std::abs(value(fine) - value(exact)) <= std::abs(value(rough) - value(exact)) + 1e-4,
            std::string(amount) + " refinement");
        require(fine.errors_.at("EUR") < 5e-3 && !fine.notes_.empty(), "refinement recorded");
    }
}

// ---------------------------------------------------------------- dated events
// A discrete down-and-out call, and an autocallable with memory: both have a
// finite state, so they solve on a few grids.

// Two quarterly call dates with a memory coupon, paid two weeks late.
const char* const autocall = R"(
    state memory: Integer = 0
    schedule calls = dates(2027-07-05, 2028-01-05)
    on calls {
        let level = observe(underlying) / EUR 100
        memory = memory + 1
        if level >= 0.95 then
            pay seller -> buyer on 2028-01-20 amount EUR 3 * memory
            memory = 0
        end
        if level >= 1 then
            pay seller -> buyer on 2028-01-20 amount EUR 100
            terminate
        end
    }
)";

const char* const knock_out = R"(
    state out: Boolean = false
    schedule monitoring = dates(2027-04-05, 2027-07-05, 2027-10-05, 2028-01-05)
    on monitoring {
        if observe(underlying) <= EUR 90 then
            out = true
        end
    }
    on 2028-01-05 {
        if not out then
            pay seller -> buyer on 2028-01-07 amount max(observe(underlying) - EUR 100, EUR 0)
        end
    }
)";

void paths_against_grid()
{
    const px::black_scholes market(inputs());
    const auto              all = planner();
    for (const auto* body : {autocall, knock_out})
    {
        const auto contract = trade(body);
        const auto grid     = all.price(contract, market, with(method::pde));
        const auto sampled  = all.price(contract, market, with(method::monte_carlo, 400000));
        const auto hybrid   = all.price(contract, market, with(method::hybrid, 100000));
        require(std::abs(value(grid) - value(sampled)) <
                    4 * sampled.errors_.at("EUR") + 2 * grid.errors_.at("EUR") + 1e-3,
            "grid " + std::to_string(value(grid)) + " paths " + std::to_string(value(sampled)));
        require(std::abs(value(hybrid) - value(grid)) <
                    4 * hybrid.errors_.at("EUR") + 2 * grid.errors_.at("EUR") + 1e-3,
            "control variate " + std::to_string(value(hybrid)));
        require(!hybrid.notes_.empty(), "components reported");
    }
}

// ---------------------------------------------------------------- R7
const char* const bermudan = R"(
    schedule rights = dates(2027-04-05, 2027-07-05, 2027-10-05, 2028-01-05)
    on rights {
        if exercise(buyer) then
            pay seller -> buyer on event_date amount max(EUR 100 - observe(underlying), EUR 0)
            terminate
        end
    }
)";

// Cox-Ross-Rubinstein with exercise on the four dates, ten steps a day.
double tree(bool may_wait)
{
    const int           steps  = 3650;
    const double        dt     = 1.0 / steps;
    const double        up     = std::exp(0.2 * std::sqrt(dt));
    const double        p      = (std::exp(0.01 * dt) - 1 / up) / (up - 1 / up);
    const double        df     = std::exp(-0.02 * dt);
    const int           days[] = {90, 181, 273, 365};
    std::vector<double> values(steps + 1, 0.0);
    for (int n = steps; n >= 0; --n)
    {
        const bool date = n % 10 == 0 && std::ranges::find(days, n / 10) != std::end(days);
        for (int i = 0; i <= n; ++i)
        {
            if (n < steps)
            {
                values[i] = df * (p * values[i + 1] + (1 - p) * values[i]);
            }
            if (date && (may_wait || n == steps))
            {
                const double level = 100 * std::pow(up, 2 * i - n);
                values[i]          = std::max(values[i], 100 - level);
            }
        }
    }
    return values[0];
}

void exercise_right()
{
    const px::black_scholes market(inputs());
    const auto              all      = planner();
    const auto              contract = trade(bermudan);
    const double            expected = tree(true);
    require(expected > tree(false) + 0.05, "the right has a value");

    const auto grid = all.price(contract, market, with(method::pde));
    require(grid.perspective_ == "B" && std::abs(value(grid) - expected) < 0.01,
        "grid " + std::to_string(value(grid)) + " tree " + std::to_string(expected));
    const auto sampled = all.price(contract, market, with(method::monte_carlo));
    require(sampled.provider_ == "regression-monte-carlo", "exercise goes to regression");
    // A policy without foresight cannot beat the optimum beyond noise.
    require(value(sampled) < expected + 4 * sampled.errors_.at("EUR") &&
                value(sampled) > expected - 0.08,
        "regression " + std::to_string(value(sampled)) + " tree " + std::to_string(expected));

    // The same right seen by the writer is the negative of the holder's value.
    auto writer         = with(method::pde);
    writer.perspective_ = "A";
    require(
        std::abs(value(all.price(contract, market, writer)) + value(grid)) < 1e-9, "writer's side");

    // An issuer's right to redeem early at par plus 1 caps the note.
    const char*  callable      = R"(
    on 2027-07-05 {
        if exercise(seller) then
            pay seller -> buyer on event_date amount EUR 101
            terminate
        end
    }
    on 2028-01-05 {
        pay seller -> buyer on event_date amount observe(underlying)
        terminate
    }
)";
    const auto   note          = trade(callable);
    const auto   solve         = all.price(note, market, with(method::pde));
    const auto   paths         = all.price(note, market, with(method::monte_carlo));
    const double forward_value = 100 * std::exp(-0.01);
    require(value(solve) < forward_value - 0.5, "the issuer takes value");
    require(value(paths) > value(solve) - 4 * paths.errors_.at("EUR") &&
                value(paths) < value(solve) + 0.1,
        "issuer: paths " + std::to_string(value(paths)) + " grid " + std::to_string(value(solve)));
}

// Past decisions are history, like fixings.
void exercise_lifecycle()
{
    const auto           contract = trade(bermudan);
    const ts::fixing_key first{"exercise:B", on("2027-04-05")};
    const ts::fixing_key second{"exercise:B", on("2027-07-05")};
    const ts::fixing_key level{"equity:EUR:SX5E", on("2027-07-05")};

    auto waiting = ts::advance(contract, on("2027-04-05"), {});
    require(waiting.due_.empty() && !waiting.missing_.empty() && waiting.missing_[0] == first,
        "a decision is awaited like a fixing");
    auto done = ts::advance(contract, on("2027-07-05"), {{first, 0}, {second, 1}, {level, 90}});
    require(done.due_.size() == 1 && done.due_[0].amount_ == 10 && done.remaining_.empty(),
        "exercised");
    rejects([&] { ts::advance(contract, on("2027-04-05"), {{first, 0.5}}); }, "must be 0 or 1");

    const auto held          = ts::advance(contract, on("2027-04-05"), {{first, 0}}).remaining_;
    auto       market_inputs = inputs();
    market_inputs.valuation_date_ = on("2027-04-05");
    const auto after = planner().price(held, px::black_scholes(market_inputs), with(method::pde));
    require(value(after) > 0 && value(after) < 12, "value of the remaining rights");
}

void refusals()
{
    const px::black_scholes market(inputs());
    const auto              all     = planner();
    auto                    refused = [&](const ts::contract&        contract,
                       const px::pricing_options& options,
                       const std::string&         why)
    { rejects([&] { all.price(contract, market, options); }, why); };

    refused(trade(bermudan), with(method::closed_form), "state or events");
    // A level fixed in the future and used later is a second state dimension.
    refused(trade(R"(
    let first = observe(underlying, 2027-07-05)
    pay seller -> buyer on 2028-01-05
        amount max(observe(underlying, 2028-01-05) - first, EUR 0)
)"),
        with(method::pde),
        "path dependence");
    refused(trade(R"(
    state total: Money<EUR> = EUR 0
    on 2028-01-05 {
        total = total + observe(underlying)
        pay seller -> buyer on event_date amount total
    }
)"),
        with(method::pde),
        "continuous");
}
}  // namespace

int main()
{
    try
    {
        european();
        paths_against_grid();
        exercise_right();
        exercise_lifecycle();
        refusals();
        std::cout << "Backward pricing checks passed\n";
        return 0;
    }
    catch (const std::exception& e)
    {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
