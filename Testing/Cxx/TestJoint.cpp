// SPDX-FileCopyrightText: Copyright (c) 2026 XSigma

// The joint model against formulas computed here, the lattice against the
// closed form and the grid, and adjoint sensitivities against the formula.

#include "TestSupport.h"
#include "xscript/joint.h"
#include "xscript/risk.h"

#include <cmath>
#include <exception>
#include <fstream>
#include <iterator>
#include <numbers>

namespace ts = xscript;
namespace px = xscript::pricing;
using ts::testing::on;
using ts::testing::rejects;
using ts::testing::require;

namespace
{
double cdf(double x)
{
    return 0.5 * std::erfc(-x / std::numbers::sqrt2);
}

double years(const char* from, const char* to)
{
    return static_cast<double>((on(to) - on(from)).count()) / 365.0;
}

ts::contract bound(const std::string& source, const ts::terms& inputs)
{
    return ts::bind(ts::parse(source), inputs);
}

px::planner planner()
{
    px::planner result;
    result.add(px::closed_form_provider());
    result.add(px::quadrature_provider());
    result.add(px::pde_provider());
    result.add(px::lattice_provider());
    result.add(px::monte_carlo_provider());
    return result;
}

px::pricing_result by(const ts::contract& trade,
    const px::model&                      model,
    px::pricing_method                    method,
    std::uint64_t                         samples = 200000)
{
    px::pricing_options options;
    options.method_  = method;
    options.samples_ = samples;
    return planner().price(trade, model, options);
}

// EUR reporting. SPX is quoted in USD and X is EUR per USD.
px::joint_inputs market()
{
    px::joint_inputs result;
    result.reporting_  = "EUR";
    result.currencies_ = {{"EUR", 0.02}, {"USD", 0.04, 0.90, 0.10}};
    result.equities_   = {{"SX5E", "EUR", 100, 0.01, 0.20}, {"SPX", "USD", 100, 0.015, 0.18}};
    result.rates_ = {{"cms:EUR:10Y:L", 0.028, 0.0, 0.006}, {"cms:EUR:2Y:S", 0.022, 0.0, 0.007}};
    result.correlations_ = {
        {{"USD", "equity:USD:SPX"}, 0.4}, {{"equity:EUR:SX5E", "equity:USD:SPX"}, 0.6}};
    result.valuation_date_ = on("2027-01-05");
    return result;
}

ts::terms parties()
{
    return {{"seller", "A"}, {"buyer", "B"}, {"underlying", "SPX"}};
}

void quanto_and_fx()
{
    const px::joint_model model(market());
    const double          t = years("2027-01-05", "2028-01-05");

    // Quanto call: the USD level paid one for one in EUR.
    const auto quanto = bound(
        "language 2 trade Q(seller: Party, buyer: Party, underlying: Equity<USD>) { pay seller "
        "-> buyer on 2028-01-05 amount EUR 1000000 * max(observe(underlying, 2028-01-05) / "
        "observe(underlying, 2027-01-05) - 1, 0) }",
        parties());
    const auto advanced =
        ts::advance(quanto, on("2027-01-05"), {{{"equity:USD:SPX", on("2027-01-05")}, 100}})
            .remaining_;
    const double drift   = 0.04 - 0.015 - 0.4 * 0.18 * 0.10;
    const double forward = std::exp(drift * t);
    const double sd      = 0.18 * std::sqrt(t);
    const double d1      = std::log(forward) / sd + 0.5 * sd;
    const double price   = 1e6 * std::exp(-0.02 * t) * (forward * cdf(d1) - cdf(d1 - sd));
    const auto   paths   = by(advanced, model, px::pricing_method::monte_carlo);
    require(std::abs(paths.values_.at("EUR") - price) < 4 * paths.errors_.at("EUR"), "quanto");

    // An FX call in the quote currency is Garman-Kohlhagen.
    auto usd          = market();
    usd.reporting_    = "USD";
    usd.currencies_   = {{"USD", 0.04}, {"EUR", 0.02, 1 / 0.90, 0.10}};
    usd.equities_     = {};
    usd.correlations_ = {};
    const auto fx     = bound(
        "language 2 trade F(seller: Party, buyer: Party, fx: FxPair<EUR, USD>) { pay seller -> "
            "buyer on 2028-01-05 amount max(convert(EUR 1000, observe(fx, 2028-01-05)) - USD 1100, "
            "USD 0) }",
        {{"seller", "A"}, {"buyer", "B"}, {"fx", "EURUSD"}});
    const double          spot  = 1 / 0.90;
    const double          f     = spot * std::exp((0.04 - 0.02) * t);
    const double          v     = 0.10 * std::sqrt(t);
    const double          k1    = std::log(f / 1.10) / v + 0.5 * v;
    const double          value = 1000 * std::exp(-0.04 * t) * (f * cdf(k1) - 1.10 * cdf(k1 - v));
    const px::joint_model dollars(usd);
    const auto            law =
        dollars.distribution(ts::ir::inspect(fx).slots_[0].observable_, on("2028-01-05"));
    require(law && std::abs(law->forward_ - f) < 1e-12 && std::abs(law->deviation_ - v) < 1e-12,
        "fx law");
    const auto simulated = by(fx, dollars, px::pricing_method::monte_carlo);
    require(std::abs(simulated.values_.at("USD") - value) < 4 * simulated.errors_.at("USD"), "fx");
}

// R8: the equity, FX and CMS coupon with independent factors, where the value
// factorises into probabilities that can be written down.
void hybrid_reference()
{
    auto inputs          = market();
    inputs.reporting_    = "USD";
    inputs.currencies_   = {{"USD", 0.04}, {"EUR", 0.02, 1.10, 0.10}};
    inputs.correlations_ = {};
    const px::joint_model model(inputs);

    std::ifstream     file("Examples/HybridCoupon.trade");
    const std::string source(std::istreambuf_iterator<char>{file}, {});
    const ts::terms   terms{{"issuer", "A"},
          {"holder", "B"},
          {"eq_eur", "SX5E"},
          {"eq_usd", "SPX"},
          {"fx", "F"},
          {"long_tenor", "10Y"},
          {"cms_long", "L"},
          {"cms_short", "S"},
          {"notional", "EUR 1000000"},
          {"coupon", "0.02"},
          {"start", "2027-01-05"},
          {"observation", "2028-01-05"},
          {"settlement", "2028-01-07"}};
    const auto        trade = ts::advance(bound(source, terms),
        on("2027-01-05"),
               {{{"equity:EUR:SX5E", on("2027-01-05")}, 100},
                   {{"equity:USD:SPX", on("2027-01-05")}, 100},
                   {{"fx:EUR/USD:F", on("2027-01-05")}, 1.10}})
                           .remaining_;

    const double t     = years("2027-01-05", "2028-01-05");
    const auto   above = [&](double drift, double vol, double level)
    { return cdf((std::log(1 / level) + drift * t) / (vol * std::sqrt(t))); };
    const double sx5e = above(0.02 - 0.01 - 0.02, 0.20, 0.80);
    const double spx  = above(0.04 - 0.015 - 0.5 * 0.18 * 0.18, 0.18, 0.80);
    // E[X; X >= 0.9 X0] under lognormal X.
    const double mean = 1.10 * std::exp((0.04 - 0.02) * t);
    const double weighted =
        mean * cdf((std::log(1 / 0.90) + (0.04 - 0.02 + 0.005) * t) / (0.10 * std::sqrt(t)));
    const double spread = cdf(0.006 / (std::sqrt(0.006 * 0.006 + 0.007 * 0.007) * std::sqrt(t)));
    const double price  = 1000000 * 0.02 * weighted * sx5e * spx * spread *
                         std::exp(-0.04 * years("2027-01-05", "2028-01-07"));

    const auto result = by(trade, model, px::pricing_method::monte_carlo, 400000);
    require(std::abs(result.values_.at("USD") - price) < 4 * result.errors_.at("USD"),
        "hybrid reference");
    rejects([&] { by(trade, model, px::pricing_method::closed_form); }, "no provider");
}

// R2 and R6 have market values under the joint model; without volatility they
// are the deterministic path, worked by hand.
void path_products()
{
    auto flat          = market();
    flat.currencies_   = {{"EUR", 0.0}};
    flat.equities_     = {{"SX5E", "EUR", 100, 0, 0}, {"DAX", "EUR", 100, 0, 0}};
    flat.rates_        = {};
    flat.correlations_ = {};

    const ts::testing::weekends calendar;
    std::ifstream               file("Examples/WorstOfNote.trade");
    const std::string           source(std::istreambuf_iterator<char>{file}, {});
    const auto                  note = ts::bind(ts::parse(source),
                         {{"issuer", "A"},
                             {"holder", "B"},
                             {"first", "SX5E"},
                             {"second", "DAX"},
                             {"notional", "EUR 1000000"},
                             {"coupon", "0.02"},
                             {"start", "2028-01-05"},
                             {"maturity", "2029-01-05"},
                             {"settlement", "TARGET"}},
        calendar);
    const auto still = by(note, px::joint_model(flat), px::pricing_method::monte_carlo, 100);
    // Flat levels call at the first date: one coupon and the principal.
    require(std::abs(still.values_.at("EUR") - 1020000) < 1e-6, "deterministic note");

    flat.equities_     = {{"SX5E", "EUR", 100, 0, 0.2}, {"DAX", "EUR", 100, 0, 0.22}};
    flat.correlations_ = {{{"equity:EUR:SX5E", "equity:EUR:DAX"}, 0.7}};
    const auto live    = by(note, px::joint_model(flat), px::pricing_method::monte_carlo, 50000);
    require(live.values_.at("EUR") > 800000 && live.values_.at("EUR") < 1080000 &&
                live.errors_.at("EUR") > 0,
        "note value");

    // Both above their medians with probability 1/4 + asin(rho) / (2 pi).
    const auto both =
        bound("language 2 trade B(seller: Party, buyer: Party, first: Equity<EUR>, second: "
              "Equity<EUR>) { pay seller -> buyer on 2028-01-05 amount if observe(first, "
              "2028-01-05) > EUR 100 * exp(-0.02) and observe(second, 2028-01-05) > EUR 100 * "
              "exp(-0.02) then EUR 100 else EUR 0 }",
            {{"seller", "A"}, {"buyer", "B"}, {"first", "SX5E"}, {"second", "DAX"}});
    flat.equities_        = {{"SX5E", "EUR", 100, 0, 0.2}, {"DAX", "EUR", 100, 0, 0.2}};
    flat.valuation_date_  = on("2027-01-05");
    const double expected = 100 * (0.25 + std::asin(0.7) / (2 * std::numbers::pi));
    const auto   digital  = by(both, px::joint_model(flat), px::pricing_method::monte_carlo);
    require(std::abs(digital.values_.at("EUR") - expected) < 4 * digital.errors_.at("EUR"),
        "correlated pair");
}

// R3 to R6: every acceptance product has a value under one joint model.
void every_product()
{
    const ts::testing::weekends calendar;
    auto                        value =
        [&](const char* path, const ts::terms& inputs, px::joint_inputs setup, const char* side)
    {
        std::ifstream       file(path);
        const std::string   source(std::istreambuf_iterator<char>{file}, {});
        const auto          trade = ts::bind(ts::parse(source), inputs, calendar);
        px::pricing_options options;
        options.method_      = px::pricing_method::monte_carlo;
        options.samples_     = 4000;
        options.perspective_ = side;
        const auto result    = planner().price(trade, px::joint_model(std::move(setup)), options);
        require(result.values_.size() == 1 && std::isfinite(result.values_.begin()->second) &&
                    result.errors_.begin()->second > 0,
            path);
        return result.values_.begin()->second;
    };
    auto dollars          = market();
    dollars.reporting_    = "USD";
    dollars.currencies_   = {{"USD", 0.04}, {"EUR", 0.02, 1.10, 0.10}};
    dollars.equities_     = {};
    dollars.correlations_ = {};
    value("Examples/FxTarf.trade",
        {{"bank", "A"},
            {"client", "B"},
            {"fx", "F"},
            {"strike", "1.10"},
            {"notional", "EUR 1000000"},
            {"target", "USD 50000"}},
        dollars,
        "B");

    const double ranged = value("Examples/RangeAccrual.trade",
        {{"issuer", "A"},
            {"holder", "B"},
            {"long", "L"},
            {"short", "S"},
            {"notional", "EUR 1000000"},
            {"coupon", "0.05"},
            {"lower", "0"},
            {"upper", "0.02"},
            {"start", "2027-01-11"},
            {"maturity", "2028-01-11"},
            {"calendar", "TARGET"}},
        market(),
        "B");
    require(ranged > 0 && ranged < 51000, "range accrual bounded by its coupon");

    const double barrier = value("Examples/QuantoBarrier.trade",
        {{"seller", "A"},
            {"buyer", "B"},
            {"underlying", "SPX"},
            {"notional", "EUR 1000000"},
            {"strike", "1.0"},
            {"barrier", "0.8"},
            {"start", "2027-01-05"},
            {"expiry", "2028-01-05"},
            {"calendar", "TARGET"}},
        market(),
        "B");
    require(barrier > 0 && barrier < 120000, "quanto barrier");

    value("Examples/HybridAutocallable.trade",
        {{"issuer", "A"},
            {"holder", "B"},
            {"eq_eur", "SX5E"},
            {"eq_usd", "SPX"},
            {"fx", "F"},
            {"cms10y", "L"},
            {"cms2y", "S"},
            {"notional", "EUR 1000000"},
            {"coupon", "0.02"},
            {"start", "2027-01-05"},
            {"maturity", "2028-01-05"},
            {"observation", "TARGET"},
            {"settlement", "TARGET"}},
        market(),
        "B");
}

void refusals()
{
    auto bad          = market();
    bad.correlations_ = {{{"equity:EUR:SX5E", "equity:USD:SPX"}, 0.9},
        {{"equity:EUR:SX5E", "USD"}, 0.9},
        {{"equity:USD:SPX", "USD"}, -0.9}};
    rejects([&] { px::joint_model{bad}; }, "positive semidefinite");
    bad               = market();
    bad.correlations_ = {{{"equity:EUR:SX5E", "nothing"}, 0.5}};
    rejects([&] { px::joint_model{bad}; }, "invalid correlation");
    bad            = market();
    bad.reporting_ = "GBP";
    rejects([&] { px::joint_model{bad}; }, "reporting currency");
    const auto dollars = bound(
        "language 2 trade T(seller: Party, buyer: Party, underlying: Equity<USD>) { pay seller "
        "-> buyer on 2028-01-05 amount observe(underlying, 2028-01-05) }",
        parties());
    rejects([&] { by(dollars, px::joint_model(market()), px::pricing_method::monte_carlo); },
        "cannot discount USD");
}

px::black_scholes_inputs flat()
{
    return {"SX5E", "EUR", 100, 0.02, 0.01, 0.20, on("2027-01-05")};
}

ts::contract option(const std::string& amount)
{
    return bound("language 2 trade T(seller: Party, buyer: Party, underlying: Equity<EUR>) { "
                 "pay seller -> buyer on 2028-01-05 amount " +
                     amount + " }",
        {{"seller", "A"}, {"buyer", "B"}, {"underlying", "SX5E"}});
}

void lattice()
{
    const px::black_scholes model(flat());
    for (const char* amount : {"max(observe(underlying, 2028-01-05) - EUR 100, EUR 0)",
             "max(EUR 100 - observe(underlying, 2028-01-05), EUR 0)",
             "if observe(underlying, 2028-01-05) > EUR 100 then EUR 10 else EUR 0"})
    {
        const auto trade = option(amount);
        const auto exact = by(trade, model, px::pricing_method::closed_form).values_.at("EUR");
        const auto tree  = by(trade, model, px::pricing_method::lattice);
        require(tree.provider_ == "trinomial-lattice" &&
                    std::abs(tree.values_.at("EUR") - exact) < 5e-3 * exact,
            std::string("tree: ") + amount);
    }
}

void adjoint()
{
    px::pricing_options options;
    options.samples_ = 400000;
    const auto call  = option("max(observe(underlying, 2028-01-05) - EUR 100, EUR 0)");
    const auto risk  = px::black_scholes_adjoint(call, flat(), options);

    const double t       = years("2027-01-05", "2028-01-05");
    const double sd      = 0.2 * std::sqrt(t);
    const double d1      = (0.01 * t) / sd + 0.5 * sd;
    const double density = std::exp(-0.5 * d1 * d1) / std::sqrt(2 * std::numbers::pi);
    const double carry   = std::exp(-0.01 * t);
    const double delta   = carry * cdf(d1);
    const double vega    = 100 * carry * density * std::sqrt(t);
    const double rho     = 100 * t * std::exp(-0.02 * t) * cdf(d1 - sd);
    require(std::abs(risk.delta_ - delta) < 4 * risk.delta_error_, "adjoint delta");
    require(std::abs(risk.vega_ - vega) < 4 * risk.vega_error_, "adjoint vega");
    require(std::abs(risk.rho_ - rho) < 4 * risk.rho_error_, "adjoint rho");

    // Against bumps of the same paths, through more operators.
    const auto curved = option(
        "clamp(sqrt(observe(underlying, 2028-01-05) / observe(underlying, 2027-07-05)), 0.9, "
        "1.2) * EUR 100");
    const auto base  = px::black_scholes_adjoint(curved, flat(), options);
    const auto moved = [&](double px::black_scholes_inputs::* field, double step)
    {
        auto up = flat();
        up.*field += step;
        auto down = flat();
        down.*field -= step;
        return (px::black_scholes_adjoint(curved, up, options).value_ -
                   px::black_scholes_adjoint(curved, down, options).value_) /
               (2 * step);
    };
    require(std::abs(base.vega_ - moved(&px::black_scholes_inputs::volatility_, 1e-4)) <
                0.02 * std::abs(base.vega_),
        "bumped vega");
    require(std::abs(base.rho_ - moved(&px::black_scholes_inputs::rate_, 1e-4)) <
                0.02 * std::abs(base.rho_),
        "bumped rho");
    require(std::abs(base.delta_) < 1e-12, "a ratio has no delta");

    rejects(
        [&]
        {
            px::black_scholes_adjoint(
                option("if observe(underlying, 2028-01-05) > EUR 100 then EUR 10 else EUR 0"),
                flat(),
                options);
        },
        "continuous");
}
}  // namespace

int main()
{
    try
    {
        quanto_and_fx();
        hybrid_reference();
        path_products();
        every_product();
        refusals();
        lattice();
        adjoint();
        std::cout << "Joint model, lattice and adjoint checks passed\n";
        return 0;
    }
    catch (const std::exception& e)
    {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
