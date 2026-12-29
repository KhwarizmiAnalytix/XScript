// SPDX-FileCopyrightText: Copyright (c) 2026 XSigma

// Analytical, quadrature and Monte Carlo prices of the same contracts, the
// planner, and a provider and models written against the public headers only.

#include "TestSupport.h"
#include "xscript/black_scholes.h"
#ifdef XSCRIPT_TEST_COMPILER
#include "xscript/compiler.h"
#endif

#include <cmath>
#include <exception>
#include <fstream>
#include <iterator>
#include <memory>
#include <numbers>

namespace ts = xscript;
namespace px = xscript::pricing;
using ts::testing::on;
using ts::testing::rejects;
using ts::testing::require;

namespace
{
using method = px::pricing_method;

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

// The specification's case: S0 = K = 100, r 2%, q 1%, volatility 20%, one year.
px::black_scholes_inputs market_inputs()
{
    return {"SX5E", "EUR", 100, 0.02, 0.01, 0.20, on("2027-01-05")};
}

ts::terms option_terms()
{
    return {{"seller", "A"},
        {"buyer", "B"},
        {"underlying", "SX5E"},
        {"strike", "EUR 100"},
        {"expiry", "2028-01-05"},
        {"settlement", "2028-01-05"}};
}

ts::contract option(const std::string& name)
{
    auto terms = option_terms();
    if (name == "Digital")
    {
        terms.emplace("payout", "EUR 10");
    }
    else
    {
        terms.emplace("units", "1");
    }
    return ts::bind(example(name), terms);
}

px::planner all_providers()
{
    px::planner       result;
    px::kernel_source native;
#ifdef XSCRIPT_TEST_COMPILER
    static ts::exec::compiler compiler({XSCRIPT_TEST_COMPILER, XSCRIPT_TEST_INCLUDE});
    static std::vector<std::shared_ptr<const ts::exec::compiled_kernel>> loaded;
    native = [](const ts::exec::executable& program)
    {
        loaded.push_back(compiler.compile(program));
        return loaded.back()->entry();
    };
#endif
    result.add(px::monte_carlo_provider(native));
    result.add(px::quadrature_provider());
    result.add(px::closed_form_provider());
    return result;
}

double value(const px::pricing_result& result)
{
    return result.values_.at("EUR");
}

px::pricing_options with(method choice)
{
    px::pricing_options result;
    result.method_  = choice;
    result.samples_ = 200000;
    return result;
}

// The three methods agree with each other and with `expected`.
void agree(const std::string& name, const ts::contract& trade, double expected)
{
    const auto              planner = all_providers();
    const px::black_scholes market(market_inputs());
    const auto              exact = planner.price(trade, market, with(method::closed_form));
    // A digital jumps, so it needs a looser target or an accepted approximation.
    auto loose                 = with(method::semi_analytical);
    loose.allow_approximation_ = true;
    const auto integral        = planner.price(trade, market, loose);
    const auto sampled         = planner.price(trade, market, with(method::monte_carlo));
    require(std::abs(value(exact) - expected) < 1e-8,
        name + " closed form " + std::to_string(value(exact)));
    // A jump limits quadrature to first order.
    require(std::abs(value(integral) - expected) < (integral.converged_ ? 1e-6 : 1e-3),
        name + " quadrature " + std::to_string(value(integral)));
    require(std::abs(value(sampled) - expected) < 4 * sampled.errors_.at("EUR") &&
                sampled.errors_.at("EUR") > 0,
        name + " Monte Carlo " + std::to_string(value(sampled)));
}

// ---------------------------------------------------------------- R1
void european_options()
{
    // Black-Scholes, computed here independently of the provider.
    const double d1   = (0.02 - 0.01 + 0.02) / 0.2;
    const double d2   = d1 - 0.2;
    auto         cdf  = [](double x) { return 0.5 * std::erfc(-x / std::numbers::sqrt2); };
    const double call = 100 * std::exp(-0.01) * cdf(d1) - 100 * std::exp(-0.02) * cdf(d2);
    require(std::abs(call - 8.34940577) < 1e-8, "specification reference");
    const double put = call - 100 * std::exp(-0.01) + 100 * std::exp(-0.02);

    agree("call", option("VanillaCall"), call);
    agree("put", option("VanillaPut"), put);
    agree("digital", option("Digital"), 10 * std::exp(-0.02) * cdf(d2));

    // A call spread is the difference of two calls, paid as one amount.
    const auto   spread = ts::bind(ts::parse(R"(language 2
trade Spread(seller: Party, buyer: Party, underlying: Equity<EUR>) {
    let s = observe(underlying, 2028-01-05)
    pay seller -> buyer on 2028-01-05
        amount 1 * clamp(s - EUR 100, EUR 0, EUR 10)
})"),
          {{"seller", "A"}, {"buyer", "B"}, {"underlying", "SX5E"}});
    const double k2     = (std::log(100.0 / 110) + 0.01 - 0.02) / 0.2;
    const double upper  = 100 * std::exp(-0.01) * cdf(k2 + 0.2) - 110 * std::exp(-0.02) * cdf(k2);
    agree("spread", spread, call - upper);
}

void selection_and_provenance()
{
    const auto              planner = all_providers();
    const px::black_scholes market(market_inputs());
    const auto              trade  = option("VanillaCall");
    const auto              result = planner.price(trade, market);
    require(result.method_ == method::closed_form && result.provider_ == "lognormal-closed-form" &&
                result.model_id_ == "black-scholes-flat" && result.model_version_ == "1" &&
                result.valuation_date_ == on("2027-01-05") && !result.notes_.empty(),
        "automatic choice is reported");
    const auto candidates = planner.inspect(trade, market);
    require(candidates.size() == 3 && candidates[0].method_ == method::closed_form &&
                candidates[1].method_ == method::semi_analytical &&
                candidates[2].method_ == method::monte_carlo && candidates[2].eligible(),
        "deterministic order");

    // The same seed gives the same number.
    const auto first = planner.price(trade, market, with(method::monte_carlo));
    require(value(first) == value(planner.price(trade, market, with(method::monte_carlo))),
        "reproducible");

    // Without volatility, or at expiry, the payoff is evaluated directly.
    auto inputs        = market_inputs();
    inputs.volatility_ = 0;
    const auto still   = planner.price(trade, px::black_scholes(inputs));
    require(std::abs(value(still) - std::exp(-0.02) * (100 * std::exp(0.01) - 100)) < 1e-12,
        "no volatility");
    inputs                 = market_inputs();
    inputs.spot_           = 107;
    inputs.valuation_date_ = on("2028-01-05");
    require(value(planner.price(trade, px::black_scholes(inputs))) == 7, "at expiry");

    // Once the fixing is history, the value is the discounted payment.
    auto terms          = option_terms();
    terms["units"]      = "1";
    terms["settlement"] = "2028-01-07";
    const auto fixed    = ts::advance(ts::bind(example("VanillaCall"), terms),
        on("2028-01-05"),
           {{{"equity:EUR:SX5E", on("2028-01-05")}, 112}})
                           .remaining_;
    require(std::abs(value(planner.price(fixed, px::black_scholes(inputs))) -
                     12 * std::exp(-0.02 * 2 / 365)) < 1e-12,
        "known fixing");
}

// Two dates on one path: the growth between them does not depend on the first.
void simulated_paths()
{
    const auto trade = ts::bind(ts::parse(R"(language 2
trade Growth(seller: Party, buyer: Party, underlying: Equity<EUR>) {
    let first = observe(underlying, 2027-07-05)
    let second = observe(underlying, 2028-01-05)
    pay seller -> buyer on 2028-01-05 amount EUR 100 * (second / first)
})"),
        {{"seller", "A"}, {"buyer", "B"}, {"underlying", "SX5E"}});
    const auto result =
        all_providers().price(trade, px::black_scholes(market_inputs()), with(method::monte_carlo));
    const double half = 184.0 / 365;
    require(std::abs(value(result) - 100 * std::exp(-0.02) * std::exp(0.01 * half)) <
                4 * result.errors_.at("EUR"),
        "one path across dates");
    // Independent draws per date would give about twice this dispersion.
    require(result.errors_.at("EUR") < 0.04, "increments are independent");
}

void refusals()
{
    const auto              planner = all_providers();
    const px::black_scholes market(market_inputs());
    const auto              trade = option("VanillaCall");

    auto refused = [&](const ts::contract& contract,
                       const px::model&    with_model,
                       px::pricing_options options,
                       const std::string&  why)
    { rejects([&] { planner.price(contract, with_model, options); }, why); };

    auto other          = option_terms();
    other["units"]      = "1";
    other["underlying"] = "DAX";
    refused(ts::bind(example("VanillaCall"), other), market, {}, "does not cover equity:EUR:DAX");

    auto dollars      = market_inputs();
    dollars.currency_ = "USD";
    refused(trade, px::black_scholes(dollars), {}, "cannot discount EUR");

    auto late            = market_inputs();
    late.valuation_date_ = on("2028-01-06");
    refused(trade, px::black_scholes(late), {}, "missing historical fixing");

    px::pricing_options gpu;
    gpu.method_  = method::monte_carlo;
    gpu.backend_ = px::compute_backend::cuda;
    refused(trade, market, gpu, "no GPU backend");
    refused(trade, market, with(method::pde), "none has the requested method");
    auto few     = with(method::monte_carlo);
    few.samples_ = 1;
    refused(trade, market, few, "samples");

    // Non-linear payoffs have no closed form, and quadrature takes over.
    const auto squared = ts::bind(ts::parse(R"(language 2
trade Power(seller: Party, buyer: Party, underlying: Equity<EUR>) {
    let level = observe(underlying, 2028-01-05) / EUR 100
    pay seller -> buyer on 2028-01-05 amount EUR 100 * pow(level, 2)
})"),
        {{"seller", "A"}, {"buyer", "B"}, {"underlying", "SX5E"}});
    const auto chosen  = planner.price(squared, market);
    require(chosen.method_ == method::semi_analytical &&
                std::abs(value(chosen) - 100 * std::exp(-0.02) * std::exp(2 * 0.01 + 0.04)) < 1e-6,
        "quadrature fallback is reported");
    require(chosen.notes_.front().find("closed-form") != std::string::npos, "why not closed form");

    const auto note = ts::bind(example("TwoDateNote"),
        {{"issuer", "A"}, {"holder", "B"}, {"initial", "100"}, {"index", "SX5E"}});
    refused(note, market, {}, "does not cover SX5E");

    px::planner twice;
    twice.add(px::closed_form_provider());
    rejects([&] { twice.add(px::closed_form_provider()); }, "already registered");
    rejects([] { px::black_scholes({"X", "EUR", -1, 0, 0, 0.1, {}}); }, "positive spot");
}

// ---------------------------------------------------------------- third party

// A model that replays one history, with a flat discount rate. It stands in for
// a joint model, so that path products can be priced with no assumption about
// dynamics, correlation or measure.
class replay final : public px::path_model
{
public:
    replay(ts::fixings history, ts::day today) : history_(std::move(history)), today_(today) {}
    std::string           id() const override { return "replay-fixture"; }
    std::string           version() const override { return "1"; }
    ts::day               valuation_date() const override { return today_; }
    std::optional<double> discount(std::string_view, ts::day date) const override
    {
        return std::exp(-0.03 * static_cast<double>((date - today_).count()) / 365);
    }
    std::vector<std::string> unsupported(std::span<const ts::ir::slot>) const override
    {
        return {};
    }
    void simulate(std::span<const ts::ir::slot> slots,
        std::uint64_t,
        std::uint64_t,
        ts::exec::path_batch& batch) const override
    {
        for (std::size_t slot = 0; slot < slots.size(); ++slot)
        {
            if (slots[slot].known_)
            {
                continue;
            }
            for (std::size_t p = 0; p < batch.paths_; ++p)
            {
                batch.set(slot, p, history_.at(slots[slot].key()));
            }
        }
    }

private:
    ts::fixings history_;
    ts::day     today_;
};

// A provider XScript knows nothing about.
class undiscounted final : public px::provider
{
public:
    std::string              name() const override { return "undiscounted-fixed"; }
    px::pricing_method       method() const override { return px::pricing_method::closed_form; }
    std::vector<std::string> unsupported(const px::problem& request) const override
    {
        return request.contract_.slots_.empty() ? std::vector<std::string>{}
                                                : std::vector<std::string>{"has observations"};
    }
    px::pricing_result price(const px::problem& request) const override
    {
        px::pricing_result result;
        for (const auto& rule : request.contract_.payments_)
        {
            result.values_[rule.payment_.currency_] +=
                request.contract_.nodes_[rule.amount_].value_;
        }
        return result;
    }
};

void third_party()
{
    px::planner planner;
    planner.add(std::make_shared<undiscounted>());
    const auto   fixed = ts::bind(example("FixedPayment"), {{"bank", "A"}, {"client", "B"}});
    const replay flat({}, on("2027-01-05"));
    require(value(planner.price(fixed, flat)) == 1000, "external provider");
}

// R2 to R6 priced pathwise: the value is the discounted cash flows of the path.
void path_products()
{
    const ts::terms dated{{"start", "2028-01-05"}, {"maturity", "2029-01-05"}};
    auto            join = [](ts::terms a, const ts::terms& b)
    {
        a.insert(b.begin(), b.end());
        return a;
    };
    const ts::terms                                      note{{"issuer", "A"}, {"holder", "B"}};
    const std::vector<std::pair<std::string, ts::terms>> products{
        {"WorstOfNote",
            join(join(note, dated),
                {{"first", "SX5E"},
                    {"second", "DAX"},
                    {"notional", "EUR 1000000"},
                    {"coupon", "0.02"},
                    {"settlement", "TARGET"}})},
        {"FxTarf",
            {{"bank", "A"},
                {"client", "B"},
                {"fx", "WMR"},
                {"strike", "1.05"},
                {"notional", "EUR 100000"},
                {"target", "USD 12000"}}},
        {"RangeAccrual",
            join(note,
                {{"long", "EURCMS"},
                    {"short", "EURCMS"},
                    {"notional", "EUR 1000000"},
                    {"coupon", "0.04"},
                    {"lower", "-0.01"},
                    {"upper", "0.01"},
                    {"start", "2028-01-05"},
                    {"maturity", "2028-07-05"},
                    {"calendar", "TARGET"}})},
        {"QuantoBarrier",
            {{"seller", "A"},
                {"buyer", "B"},
                {"underlying", "SPX"},
                {"notional", "EUR 1000000"},
                {"strike", "0.9"},
                {"barrier", "0.6"},
                {"start", "2028-01-05"},
                {"expiry", "2028-07-05"},
                {"calendar", "TARGET"}}},
        {"HybridAutocallable",
            join(join(note, dated),
                {{"eq_eur", "SX5E"},
                    {"eq_usd", "SPX"},
                    {"fx", "WMR"},
                    {"cms10y", "EURCMS"},
                    {"cms2y", "EURCMS"},
                    {"notional", "EUR 1000000"},
                    {"coupon", "0.02"},
                    {"observation", "TARGET"},
                    {"settlement", "TARGET"}})}};

    const auto planner = all_providers();
    for (const auto& [name, terms] : products)
    {
        const auto trade = ts::bind(example(name), terms, calendar());
        // A gently rising market: distinct, admissible values on each date.
        ts::fixings history;
        for (const auto& slot : ts::ir::inspect(trade).slots_)
        {
            const double t = static_cast<double>((slot.fixing_ - on("2028-01-05")).count()) / 365;
            const auto   kind = slot.observable_.kind_;
            history.emplace(slot.key(),
                kind == ts::ir::observable_kind::cms
                    ? (slot.observable_.tenor_ == "10Y" ? 0.03 : 0.025)
                : kind == ts::ir::observable_kind::fx ? 1.1 + 0.02 * t
                                                      : 100 + 5 * t);
        }
        const replay market(history, on("2027-01-05"));
        const auto   flows = ts::evaluate(trade, history);
        require(!flows.empty(), name + " pays");
        const std::string side = name == "FxTarf" ? "B" : flows.front().payment_.receiver_;
        std::map<std::string, double> expected;
        for (const auto& flow : flows)
        {
            expected[flow.payment_.currency_] +=
                (flow.payment_.receiver_ == side ? 1 : -1) * flow.amount_ *
                market.discount(flow.payment_.currency_, flow.payment_.date_).value_or(0);
        }
        auto options         = with(method::monte_carlo);
        options.samples_     = 10;
        options.perspective_ = side;
        const auto result    = planner.price(trade, market, options);
        for (const auto& [currency, pv] : expected)
        {
            require(std::abs(result.values_.at(currency) - pv) <= 1e-9 * std::abs(pv),
                name + " present value");
            require(result.errors_.at(currency) == 0, name + " no dispersion");
        }
        // Only path pricing applies to them.
        auto exact         = with(method::closed_form);
        exact.perspective_ = side;
        rejects([&] { planner.price(trade, market, exact); }, "state or events");
        // A single-equity model refuses them.
        rejects([&] { planner.price(trade, px::black_scholes(market_inputs()), options); },
            name == "FxTarf" ? "cannot discount USD" : "cover");
    }
}
}  // namespace

int main()
{
    try
    {
        european_options();
        selection_and_provenance();
        simulated_paths();
        refusals();
        third_party();
        path_products();
        std::cout << "Pricing checks passed\n";
        return 0;
    }
    catch (const std::exception& e)
    {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
