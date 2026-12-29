// SPDX-FileCopyrightText: Copyright (c) 2026 XSigma

// language 2 types, observables and the contract IR. Uses public headers only.

#include "TestSupport.h"
#include "xscript/ir.h"

#include <algorithm>
#include <cmath>
#include <exception>
#include <fstream>
#include <iterator>
#include <random>
#include <sstream>
#include <vector>

namespace ts = xscript;
namespace ir = xscript::ir;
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

ts::script example(const std::string& name)
{
    auto path = "Examples/" + name + ".trade";
    return ts::parse(read(path), path);
}

ts::terms option_terms(const std::string& name)
{
    ts::terms result{{"seller", "A"},
        {"buyer", "B"},
        {"underlying", "SX5E"},
        {"strike", "EUR 100"},
        {"expiry", "2028-01-05"},
        {"settlement", "2028-01-07"}};
    result.emplace(name == "Digital" ? "payout" : "units", name == "Digital" ? "EUR 1000" : "10");
    return result;
}

// R1: terminal payoffs against hand-computed cash flows.
void terminal_payoffs()
{
    std::istringstream rows(read("Testing/Reference/r1.csv"));
    std::string        row;
    std::getline(rows, row);
    int count = 0;
    while (std::getline(rows, row))
    {
        std::ranges::replace(row, ',', ' ');
        std::istringstream input(row);
        std::string        product;
        double             level = 0, amount = 0;
        std::size_t        payments = 0;
        require(bool(input >> product >> level >> payments >> amount), "fixture format");
        auto trade = ts::bind(example(product), option_terms(product));
        auto flows = ts::evaluate(trade, {{{"equity:EUR:SX5E", on("2028-01-05")}, level}});
        require(flows.size() == payments, "payment count " + row);
        if (payments != 0)
        {
            require(flows[0].amount_ == amount &&
                        flows[0].payment_ == ts::payment{1, on("2028-01-07"), "A", "B", "EUR"},
                "cash flow " + row);
        }
        ++count;
    }
    require(count == 9, "all R1 rows");
}

ts::terms hybrid_terms()
{
    return {{"issuer", "A"},
        {"holder", "B"},
        {"eq_eur", "SX5E"},
        {"eq_usd", "SPX"},
        {"fx", "WMR"},
        {"long_tenor", "10Y"},
        {"cms_long", "EURCMS"},
        {"cms_short", "EURCMS"},
        {"notional", "EUR 1000000"},
        {"coupon", "0.02"},
        {"start", "2028-01-05"},
        {"observation", "2028-04-05"},
        {"settlement", "2028-04-07"}};
}

// Knows nothing about the contract: it answers typed requests.
class market : public ir::observation_provider
{
public:
    std::optional<double> value(const ir::slot& request) const override
    {
        ++calls_;
        const bool  start = request.fixing_ == on("2028-01-05");
        const auto& what  = request.observable_;
        switch (what.kind_)
        {
        case ir::observable_kind::equity:
            return what.currency_ == "EUR" ? (start ? 100 : 90) : (start ? 50 : 55);
        case ir::observable_kind::fx:
            return start ? 1.00 : 1.25;
        case ir::observable_kind::cms:
            return what.tenor_ == "10Y" ? 0.03 : 0.025;
        default:
            return {};
        }
    }
    mutable int calls_ = 0;
};

void external_provider()
{
    auto trade    = ts::bind(example("HybridCoupon"), hybrid_terms());
    auto manifest = ir::inspect(trade).slots_;
    require(manifest.size() == 8, "one slot per distinct observation");
    std::vector<std::string> keys;
    keys.reserve(manifest.size());
    for (const auto& entry : manifest)
    {
        keys.push_back(entry.key().index_);
    }
    require(std::ranges::is_sorted(keys) && keys.front() == "cms:EUR:10Y:EURCMS" &&
                keys.back() == "fx:EUR/USD:WMR",
        "canonical slot order");

    market source;
    auto   early = ir::supply(trade, source, on("2028-01-05"));
    require(source.calls_ == 3 && early.size() == 3, "only published fixings are requested");

    auto flows = ts::evaluate(trade, ir::supply(trade, source, ts::day::max()));
    require(flows.size() == 1 && flows[0].payment_.currency_ == "USD" &&
                flows[0].amount_ == 1000000 * 0.02 * 1.25,
        "converted coupon");

    // The residual contract asks only for what is still unknown or revisable.
    auto later = ts::advance(trade, on("2028-01-05"), early).remaining_;
    for (const auto& entry : ir::inspect(later).slots_)
    {
        require(entry.known_.has_value() == (entry.fixing_ == on("2028-01-05")), "known values");
    }
}

ts::script typed_snippet(const std::string& body)
{
    return ts::parse("language 2 trade T(a: Party, b: Party, ccy: Currency, n: Money<ccy>, "
                     "eq: Equity<EUR>, fx: FxPair<EUR, USD>, r: RateIndex<EUR, 6M>, "
                     "k: FxRate<USD, EUR>, d: Date, p: Date, i: Integer, f: Boolean, "
                     "c: External<commodity>) {\n" +
                         body + "}",
        "typed.trade");
}

ts::terms typed_terms()
{
    return {{"a", "A"},
        {"b", "B"},
        {"ccy", "EUR"},
        {"n", "EUR 100"},
        {"eq", "SX5E"},
        {"fx", "WMR"},
        {"r", "EURIBOR"},
        {"k", "0.8"},
        {"d", "2028-01-05"},
        {"p", "2028-01-07"},
        {"i", "3"},
        {"f", "true"},
        {"c", "BRENT"}};
}

const char* const kPay = "pay a -> b on p amount ";

void type_errors()
{
    const std::string pay = kPay;
    auto              bad = [&](const std::string& amount, std::string_view reason)
    { rejects([&] { typed_snippet(pay + amount); }, reason); };
    bad("EUR 1 + USD 1", "currencies");
    bad("n + EUR 1", "currencies");  // a symbolic currency is not assumed to be EUR
    bad("EUR 1 * observe(fx, d)", "'*'");
    bad("convert(USD 1, observe(fx, d))", "'convert'");
    bad("convert(n, observe(fx, d))", "'convert'");
    bad("EUR 1 * (observe(fx, d) / k)", "'/'");
    bad("EUR 1 * min(1, EUR 1)", "'min'");
    bad("EUR 1 * exp(EUR 1)", "'exp'");
    bad("EUR 1 * (1 and 2)", "'and'");
    bad("EUR 1 * abs(1, 2)", "wrong number");
    bad("EUR 1 * min(1)", "wrong number");
    bad("42", "money");
    bad("EUR 1 * observe(d, d)", "observable");
    rejects([&] { typed_snippet("if 1 or 2 then empty end"); }, "'or'");
    rejects([&] { typed_snippet("let min = 1 empty"); }, "reserved");
    rejects([&] { ts::parse("language 2 trade T(x: Money<zz>) { empty }"); }, "Currency parameter");
    rejects(
        [&] { ts::parse("language 2 trade T(x: CmsRate<EUR, t>) { empty }"); }, "Tenor parameter");
    rejects([&] { ts::parse("language 2 trade T(x: CmsRate<EUR, 0Y>) { empty }"); }, "tenor");
    rejects([&] { ts::parse("language 3 trade T() { empty }"); }, "expected '1'");
    rejects([&] { ts::parse("language 2 trade T() { swap() }"); }, "expected pay");
}

void binding_errors()
{
    auto code = typed_snippet(std::string(kPay) + "n * i");
    require(!ts::bind(code, typed_terms()).empty(), "baseline binds");
    auto bad = [&](const std::string& name, const std::string& value, std::string_view reason)
    {
        auto terms  = typed_terms();
        terms[name] = value;
        rejects([&] { ts::bind(code, terms); }, reason);
    };
    bad("n", "USD 100", "'EUR <amount>'");
    bad("n", "100", "'EUR <amount>'");
    bad("i", "1.5", "integer");
    bad("f", "yes", "true or false");
    bad("d", "2028-13-01", "invalid date");
    bad("ccy", "eur", "currency code");
    bad("k", "0", "positive");
    bad("eq", "a:b", "identifier");

    auto same = ts::parse("language 2 trade T(x: Currency, y: Currency, q: FxRate<x, y>) "
                          "{ if q > q then empty end }");
    rejects([&] { ts::bind(same, {{"x", "EUR"}, {"y", "EUR"}, {"q", "1"}}); }, "two different");

    // Dates given as parameters are checked once bound.
    auto late  = typed_snippet("pay a -> b on p amount EUR 1 * (observe(r, d) + 1)");
    auto terms = typed_terms();
    terms["p"] = "2028-01-04";
    rejects([&] { ts::bind(late, terms); }, "depends on information available 2028-01-05");
    auto published = typed_snippet("pay a -> b on p amount EUR 1 * observe(r, d, p)");
    terms["p"]     = "2028-01-04";
    rejects([&] { ts::bind(published, terms); }, "publication precedes fixing");
}

double amount(const std::string& expression, double fixing = 1)
{
    auto        terms = typed_terms();
    auto        trade = ts::bind(typed_snippet(std::string(kPay) + expression), terms);
    ts::fixings data;
    for (const auto& entry : ir::inspect(trade).slots_)
    {
        data.emplace(entry.key(), fixing);
    }
    return ts::evaluate(trade, data).at(0).amount_;
}

void operators()
{
    require(amount("n * min(3, 1, 2)") == 100 && amount("n * max(3, 1, 2)") == 300, "reducers");
    require(amount("n * abs(-2)") == 200 && amount("abs(-n)") == 100, "abs");
    require(amount("n * clamp(5, 0, 1)") == 100 && amount("n * clamp(-5, 0, 1)") == 0, "clamp");
    require(amount("n * exp(log(1))") == 100 && amount("n * sqrt(4)") == 200, "exp log sqrt");
    require(amount("n * pow(2, 3)") == 800, "pow");
    require(amount("convert(EUR 10, observe(fx, d))", 1.5) == 15, "conversion");
    require(amount("convert(USD 10, inverse(observe(fx, d)))", 4) == 2.5, "inverse quote");
    require(amount("EUR 1 * (observe(fx, d) / inverse(k))", 2.5) == 2, "quote ratio");
    require(amount("ccy 5 + n") == 105, "symbolic currency literal");
    require(amount("observe(eq, d) - EUR 1", 3) == 2, "equity is money");
    require(amount("n * observe(c, d)", 2) == 200, "external observable");

    rejects([&] { amount("n * log(observe(r, d))", 0); }, "logarithm");
    rejects([&] { amount("n * sqrt(observe(r, d))", -1); }, "square root");
    rejects([&] { amount("n * clamp(1, observe(r, d), 0)"); }, "reversed");
    rejects([&] { amount("n * pow(10, observe(r, d))", 1000); }, "non-finite");
    rejects([&] { amount("convert(n, observe(fx, d))"); }, "'convert'");
    rejects([&] { amount("EUR 1 * (observe(fx, d) / observe(fx, d))", -1); }, "non-positive FX");
}

void boolean_logic()
{
    auto flows = [](const std::string& condition, const ts::fixings& data)
    {
        auto trade = ts::bind(
            typed_snippet("if " + condition + " then pay a -> b on p amount n end"), typed_terms());
        return ts::evaluate(trade, data).size();
    };
    require(flows("not false and (false or f)", {}) == 1, "precedence");
    require(flows("not 1 > 2", {}) == 1, "not binds looser than comparison");
    require(flows("f or false and false", {}) == 1, "and binds tighter than or");
    // Short circuit: the right side needs no fixing and cannot fail.
    require(flows("false and 1 / 0 > observe(r, d)", {}) == 0, "and");
    require(flows("true or observe(r, d) > 0", {}) == 1, "or");
    rejects([&] { flows("true and observe(r, d) > 0", {}); }, "missing fixing");
    const ts::fixings negative{{{"rate:EUR:6M:EURIBOR", on("2028-01-05")}, -1}};
    require(flows("observe(r, d) > 0 and log(observe(r, d)) > 0", negative) == 0, "guarded log");
}

// language 1 keeps its names, types and keys.
void version_one()
{
    auto code = ts::parse("language 1 trade T(a: Party, b: Party) { let min = EUR 1 "
                          "let not = 2 pay a -> b on 2028-01-07 amount min * not }");
    require(ts::evaluate(ts::bind(code, {{"a", "A"}, {"b", "B"}}), {}).at(0).amount_ == 2,
        "new keywords are still names");
    rejects([&] { ts::parse("language 1 trade T(x: Date) { empty }"); }, "unknown parameter type");
    rejects([&] { ts::testing::snippet("if true and true then empty end"); }, "expected 'then'");
    auto note        = ts::bind(example("TwoDateNote"),
               {{"issuer", "A"}, {"holder", "B"}, {"initial", "100"}, {"index", "any:raw id"}});
    auto represented = ir::inspect(note);
    ir::validate(represented);
    require(represented.language_ == 1 && represented.slots_.at(0).key().index_ == "any:raw id",
        "raw index key");
}

void representation()
{
    const std::string body  = "let x = observe(r, d) pay a -> b on p amount n * max(x, 0)";
    auto              ir_of = [&](const std::string& text, const ts::terms& terms)
    { return ir::inspect(ts::bind(typed_snippet(text), terms)); };
    auto first = ir_of(body, typed_terms());
    ir::validate(first);

    // Layout and binding names do not change the identity. Terms do.
    auto moved =
        ir_of("# note\n let y = observe(r,d)\n\n pay a -> b on p amount n*max(y,0)", typed_terms());
    require(ir::dump(first) == ir::dump(moved), "layout independent");
    auto terms = typed_terms();
    terms["n"] = "EUR 101";
    require(ir::fingerprint(ir_of(body, terms)) != ir::fingerprint(first), "terms matter");
    require(ir::fingerprint(first).size() == 16, "hex digest");

    // Spans point at the source of each node.
    auto found = std::ranges::find(first.nodes_, ir::operation::maximum, &ir::node::op_);
    require(found != first.nodes_.end() && found->span_.line_ == 2 &&
                found->span_.end_column_ - found->span_.column_ == std::string("max(x, 0)").size(),
        "source span");

    // Reduction removes what can no longer be reached.
    auto trade = ts::bind(typed_snippet("if observe(r, d) > 0 then pay a -> b on p amount n "
                                        "else pay a -> b on p amount n * observe(c, p) end"),
        typed_terms());
    auto after =
        ts::advance(trade, on("2028-01-05"), {{{"rate:EUR:6M:EURIBOR", on("2028-01-05")}, 1}});
    auto residual = ir::inspect(after.remaining_);
    require(ir::inspect(trade).slots_.size() == 2 && residual.slots_.empty() &&
                residual.payments_.size() == 1 && residual.payments_[0].conditions_.empty() &&
                residual.through_ == on("2028-01-05"),
        "residual IR");

    auto broken = [&](auto change, std::string_view reason)
    {
        auto copy = first;
        change(copy);
        rejects([&] { ir::validate(copy); }, reason);
    };
    broken([](auto& x) { x.schema_version_ = ir::kSchemaVersion + 1; }, "schema version");
    broken([](auto& x) { x.nodes_.back().operands_.pop_back(); }, "operand count");
    broken([](auto& x) { x.nodes_.back().operands_[0] = x.nodes_.size(); }, "forward");
    broken([](auto& x) { x.nodes_.back().unit_.currency_ = "USD"; }, "inconsistent");
    broken([](auto& x) { x.slots_.clear(); }, "slot");
    broken([](auto& x) { x.slots_[0].observable_.kind_ = ir::observable_kind::equity; },
        "type of its observable");
    broken([](auto& x) { x.payments_[0].amount_ = 999; }, "payment amount");
    broken([](auto& x) { x.payments_[0].conditions_.push_back({0, true}); }, "Boolean");
    broken([](auto& x) { x.payments_.push_back(x.payments_[0]); }, "duplicate payment");
}

// Damaged source must produce a diagnostic or a valid program, never anything else.
void mutated_sources()
{
    const std::string sources[] = {read("Examples/HybridCoupon.trade"),
        read("Examples/TwoDateNote.trade"),
        read("Examples/Digital.trade")};
    const std::string pieces[]  = {"(",
         ")",
         "<",
         ">",
         ",",
         "-",
         "and",
         "not",
         "min",
         "EUR",
         "1",
         "observe",
         "if",
         "end",
         "Money",
         "2",
         "}",
         " ",
         "2028-01-01"};
    // A fixed seed keeps a failure reproducible.
    std::mt19937 random(20261229);  // NOLINT(bugprone-random-generator-seed)
    auto         pick     = [&](std::size_t n) { return static_cast<std::size_t>(random()) % n; };
    int          rejected = 0;
    for (int i = 0; i < 6000; ++i)
    {
        std::string text = sources[pick(std::size(sources))];
        for (std::size_t edit = 0, edits = 1 + pick(3); edit < edits; ++edit)
        {
            auto at = pick(text.size());
            text.replace(at, pick(6), pieces[pick(std::size(pieces))]);
        }
        try
        {
            auto code = ts::parse(text, "fuzz.trade");
            if (!code.is_swap())
            {
                ir::validate(ir::inspect(ts::bind(code, hybrid_terms())));
            }
        }
        catch (const ts::diagnostic&)
        {
            ++rejected;
        }
    }
    require(rejected > 0 && rejected < 6000, "mutations exercise both outcomes");
}
}  // namespace

int main()
{
    try
    {
        terminal_payoffs();
        external_provider();
        type_errors();
        binding_errors();
        operators();
        boolean_logic();
        version_one();
        representation();
        mutated_sources();
        std::cout << "Typed contract checks passed\n";
        return 0;
    }
    catch (const std::exception& e)
    {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
