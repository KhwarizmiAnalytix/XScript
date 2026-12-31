// SPDX-FileCopyrightText: Copyright (c) 2026 XSigma

#include "TestSupport.h"
#include "xscript/record.h"
#include "xscript/risk.h"

#include <cmath>
#include <limits>
#include <numbers>

namespace
{
namespace xs = xscript;
namespace px = xs::pricing;
using namespace xs::testing;
using method  = px::pricing_method;
using backend = px::compute_backend;

px::planner providers()
{
    px::planner result;
    for (const auto& item : {px::closed_form_provider(),
             px::quadrature_provider(),
             px::pde_provider(),
             px::lattice_provider(),
             px::monte_carlo_provider(),
             px::regression_provider()})
    {
        result.add(item);
    }
    return result;
}

struct scenario
{
    const xs::day     today  = on("2027-01-05");
    const xs::day     expiry = on("2028-01-05");
    const xs::terms   parties{{"a", "A"}, {"b", "B"}, {"x", "X"}};
    const xs::fixings fixing{{{"equity:EUR:X", expiry}, 110}};
    const std::string header = "language 2 trade T(a: Party,b: Party,x: Equity<EUR>){\n";

    xs::contract trade(const std::string& body) const
    {
        return xs::bind(xs::parse(header + body + "\n}"), parties);
    }
    const xs::contract call =
        trade("pay a -> b on 2028-01-05 amount max(observe(x,2028-01-05) - EUR 100,EUR 0)");
    const px::planner              planner = providers();
    const px::black_scholes_inputs base{"X", "EUR", 100, 0, 0, .2, today};
};

const scenario& inputs()
{
    static const scenario value{};
    return value;
}

double price(const xs::contract&    contract,
    method                          how,
    const px::black_scholes_inputs& m    = inputs().base,
    const std::string&              side = {})
{
    px::pricing_options options;
    options.method_      = how;
    options.samples_     = 10000;
    options.perspective_ = side;
    return inputs().planner.price(contract, px::black_scholes(m), options).values_.at("EUR");
}
void near(double actual, double expected, double tolerance = 1e-8)
{
    require(std::abs(actual - expected) <= tolerance,
        std::to_string(actual) + " vs " + std::to_string(expected));
}

void shared_choice()
{
    auto both = inputs().trade(R"(on 2028-01-05 {
        if exercise(b) then pay a -> b on event_date amount EUR 100 end
    }
    on 2028-01-05 {
        if not exercise(b) then pay a -> b on event_date amount EUR 100 end
    })");
    for (double flag : {0., 1.})
    {
        auto due = xs::evaluate(both, {{{"exercise:B", inputs().expiry}, flag}});
        require(due.size() == 1 && due.front().amount_ == 100, "one payment per decision");
    }
    for (auto how : {method::automatic, method::lattice})
    {
        for (auto side : {"A", "B"})
        {
            near(price(both, how, inputs().base, side), side[0] == 'A' ? -100 : 100);
        }
    }
}
void mixed_cash()
{
    const std::string leg  = "pay a -> b on 2028-01-05 amount observe(x,2028-01-05)\n";
    const std::string cash = "pay a -> b on 2028-01-07 amount EUR 10\n";
    auto              m    = inputs().base;
    m.rate_                = .05;
    for (auto how : {method::pde, method::lattice})
    {
        for (auto side : {"A", "B"})
        {
            double pv = price(inputs().trade(leg), how, m, side);
            for (const auto& body : {cash + leg, leg + cash})
            {
                near(price(inputs().trade(body), how, m, side) - pv,
                    (side[0] == 'A' ? -10 : 10) * std::exp(-.05 * 367 / 365));
            }
        }
    }
}
void fixed_event()
{
    auto m     = inputs().base;
    auto fixed = inputs().trade("on 2028-01-05 { pay a -> b on event_date amount EUR 100 }");
    for (double rate : {-.02, .05})
    {
        m.rate_ = rate;
        for (auto how : {method::automatic, method::pde, method::lattice})
        {
            near(price(fixed, how, m), 100 * std::exp(-rate));
        }
    }
}
void deterministic()
{
    auto m        = inputs().base;
    m.volatility_ = 0;
    for (double rate : {-.02, .05})
    {
        m.rate_ = rate;
        for (auto how : {method::pde, method::lattice})
        {
            near(price(inputs().call, how, m), std::max(0., 100 * (1 - std::exp(-rate))));
        }
    }
}
void narrow()
{
    auto cdf = [](double k)
    { return .5 * std::erfc(-((std::log(k / 100) - .06) / .2) / std::numbers::sqrt2); };
    for (auto [lo, hi] : {std::pair{100.05, 100.15}, std::pair{97.123, 97.124}})
    {
        auto range = inputs().trade(
            "let s = observe(x,2028-01-05)\nif s > EUR " + std::to_string(lo) + " and s < EUR " +
            std::to_string(hi) +
            " then pay a -> b on 2028-01-05 amount EUR 1000 * (s / EUR 100) * (s / EUR 100) end");
        for (auto how : {method::automatic, method::semi_analytical})
        {
            near(price(range, how), 1000 * std::exp(.04) * (cdf(hi) - cdf(lo)));
        }
    }
}
void cancellation()
{
    auto cancel = inputs().trade(R"(on 2027-07-05 { if exercise(a) then terminate end }
        on 2028-01-05 { pay a -> b on event_date amount observe(x) })");
    for (auto how : {method::pde, method::lattice, method::monte_carlo})
    {
        for (auto side : {"A", "B"})
        {
            near(price(cancel, how, inputs().base, side), 0);
        }
    }
}
void publication()
{
    auto both     = inputs().trade(R"(pay a -> b on 2028-01-07 amount observe(x,2028-01-05)
        pay a -> b on 2028-01-07 amount observe(x,2028-01-05,2028-01-06))");
    auto residual = xs::advance(both, inputs().expiry, inputs().fixing).remaining_;
    auto rows     = xs::requirements(residual);
    require(rows[0].known_amount_ == 110 && !rows[1].known_amount_, "publication gate");
    auto                program = xs::exec::prepare(residual);
    xs::exec::workspace w;
    xs::exec::run(program, xs::exec::make_batch(program, 1), w);
    require(w.results_.status_[0].code_ == xs::kernel::status_code::ok &&
                w.results_.amounts_ == std::vector<double>{110, 110},
        "one shared fixing");
    auto m            = inputs().base;
    m.valuation_date_ = inputs().expiry;
    for (auto how : {method::automatic, method::monte_carlo})
    {
        near(price(residual, how, m), 220);
    }
}
void cutoff()
{
    auto residual =
        xs::advance(inputs().trade("pay a -> b on 2028-01-07 amount observe(x,2028-01-05)"),
            inputs().expiry,
            inputs().fixing)
            .remaining_;
    rejects([&] { px::black_scholes_adjoint(residual, inputs().base); }, "advanced past");
}
void vega()
{
    auto m = inputs().base;
    for (double v : {0., .0005, .000999, .001, .001001})
    {
        m.volatility_ = v;
        near(px::black_scholes_risk(inputs().planner, inputs().call, m).vega_,
            100 * std::exp(-v * v / 8) / std::sqrt(2 * std::numbers::pi),
            2e-6);
    }
}
void replay()
{
    auto r = xs::book("state",
        inputs().header + R"(state last: Money<EUR> = EUR 0
        on 2028-01-05 { last = observe(x)
        pay a -> b on 2028-01-07 amount EUR 1 } })",
        inputs().parties);
    xs::advance(r, inputs().expiry, inputs().fixing);
    auto restored = xs::load(xs::save(r));
    require(restored.history_ == inputs().fixing, "state-only fixing retained");
    bool seen = false;
    for (const auto& item : xs::states(xs::open(restored)))
    {
        if (item.name_ == "last")
        {
            seen = item.value_ == 110;
        }
    }
    require(seen, "state retained");
    rejects([&]
        { xs::advance(restored, inputs().expiry, {{{"equity:EUR:X", inputs().expiry}, 111}}); },
        "conflict");
    require(xs::advance(restored, on("2028-01-07"), {}).size() == 1 &&
                xs::advance(restored, on("2028-01-07"), {}).empty(),
        "one emission");
}
void reconciliation()
{
    auto       r           = xs::book("identity",
        inputs().header + "pay a -> b on 2028-01-05 amount EUR 100 }",
        inputs().parties);
    const auto original    = xs::advance(r, inputs().expiry, {}).at(0);
    r.terms_["b"]          = "C";
    auto       changed     = xs::book(r.booking_id_, r.source_, r.terms_);
    const auto replacement = xs::advance(changed, inputs().expiry, {}).at(0);
    require(original.payment_.receiver_ != replacement.payment_.receiver_ &&
                r.emitted_ != changed.emitted_,
        "the ledger records who was paid");
    // The terms now name C while the ledger still says B was paid.
    rejects([&] { xs::open(r); }, "does not reproduce");
}
void backends()
{
    for (auto how : {method::automatic, method::closed_form, method::semi_analytical})
    {
        for (auto device : {backend::cuda, backend::hip, backend::cpu})
        {
            px::pricing_options o;
            o.method_  = how;
            o.backend_ = device;
            for (const auto& candidate :
                inputs().planner.inspect(inputs().call, px::black_scholes(inputs().base), o))
            {
                require(!candidate.eligible(), "unavailable backend marked eligible");
            }
            rejects([&]
                { inputs().planner.price(inputs().call, px::black_scholes(inputs().base), o); },
                "no provider");
        }
    }
}
void bounds()
{
    auto batch = xs::exec::make_batch(
        xs::exec::prepare(inputs().trade(
            "pay a -> b on 2028-01-06 amount observe(x,2028-01-05)+observe(x,2028-01-06)")),
        1);
    const auto old = batch;
    rejects([&] { batch.set(0, 1, 77); }, "batch");
    rejects([&] { batch.set(std::numeric_limits<std::size_t>::max(), 0, 1); }, "batch");
    require(batch.values_ == old.values_ && batch.present_ == old.present_, "atomic invalid write");
}
}  // namespace
int main()
{
    int  failures = 0;
    auto check    = [&](const char* name, void (*test)())
    {
        try
        {
            test();
        }
        catch (const std::exception& e)
        {
            std::cerr << name << ": " << e.what() << '\n';
            ++failures;
        }
    };
    check("V1 shared exercise", shared_choice);
    check("V2 mixed cash", mixed_cash);
    check("V3 fixed event", fixed_event);
    check("V4 deterministic carry", deterministic);
    check("V5 narrow range", narrow);
    check("V6 cancellation", cancellation);
    check("V7 shared fixing", publication);
    check("V8 future history", cutoff);
    check("V9 low volatility", vega);
    check("L1 replay", replay);
    check("L2 payment identity", reconciliation);
    check("A1 backend", backends);
    check("A2 coordinates", bounds);
    return failures == 0 ? 0 : 1;
}
