// SPDX-FileCopyrightText: Copyright (c) 2026 XSigma

// Schedules, state, termination and the reference products R2, R3, R4 and R6.

#include "TestSupport.h"
#include "xscript/ir.h"

#include <algorithm>
#include <exception>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <random>
#include <set>
#include <vector>

namespace ts = xscript;
namespace ir = xscript::ir;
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

// Values come from a function of the typed request.
class market : public ir::observation_provider
{
public:
    explicit market(std::function<double(const ir::slot&)> quote) : quote_(std::move(quote)) {}
    std::optional<double> value(const ir::slot& request) const override { return quote_(request); }

private:
    std::function<double(const ir::slot&)> quote_;
};

// Payments as (id, date, amount), in emission order.
struct flow
{
    std::size_t id_;
    std::string date_;
    double      amount_;
    bool        operator==(const flow&) const = default;
};

std::vector<flow> summary(const std::vector<ts::cash_flow>& payments)
{
    std::vector<flow> result;
    result.reserve(payments.size());
    for (const auto& item : payments)
    {
        result.push_back({item.payment_.id_, ts::iso_date(item.payment_.date_), item.amount_});
    }
    return result;
}

std::map<std::string, std::optional<double>> state_of(const ts::contract& trade)
{
    std::map<std::string, std::optional<double>> result;
    for (const auto& item : ts::states(trade))
    {
        result.emplace(item.name_, item.value_);
    }
    return result;
}

// Advancing a week at a time must give the same payments as one call, and
// advancing again must give nothing.
void stepwise(const ts::contract& trade, const ts::fixings& history, ts::day end)
{
    auto                       oneshot = ts::advance(trade, end, history);
    auto                       current = trade;
    std::vector<ts::cash_flow> paid;
    for (auto date = on("2028-01-05");; date += std::chrono::days(7))
    {
        const auto cutoff = std::min(date, end);
        auto       step   = ts::advance_strict(current, cutoff, history);
        paid.insert(paid.end(), step.due_.begin(), step.due_.end());
        current = step.remaining_;
        if (cutoff == end)
        {
            break;
        }
    }
    require(paid == oneshot.due_, "stepwise equals one-shot");
    require(ts::advance(current, end, history).due_.empty(), "no duplicate");
    std::set<std::size_t> ids;
    for (const auto& item : paid)
    {
        require(ids.insert(item.payment_.id_).second, "distinct ids");
    }
}

// Whatever remains refers only to known values up to the decision date.
bool nothing_to_observe(const ts::contract& trade, ts::day decided)
{
    return std::ranges::all_of(ir::inspect(trade).slots_,
        [&](const ir::slot& x) { return x.known_.has_value() && x.fixing_ <= decided; });
}

// ---------------------------------------------------------------- R2
void worst_of_note()
{
    const ts::terms terms{{"issuer", "A"},
        {"holder", "B"},
        {"first", "SX5E"},
        {"second", "DAX"},
        {"notional", "EUR 1000000"},
        {"coupon", "0.02"},
        {"start", "2028-01-05"},
        {"maturity", "2029-01-05"},
        {"settlement", "TARGET"}};
    auto            trade = ts::bind(example("WorstOfNote"), terms, calendar());

    // Performance of the worse share on each observation date.
    auto history = [&](const std::map<std::string, double>& worst)
    {
        return ir::supply(trade,
            market(
                [&](const ir::slot& request)
                {
                    const auto date = ts::iso_date(request.fixing_);
                    if (request.fixing_ == on("2028-01-05"))
                    {
                        return 100.0;
                    }
                    const auto found = worst.find(date);
                    return request.observable_.id_ == "SX5E" && found != worst.end() ? found->second
                                                                                     : 120.0;
                }),
            ts::day::max());
    };

    // Two missed coupons are paid with the third, then the note is called.
    auto called = history({{"2028-04-05", 70}, {"2028-07-05", 79}, {"2028-10-05", 100}});
    require(summary(ts::evaluate(trade, called)) ==
                std::vector<flow>{{100003, "2028-10-09", 60000}, {200003, "2028-10-09", 1000000}},
        "memory and autocall");

    // Called on the decision date, paid two business days later.
    auto pending = ts::advance(trade, on("2028-10-05"), called);
    require(pending.due_.empty() && pending.missing_.empty() && !pending.remaining_.empty(),
        "pending after termination");
    auto rows = ts::requirements(pending.remaining_);
    require(rows.size() == 2 && rows[0].known_amount_ == 60000 && rows[0].observations_.empty() &&
                rows[1].known_amount_ == 1000000,
        "issued obligations survive");
    require(state_of(pending.remaining_).at("alive") == 0, "terminated");
    require(
        nothing_to_observe(pending.remaining_, on("2028-10-05")), "no later observation required");
    require(ts::advance(pending.remaining_, on("2028-10-09"), {}).due_.size() == 2, "settles");

    // The explanation reaches the same decisions, and shows the memory reset.
    auto why = ts::explain(trade, on("2028-10-05"), called);
    require(why.events_.size() == 3, "one row per past event");
    auto memory = [&](std::size_t i)
    {
        for (const auto& item : why.events_[i].states_)
        {
            if (item.name_ == "memory")
            {
                return std::pair{item.before_.value(), item.after_.value()};
            }
        }
        throw std::logic_error("no memory state");
    };
    require(memory(0) == std::pair{0.0, 1.0} && memory(1) == std::pair{1.0, 2.0} &&
                memory(2) == std::pair{2.0, 0.0},
        "coupons carried then released");
    std::vector<double> amounts;
    for (const auto& item : why.payments_)
    {
        if (item.amount_)
        {
            amounts.push_back(*item.amount_);
        }
        for (const auto& read : item.reads_)
        {
            require(read.observation_.available_ <= on("2028-10-05"), "no future read");
        }
    }
    require(amounts == std::vector<double>{60000, 1000000}, "same obligations as advance");

    auto down =
        history({{"2028-04-05", 85}, {"2028-07-05", 75}, {"2028-10-05", 75}, {"2029-01-05", 55}});
    require(summary(ts::evaluate(trade, down)) ==
                std::vector<flow>{{100001, "2028-04-07", 20000}, {300001, "2029-01-09", 550000}},
        "loss at maturity, unpaid memory lost");
    stepwise(trade, down, on("2029-02-01"));
    stepwise(trade, called, on("2029-02-01"));
}

// ---------------------------------------------------------------- R3
void fx_tarf()
{
    const ts::terms terms{{"bank", "A"},
        {"client", "B"},
        {"fx", "WMR"},
        {"strike", "1.25"},
        {"notional", "EUR 100000"},
        {"target", "USD 12000"}};
    auto            trade   = ts::bind(example("FxTarf"), terms);
    auto            history = [](std::vector<double> spots)
    {
        const char* dates[] = {"2028-01-31", "2028-02-29", "2028-03-31", "2028-04-28"};
        ts::fixings result;
        for (std::size_t i = 0; i < spots.size(); ++i)
        {
            result.emplace(ts::fixing_key{"fx:EUR/USD:WMR", on(dates[i])}, spots[i]);
        }
        return result;
    };

    // Gain, loss, then a gain of 12500 capped at the remaining 5750. The fourth
    // fixing is never needed.
    auto hit   = history({1.3125, 1.1875, 1.375});
    auto flows = ts::evaluate(trade, hit);
    require(summary(flows) == std::vector<flow>{{200001, "2028-01-31", 6250},
                                  {300002, "2028-02-29", 6250},
                                  {100003, "2028-03-31", 5750}},
        "target redemption");
    require(flows[1].payment_.payer_ == "B" && flows[0].payment_.currency_ == "USD", "direction");

    auto two = ts::advance(trade, on("2028-02-29"), hit).remaining_;
    require(state_of(two).at("accrued") == 6250 && state_of(two).at("alive") == 1, "running total");

    // At the strike nothing is paid. Reaching the target exactly terminates.
    require(ts::evaluate(trade, history({1.25, 1.37})).size() == 1, "exactly on target");
    stepwise(trade, hit, on("2028-05-30"));

    // Correcting an old fixing is a conflict, and a replay gives the new result.
    auto paid      = ts::advance(trade, on("2028-02-29"), hit).remaining_;
    auto corrected = history({1.375, 1.1875, 1.375});
    rejects([&] { ts::advance_strict(paid, on("2028-03-31"), corrected); }, "conflicting fixing");
    require(ts::evaluate(trade, corrected).size() == 1, "replay");
}

// ---------------------------------------------------------------- R4
void range_accrual()
{
    const ts::terms terms{{"issuer", "A"},
        {"holder", "B"},
        {"long", "EURCMS"},
        {"short", "EURCMS"},
        {"notional", "EUR 1000000"},
        {"coupon", "0.04"},
        {"lower", "0"},
        {"upper", "0.01"},
        {"start", "2028-01-05"},
        {"maturity", "2028-07-05"},
        {"calendar", "TARGET"}};
    auto            trade = ts::bind(example("RangeAccrual"), terms, calendar());
    // In range for fixings up to 20 April, inverted afterwards.
    const market curve(
        [](const ir::slot& request)
        {
            if (request.observable_.tenor_ == "2Y")
            {
                return 0.02;
            }
            return request.fixing_ <= on("2028-04-20") ? 0.025 : 0.015;
        });
    auto history = ir::supply(trade, curve, ts::day::max());
    // All 65 days of the first quarter count, and 13 of the 65 in the second.
    require(summary(ts::evaluate(trade, history)) ==
                std::vector<flow>{{100001, "2028-04-07", 10000}, {100002, "2028-07-07", 2000}},
        "accrued coupons");
    auto middle = ts::advance(trade, on("2028-04-20"), history).remaining_;
    require(state_of(middle).at("days") == 11 && state_of(middle).at("inside") == 11,
        "counters reset each quarter");

    // The observation lag: an event uses the fixing two business days before it.
    auto rows = ts::requirements(trade);
    require(rows.size() == 2 && rows[0].observations_.front().key_.date_ == on("2028-01-04"),
        "lagged fixing");
    stepwise(trade, history, on("2028-07-31"));
}

// ---------------------------------------------------------------- R6
ts::contract hybrid()
{
    const ts::terms terms{{"issuer", "A"},
        {"holder", "B"},
        {"eq_eur", "SX5E"},
        {"eq_usd", "SPX"},
        {"fx", "WMR"},
        {"cms10y", "EURCMS"},
        {"cms2y", "EURCMS"},
        {"notional", "EUR 1000000"},
        {"coupon", "0.02"},
        {"start", "2028-01-05"},
        {"maturity", "2033-01-05"},
        {"observation", "TARGET"},
        {"settlement", "TARGET"}};
    return ts::bind(example("HybridAutocallable"), terms, calendar());
}

// Levels on one date. Elsewhere the worse share is at 70%: no coupon, no
// knock-in and no call.
struct levels
{
    double worst_  = 0.70;
    double fx_     = 1.0;
    double spread_ = 0.0025;
};

ts::fixings hybrid_history(const ts::contract& trade, const std::map<std::string, levels>& days)
{
    return ir::supply(trade,
        market(
            [&](const ir::slot& request)
            {
                const auto found = days.find(ts::iso_date(request.fixing_));
                const auto day   = found != days.end() ? found->second : levels{};
                const bool start = request.fixing_ == on("2028-01-05");
                const auto what  = request.observable_.kind_;
                if (what == ir::observable_kind::equity)
                {
                    if (start)
                    {
                        return 100.0;
                    }
                    return request.observable_.currency_ == "EUR" ? day.worst_ * 100 : 110.0;
                }
                if (what == ir::observable_kind::fx)
                {
                    return start ? 1.0 : day.fx_;
                }
                return request.observable_.tenor_ == "10Y" ? 0.03 + day.spread_ : 0.03;
            }),
        ts::day::max());
}

void hybrid_scenarios()
{
    const auto trade = hybrid();
    // Quarter dates and their two-day payment dates.
    const std::string q1 = "2028-04-05", q2 = "2028-07-05", q3 = "2028-10-05", end = "2033-01-05";
    auto              check = [&](const std::map<std::string, levels>& days,
                     const std::vector<flow>&             expected,
                     const std::string&                   name)
    { require(summary(ts::evaluate(trade, hybrid_history(trade, days))) == expected, name); };
    const flow par{300001, "2033-01-07", 1000000};

    check({{q1, {0.94, 0.97}}}, {{100001, "2028-04-07", 20000}, par}, "normal coupon");

    auto missed = hybrid_history(trade, {{q2, {0.85, 0.89}}});
    auto after  = ts::advance(trade, on(q2), missed);
    require(after.due_.empty() && state_of(after.remaining_).at("memory") == 2, "missed coupon");

    check({{q3, {0.87, 0.96, 0.003}}}, {{100003, "2028-10-09", 60000}, par}, "memory recovery");
    check({{q3, {1.01, 1.0, 0.003}}},
        {{100003, "2028-10-09", 60000}, {200003, "2028-10-09", 1000000}},
        "autocall and coupon");
    check(
        {{q2, {1.0, 1.0, -0.0001}}}, {{200002, "2028-07-07", 1000000}}, "autocall without coupon");

    const std::string dip = "2028-03-15";
    check({{dip, {0.60}}}, {par}, "exact lower barrier");
    check({{dip, {0.59}}, {end, {0.90, 0.89}}},
        {{300001, "2033-01-07", 900000}},
        "knock-in then recovery");
    check({{end, {0.70}}}, {par}, "no knock-in");
    check({{dip, {0.59}}, {end, {1.05, 0.89}}}, {par}, "knocked in above par");
    check({{dip, {0.59}}, {end, {0.0, 0.89}}},
        {{300001, "2033-01-07", 0}},
        "zero redemption is still a payment");
    // At maturity the coupon comes first and principal is paid once.
    check({{end, {1.02, 1.02}}}, {{100020, "2033-01-07", 400000}, par}, "maturity coupon");
}

void hybrid_lifecycle()
{
    const auto trade = hybrid();
    const auto full  = hybrid_history(trade, {{"2028-10-05", {1.01, 1.0}}});

    // History up to the call date is enough. Later dates are never asked for.
    ts::fixings until;
    std::copy_if(full.begin(),
        full.end(),
        std::inserter(until, until.end()),
        [](const auto& item) { return item.first.date_ <= on("2028-10-05"); });
    auto called = ts::advance(trade, on("2028-10-05"), until);
    require(called.due_.empty() && called.missing_.empty(), "decided, not yet paid");
    require(state_of(called.remaining_).at("alive") == 0, "called");
    require(nothing_to_observe(called.remaining_, on("2028-10-05")), "nothing left to observe");
    require(ts::evaluate(trade, until).size() == 2, "no inactive future observation");
    require(ts::advance(called.remaining_, on("2028-10-09"), {}).remaining_.empty(), "settled");
    stepwise(trade, full, on("2028-11-30"));

    // A missing daily fixing blocks only what depends on it.
    auto gap = full;
    gap.erase({"equity:EUR:SX5E", on("2028-03-15")});
    auto blocked = ts::advance(trade, on("2028-11-30"), gap);
    require(blocked.due_.size() == 2 && blocked.missing_.empty(),
        "coupon and call do not depend on the knock-in monitor");

    auto residual = ir::inspect(ts::advance(trade, on("2028-02-01"), full).remaining_);
    ir::validate(residual);
    require(residual.states_.size() == 3 && residual.states_[0].name_ == "alive" &&
                residual.states_[2].name_ == "knocked_in",
        "state variables");
    require(residual.events_.size() > 1300 && residual.events_.front().label_ == "daily",
        "event table");
    require(std::ranges::is_sorted(residual.events_, {}, &ir::event::date_), "execution order");
    require(ir::dump(residual) == ir::dump(residual), "deterministic");
    auto maturity = std::ranges::find(
        residual.payments_, std::size_t{300001}, [](const auto& x) { return x.payment_.id_; });
    require(maturity != residual.payments_.end() && maturity->instruction_ == 3 &&
                maturity->occurrence_ == 1,
        "payment occurrence");
}

// ---------------------------------------------------------------- language
ts::script events(const std::string& body)
{
    return ts::parse(
        "language 2 trade T(a: Party, b: Party, x: Equity<EUR>, d: Date) {\n" + body + "}",
        "events.trade");
}

ts::terms event_terms()
{
    return {{"a", "A"}, {"b", "B"}, {"x", "X"}, {"d", "2028-03-01"}};
}

void language_rules()
{
    const std::string pay = "pay a -> b on event_date amount EUR 1 ";
    auto              bad = [&](const std::string& body, std::string_view reason)
    { rejects([&] { ts::bind(events(body), event_terms(), calendar()); }, reason); };
    const std::string head = "state n: Number = 0 schedule s = dates(2028-02-01, d) ";
    bad(head + "pay a -> b on d amount EUR 1 * n", "only readable inside");
    bad("pay a -> b on event_date amount EUR 1", "inside an event");
    bad(head + "on s { terminate " + pay + "}", "last statement");
    bad("if exercise(a) then " + pay + "end", "exercise needs an event");
    bad(head + "on s { n = true " + pay + "}", "type of state");
    bad(head + "on s { m = 1 }", "expected a statement");
    bad(head + "on s { pay a -> b on 2028-01-01 amount EUR 1 }", "precedes its event");
    bad(head + "on s { if observe(x, event_date, d) > EUR 0 then " + pay + "end }",
        "depends on information available 2028-03-01");
    bad(head + "on s { n = observe(x, d) / EUR 1 }", "depends on information available");
    bad("schedule s = dates(2028-02-01, 2028-01-01) on s { empty }", "increasing");
    bad("state n: Number = 0 on later { empty }", "invalid date");
    bad("state alive: Boolean = true on d { empty }", "reserved");
    bad(head + "on s { if 1 then empty end }", "boolean");
    bad(head + "on s { " + pay, "expected '}'");

    rejects(
        [&]
        {
            ts::bind(events("schedule s = business_days(2028-01-01, d, C) on s {" + pay + "}"),
                event_terms());
        },
        "needs reference data");

    // Same date: blocks run in declaration order. Dates: in date order.
    auto trade = ts::bind(events("state n: Number = 1 schedule s = dates(2028-02-01, d) "
                                 "on d { n = n * 10 } on s { n = n + 1 " +
                                 std::string("pay a -> b on event_date amount EUR 1 * n }")),
        event_terms());
    require(summary(ts::evaluate(trade, {})) ==
                std::vector<flow>{{100001, "2028-02-01", 2}, {100002, "2028-03-01", 21}},
        "ordering");

    // State carries the booking currency.
    auto money =
        ts::bind(ts::parse("language 2 trade T(a: Party, b: Party, c: Currency) { "
                           "state total: Money<c> = c 0 on 2028-02-01 { total = total + c 5 "
                           "pay a -> b on event_date amount total } }"),
            {{"a", "A"}, {"b", "B"}, {"c", "GBP"}});
    require(ts::evaluate(money, {}).at(0).payment_.currency_ == "GBP" &&
                ir::inspect(ts::bind(ts::parse("language 2 trade T(a: Party, b: Party) { "
                                               "pay a -> b on 2028-01-07 amount EUR 1 }"),
                                {{"a", "A"}, {"b", "B"}}))
                    .states_.empty(),
        "money state");

    // A conditional termination stops the rest of the event.
    auto stop = ts::bind(events("state n: Number = 0 on d { if observe(x) > EUR 1 then terminate "
                                "end n = 5 " +
                                pay + "} on 2028-04-01 { " + pay + "}"),
        event_terms());
    const ts::fixing_key at{"equity:EUR:X", on("2028-03-01")};
    require(ts::evaluate(stop, {{at, 2}}).empty(), "terminated");
    require(state_of(ts::advance(stop, on("2028-05-01"), {{at, 2}}).remaining_).at("n") == 0,
        "state frozen");
    require(ts::evaluate(stop, {{at, 0}}).size() == 2, "continues");

    // Long state chains are evaluated without recursion.
    auto chain = ts::bind(events("state n: Number = 0 schedule s = business_days(2028-01-03, "
                                 "2055-01-01, C) on s { n = n + 1 } on 2056-01-03 { "
                                 "pay a -> b on event_date amount EUR 1 * n }"),
        event_terms(),
        calendar());
    require(ts::evaluate(chain, {}).at(0).amount_ == 7045, "long chain");

    // The new words stay ordinary names in version 1.
    auto old = ts::parse("language 1 trade T(a: Party, b: Party) { let state = EUR 1 "
                         "pay a -> b on 2028-01-07 amount state }");
    require(ts::states(ts::bind(old, {{"a", "A"}, {"b", "B"}})).empty(), "no states");
}

// Event blocks are parsed again for every date. Damaged source must still only
// produce a diagnostic or a valid contract.
void mutated_sources()
{
    std::ifstream     input("Examples/WorstOfNote.trade");
    const std::string source(std::istreambuf_iterator<char>{input}, {});
    const std::string pieces[] = {"{",
        "}",
        "(",
        ")",
        "if",
        "then",
        "else",
        "end",
        "pay",
        "on",
        "terminate",
        "state",
        "schedule",
        "memory",
        "event_date",
        "lag",
        "=",
        " ",
        "-",
        "0"};
    const ts::terms   terms{{"issuer", "A"},
          {"holder", "B"},
          {"first", "SX5E"},
          {"second", "DAX"},
          {"notional", "EUR 1000000"},
          {"coupon", "0.02"},
          {"start", "2028-01-05"},
          {"maturity", "2029-01-05"},
          {"settlement", "TARGET"}};
    // A fixed seed keeps a failure reproducible.
    std::mt19937 random(20261229);  // NOLINT(bugprone-random-generator-seed)
    auto         pick     = [&](std::size_t n) { return static_cast<std::size_t>(random()) % n; };
    int          rejected = 0;
    for (int i = 0; i < 4000; ++i)
    {
        std::string text = source;
        for (std::size_t edit = 0, edits = 1 + pick(3); edit < edits; ++edit)
        {
            text.replace(pick(text.size()), pick(6), pieces[pick(std::size(pieces))]);
        }
        try
        {
            auto trade = ts::bind(ts::parse(text, "fuzz.trade"), terms, calendar());
            ir::validate(ir::inspect(trade));
        }
        catch (const ts::diagnostic&)
        {
            ++rejected;
        }
    }
    require(rejected > 0 && rejected < 4000, "mutations exercise both outcomes");
}
}  // namespace

int main()
{
    try
    {
        worst_of_note();
        fx_tarf();
        range_accrual();
        hybrid_scenarios();
        hybrid_lifecycle();
        language_rules();
        mutated_sources();
        std::cout << "Event checks passed\n";
        return 0;
    }
    catch (const std::exception& e)
    {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
