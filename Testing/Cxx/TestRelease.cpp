// SPDX-FileCopyrightText: Copyright (c) 2026 XSigma

// Persistence and replay, sensitivities, and the pricing plan checks that span
// several providers.

#include "TestSupport.h"
#include "xscript/record.h"
#include "xscript/risk.h"

#include <cmath>
#include <exception>
#include <fstream>
#include <iterator>
#include <numbers>
#include <random>

namespace ts = xscript;
namespace px = xscript::pricing;
using ts::testing::on;
using ts::testing::rejects;
using ts::testing::require;

namespace
{
std::string read(const std::string& path)
{
    std::ifstream input(path);
    require(input.good(), "missing " + path);
    return {std::istreambuf_iterator<char>{input}, {}};
}

// ---------------------------------------------------------------- persistence
ts::trade_record booked()
{
    const ts::testing::weekends calendar;
    return ts::book("T-1",
        read("Examples/WorstOfNote.trade"),
        {{"issuer", "A"},
            {"holder", "B"},
            {"first", "SX5E"},
            {"second", "DAX"},
            {"notional", "EUR 1000000"},
            {"coupon", "0.02"},
            {"start", "2028-01-05"},
            {"maturity", "2029-01-05"},
            {"settlement", "TARGET"}},
        &calendar,
        "WorstOfNote.trade");
}

ts::fixings market()
{
    ts::fixings result;
    for (const auto* name : {"equity:EUR:SX5E", "equity:EUR:DAX"})
    {
        result[{name, on("2028-01-05")}] = 100;
        result[{name, on("2028-04-05")}] = 85;
        result[{name, on("2028-07-05")}] = 70;
        result[{name, on("2028-10-05")}] = 105;
    }
    return result;
}

void persistence()
{
    auto record = booked();
    require(!record.calendars_.empty(), "calendar answers kept");
    const auto first = ts::advance(record, on("2028-05-01"), market());
    require(first.size() == 1 && record.emitted_.size() == 1, "first coupon");

    // Reopened from text, without any calendar, and continued.
    const auto text     = ts::save(record);
    auto       reloaded = ts::load(text);
    require(reloaded == record && ts::save(reloaded) == text, "canonical round trip");
    require(ts::advance(reloaded, on("2028-05-01"), market()).empty(), "emitted once");
    const auto second = ts::advance(reloaded, on("2028-12-01"), market());
    require(second.size() == 2 && ts::open(reloaded).empty(), "memory coupon and call");

    // A correction is a conflict and leaves the record as it was.
    auto corrected                                   = market();
    corrected[{"equity:EUR:SX5E", on("2028-04-05")}] = 75;
    const auto before                                = reloaded;
    rejects([&] { ts::advance(reloaded, on("2028-12-01"), corrected); }, "conflicting fixing");
    require(reloaded == before, "unchanged after a failure");

    // Tampering with history is caught against the ledger.
    auto tampered                                            = reloaded;
    tampered.history_[{"equity:EUR:SX5E", on("2028-04-05")}] = 75;
    rejects([&] { ts::open(tampered); }, "does not reproduce");

    rejects([] { ts::load("9:not-a-one\n"); }, "malformed");
    auto future = text;
    future.replace(future.find("1:2\n"), 4, "1:3\n");
    rejects([&] { ts::load(future); }, "unsupported trade record format 3");

    // Truncation and damage must never be accepted silently or crash.
    std::mt19937 random(7);  // NOLINT(*random*,cert-msc*): reproducible
    for (int i = 0; i < 3000; ++i)
    {
        auto damaged = text;
        if (i % 2 == 0)
        {
            damaged.resize(random() % text.size());
        }
        else
        {
            damaged[random() % damaged.size()] = static_cast<char>(random() % 128);
        }
        try
        {
            static_cast<void>(ts::load(damaged));
            require(i % 2 != 0, "truncated text accepted");
        }
        catch (const ts::diagnostic& e)
        {
            require(e.what() != nullptr, "diagnosed");
        }
    }
}

// The stored form of version 1 stays readable.
void compatibility()
{
    const auto record = ts::load(read("Testing/Reference/record_v1.txt"));
    require(record.booking_id_ == "T-1" && record.format_ == 1, "read version 1");
    rejects([&] { ts::open(record); }, "migrate");
    rejects([&] { ts::save(record); }, "migrate");
    rejects([&] { ts::migrate_v1(record, {}); }, "missing");
    ts::cash_flow original{{1, on("2028-01-07"), "A", "B", "EUR"}, 1080};
    auto          migrated = ts::migrate_v1(record, {original});
    require(ts::open(ts::load(ts::save(migrated))).empty(), "upgrade and replay");
    require(ts::advance(migrated, on("2028-01-07"), {}).empty(), "no duplicate");
    rejects([&] { ts::migrate_v1(record, {original, original}); }, "duplicate");
    original.payment_.receiver_ = "C";
    rejects([&] { ts::migrate_v1(record, {original}); }, "does not reproduce");
    original.amount_ = 999;
    rejects([&] { ts::migrate_v1(record, {original}); }, "inconsistent");
}

// Conventions and day counts reach the reference data as strings, and their
// answers are kept in the record.
void rules()
{
    struct fake : ts::reference_data
    {
        std::vector<ts::day> business_days(std::string_view, ts::day, ts::day) const override
        {
            return {};
        }
        std::vector<ts::day> periodic(
            std::string_view rule, ts::day, ts::day, std::string_view) const override
        {
            require(rule == "MODFOLLOWING,X+Y", "rule passed unchanged");
            return {on("2028-04-05"), on("2028-07-05")};
        }
        ts::day shift(std::string_view, ts::day date, int) const override { return date; }
        ts::day adjust(std::string_view rule, ts::day date) const override
        {
            return date + std::chrono::days(rule == "2BD,X" ? 2 : 0);
        }
        double year_fraction(std::string_view name, ts::day start, ts::day end) const override
        {
            require(name == "ACT/360", "day count passed unchanged");
            return (end - start).count() / 360.0;
        }
    } data;
    const std::string source =
        "language 2 trade T(a: Party, b: Party, dc: DayCount) {\n"
        "  schedule q = periodic(2028-01-05, 2028-07-05, 3M, \"MODFOLLOWING,X+Y\")\n"
        "  on q { pay a -> b on adjust(event_date, \"2BD,X\")\n"
        "         amount EUR 360 * year_fraction(period_start, event_date, dc) } }";
    const ts::terms terms{{"a", "A"}, {"b", "B"}, {"dc", "ACT/360"}};
    auto            record = ts::book("R-1", source, terms, &data);
    record                 = ts::load(ts::save(record));
    const auto flows       = ts::evaluate(ts::open(record), {});
    require(flows.size() == 2 && flows[0].amount_ == 91 && flows[1].amount_ == 91 &&
                flows[0].payment_.date_ == on("2028-04-07"),
        "adjusted dates and accruals from the record");
    rejects(
        [&]
        {
            ts::parse("language 2 trade T(a: Party,b: Party) { "
                      "pay a -> b on 2028-01-05 amount EUR period_start }");
        },
        "");
    rejects(
        [&]
        {
            ts::parse("language 2 trade T(a: Party,b: Party) { "
                      "pay a -> b on adjust(2028-01-05, \"x) amount EUR 1 }");
        },
        "unterminated string");
}

// ---------------------------------------------------------------- sensitivities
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
    return result;
}

ts::contract option(const std::string& amount)
{
    return ts::bind(ts::parse("language 2 trade T(seller: Party, buyer: Party, "
                              "underlying: Equity<EUR>) { pay seller -> buyer on 2028-01-05 "
                              "amount " +
                              amount + " }"),
        {{"seller", "A"}, {"buyer", "B"}, {"underlying", "SX5E"}});
}

void sensitivities()
{
    const auto   trade   = option("max(observe(underlying, 2028-01-05) - EUR 100, EUR 0)");
    auto         cdf     = [](double x) { return 0.5 * std::erfc(-x / std::numbers::sqrt2); };
    const double d1      = 0.15;
    const double d2      = d1 - 0.2;
    const double density = std::exp(-0.5 * d1 * d1) / std::sqrt(2 * std::numbers::pi);
    const double carry   = std::exp(-0.01);
    const double delta   = carry * cdf(d1);
    const double gamma   = carry * density / (100 * 0.2);
    const double vega    = 100 * carry * density;
    const double rho     = 100 * std::exp(-0.02) * cdf(d2);

    for (const auto method : {px::pricing_method::closed_form, px::pricing_method::pde})
    {
        px::pricing_options options;
        options.method_    = method;
        const auto   risk  = px::black_scholes_risk(planner(), trade, inputs(), options);
        const bool   exact = method == px::pricing_method::closed_form;
        const double fine  = exact ? 1e-4 : 2e-2;
        require(std::abs(risk.delta_ - delta) < fine * delta, "delta");
        require(std::abs(risk.gamma_ - gamma) < (exact ? 1e-3 : 5e-2) * gamma, "gamma");
        require(std::abs(risk.vega_ - vega) < fine * vega, "vega");
        require(std::abs(risk.rho_ - rho) < fine * rho, "rho");
    }
    px::pricing_options sampled;
    sampled.method_ = px::pricing_method::monte_carlo;
    rejects([&] { px::black_scholes_risk(planner(), trade, inputs(), sampled); }, "deterministic");
}

// ---------------------------------------------------------------- plans
// Payments on different dates add exactly; a product of two dates does not.
void decomposition()
{
    const px::black_scholes model(inputs());
    const auto              trade = ts::bind(ts::parse(R"(language 2
trade Strip(seller: Party, buyer: Party, underlying: Equity<EUR>) {
    pay seller -> buyer on 2027-07-05
        amount max(observe(underlying, 2027-07-05) - EUR 100, EUR 0)
    pay seller -> buyer on 2028-01-05
        amount max(observe(underlying, 2028-01-05) - EUR 100, EUR 0)
})"),
                     {{"seller", "A"}, {"buyer", "B"}, {"underlying", "SX5E"}});
    const auto              all   = planner();
    const auto              exact = all.price(trade, model);
    require(exact.method_ == px::pricing_method::closed_form, "decomposed");
    px::pricing_options sampled;
    sampled.method_  = px::pricing_method::monte_carlo;
    sampled.samples_ = 200000;
    const auto paths = all.price(trade, model, sampled);
    require(
        std::abs(paths.values_.at("EUR") - exact.values_.at("EUR")) < 4 * paths.errors_.at("EUR"),
        "sum of expectations");

    const auto product =
        option("max(observe(underlying, 2028-01-05) - observe(underlying, 2027-07-05), EUR 0)");
    require(all.price(product, model).method_ == px::pricing_method::pde ||
                all.inspect(product, model)[0].reasons_.front().find("more than one") !=
                    std::string::npos,
        "no heuristic decomposition");

    // R8: quadrature converges to the closed form as the tolerance tightens.
    const auto square = option("max(observe(underlying, 2028-01-05) - EUR 100, EUR 0)");
    const auto value  = all.price(square, model).values_.at("EUR");
    for (const double tolerance : {1e-3, 1e-5, 1e-7})
    {
        px::pricing_options options;
        options.method_    = px::pricing_method::semi_analytical;
        options.tolerance_ = tolerance;
        const auto result  = all.price(square, model, options);
        require(result.converged_ && std::abs(result.values_.at("EUR") - value) < 10 * tolerance,
            "quadrature convergence");
    }
}
}  // namespace

int main()
{
    try
    {
        persistence();
        compatibility();
        rules();
        sensitivities();
        decomposition();
        std::cout << "Persistence, risk and plan checks passed\n";
        return 0;
    }
    catch (const std::exception& e)
    {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
