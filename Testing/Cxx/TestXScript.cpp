// SPDX-FileCopyrightText: Copyright (c) 2026 XSigma

#include "xscript/xscript.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string>

namespace ts = xscript;
namespace
{
void require(bool ok, const std::string& reason)
{
    if (!ok)
    {
        throw std::runtime_error(reason);
    }
}

template <class Action> void rejects(Action action, std::string_view expected)
{
    try
    {
        action();
    }
    catch (const ts::diagnostic& e)
    {
        require(std::string_view(e.what()).find(expected) != std::string_view::npos,
            "unexpected error: " + std::string(e.what()));
        return;
    }
    throw std::runtime_error("expected diagnostic: " + std::string(expected));
}

ts::script example(const std::string& name)
{
    auto          path = "Examples/" + name + ".trade";
    std::ifstream input(path);
    require(input.good(), "missing " + path);
    return ts::parse(std::string(std::istreambuf_iterator<char>{input}, {}), path);
}

void note_scenarios()
{
    const ts::terms note_inputs{
        {"issuer", "A"}, {"holder", "B"}, {"initial", "100"}, {"index", "X"}};
    const ts::fixing_key first{"X", ts::parse_date("2028-01-05")};
    const ts::fixing_key last{"X", ts::parse_date("2029-01-05")};
    auto                 code     = example("TwoDateNote");
    auto                 note     = ts::bind(code, note_inputs);
    auto                 possible = ts::requirements(note);
    require(possible.size() == 4 && possible[0].observations_.size() == 1 &&
                possible[3].observations_.size() == 2,
        "static dependencies");
    std::ifstream rows("Testing/Reference/note.csv");
    std::string   row;
    std::getline(rows, row);
    int count = 0;
    while (std::getline(rows, row))
    {
        std::ranges::replace(row, ',', ' ');
        std::istringstream input(row);
        double             initial = 0, amount = 0;
        std::string        final, date;
        std::size_t        id = 0;
        require(bool(input >> initial >> final >> id >> date >> amount), "fixture format");
        ts::fixings path{{first, initial}};
        if (final != "-")
        {
            path.emplace(last, ts::parse_number(final));
        }
        auto payments = ts::evaluate(note, path);
        require(payments.size() == 1, "unique redemption");
        auto& flow = payments.front();
        require(flow.payment_ == ts::payment{id, ts::parse_date(date), "A", "B", "EUR"} &&
                    std::abs(flow.amount_ - amount) < 1e-10,
            "note cash flow " + row);
        auto middle = ts::advance(note, first.date_, path);
        require(middle.due_.empty() && middle.missing_.empty(), "no premature payment");
        auto remaining = ts::requirements(middle.remaining_);
        if (final == "-")
        {
            require(remaining.size() == 1 && remaining[0].known_amount_ == 1080 &&
                        remaining[0].observations_.empty(),
                "early redemption");
        }
        else
        {
            require(remaining.size() == 3 && remaining[0].observations_.size() == 1 &&
                        remaining[0].observations_[0].key_ == last,
                "no future leak");
        }
        path.erase(first);
        auto end = ts::advance(middle.remaining_, ts::parse_date(date), path);
        require(end.due_ == payments && end.remaining_.empty(), "stepwise equals one-shot");
        require(ts::advance(end.remaining_, ts::parse_date(date), {}).due_.empty(), "no duplicate");
        rejects([&] { ts::advance(end.remaining_, first.date_, {}); }, "backwards");
        ++count;
    }
    require(count == 4, "all paths");
    rejects([&] { ts::evaluate(note, {}); }, "X@2028-01-05");
    auto blocked = ts::advance(note, last.date_, {{last, 55}});
    require(blocked.missing_ == std::vector{first} && blocked.due_.empty(),
        "only active inputs are requested");
    auto repaired = ts::advance(blocked.remaining_, ts::parse_date("2029-01-09"), {{first, 95}});
    require(repaired.due_.size() == 1 && repaired.due_[0].payment_.id_ == 3,
        "missing history recovered");
}

void examples()
{
    const ts::terms      parties{{"issuer", "A"}, {"holder", "B"}};
    const ts::fixing_key first{"X", ts::parse_date("2028-01-05")};
    auto                 bond  = ts::bind(example("Bond"), parties);
    auto                 flows = ts::evaluate(bond, {});
    require(flows.size() == 3 && flows[0].amount_ == 30 && flows[1].amount_ == 30 &&
                flows[2].amount_ == 1000,
        "two coupons and principal");
    auto fixed = ts::bind(example("FixedPayment"), {{"bank", "A"}, {"client", "B"}});
    require(ts::evaluate(fixed, {}).at(0).amount_ == 1000, "fixed");
    auto call   = ts::bind(example("EuropeanCall"),
          {{"bank", "A"}, {"client", "B"}, {"index", "X"}, {"strike", "90"}});
    auto before = ts::advance(call, first.date_, {{first, 110}});
    require(!before.remaining_.empty() && before.missing_.empty(), "publication lag");
    auto published = ts::advance(before.remaining_, ts::parse_date("2028-01-06"), {});
    require(published.missing_ == std::vector{first}, "future history ignored");
    require(ts::evaluate(call, {{first, 90}}).empty(), "at strike");
    require(ts::evaluate(call, {{first, 110}}).at(0).amount_ == 20, "in the money");
}

ts::script snippet(const std::string& body)
{
    return ts::parse(
        "language 1 trade Test(a: Party,b: Party,x: Index){\n" + body + "}", "test.trade");
}
void semantics()
{
    const ts::fixing_key first{"X", ts::parse_date("2028-01-05")};
    const ts::terms      inputs{{"a", "A"}, {"b", "B"}, {"x", "X"}};
    const std::string    pay      = "pay a -> b on 2028-01-07 amount EUR 1 ";
    auto                 combined = ts::bind(
        snippet(pay + pay + "if observe(x,2028-01-05) > 0 then " + pay + "else " + pay + "/ 0 end"),
        inputs);
    auto partial = ts::advance(combined, ts::parse_date("2028-01-07"), {});
    require(partial.due_.size() == 2 &&
                partial.due_[0].payment_.id_ != partial.due_[1].payment_.id_ &&
                partial.missing_.size() == 1,
        "independent duplicates");
    require(ts::evaluate(partial.remaining_, {{first, 1}}).size() == 1,
        "inactive branch not evaluated");
    rejects([&] { ts::evaluate(combined, {{first, 0}}); }, "division by zero");
    rejects([&] { ts::evaluate(combined, {{first, std::numeric_limits<double>::infinity()}}); },
        "non-finite");
    auto nested = ts::bind(
        snippet("if true then if false then empty else " + pay + "* (2 + 3 * 4) end end"), inputs);
    require(ts::evaluate(nested, {}).at(0).amount_ == 14, "nesting and precedence");
    auto retained =
        ts::bind(snippet(pay + "* (observe(x,2028-01-05) + observe(x,2028-01-06))"), inputs);
    auto first_step = ts::advance(retained, first.date_, {{first, 2}});
    require(ts::evaluate(first_step.remaining_, {{{"X", ts::parse_date("2028-01-06")}, 3}})
                    .at(0)
                    .amount_ == 5,
        "earlier fixing retained");
}
void swaps()
{
    auto      swap = example("FiveYearOIS");
    ts::terms inputs{{"bank", "A"}, {"client", "B"}};
    require(swap.is_swap(), "native template");
    rejects([&] { ts::bind(swap, inputs); }, "Instruments adapter");
    rejects([&] { swap.bind_swap({{"bank", "A"}, {"client", "A"}}); }, "distinct");
    rejects([&] { snippet("if true then swap() end"); }, "expected pay");
}
void diagnostics()
{
    const ts::terms parties{{"issuer", "A"}, {"holder", "B"}};
    const ts::terms note_inputs{
        {"issuer", "A"}, {"holder", "B"}, {"initial", "100"}, {"index", "X"}};
    const std::string pay = "pay a -> b on 2028-01-07 amount ";
    rejects([&] { snippet(pay + "EUR 4 + USD 1"); }, "currencies");
    rejects([&] { snippet("if false then " + pay + "42 end"); }, "money");
    rejects([&] { snippet(pay + "unknown"); }, "test.trade:2:");
    rejects([&] { snippet(pay + "EUR 2 * observe(x,2028-01-08)"); }, "2028-01-08");
    rejects([&] { snippet("if observe(x,2028-01-05,2028-01-08)>0 then " + pay + "EUR 1 end"); },
        "payment on 2028-01-07");
    rejects([&] { snippet("let x = 1 empty"); }, "duplicate");
    rejects([&] { snippet("if 1 then empty end"); }, "boolean");
    rejects([&] { snippet("pay x -> b on 2028-01-07 amount EUR 1"); }, "Party");
    rejects([&] { snippet(pay + "EUR 1 * observe(x,2028-01-05,2028-01-04)"); }, "precedes");
    rejects([&] { snippet("pay a -> b on 2027-02-29 amount EUR 1"); }, "invalid date");
    rejects([&] { snippet("pay a -> b on 2028-01-01 amount " + std::string(200, '(')); },
        "nesting limit");
    require(ts::iso_date(ts::parse_date("2028-02-29")) == "2028-02-29", "leap day");
    auto code = example("TwoDateNote");
    rejects([&] { ts::bind(code, parties); }, "missing parameter");
    auto inputs       = note_inputs;
    inputs["initial"] = "0";
    rejects([&] { ts::bind(code, inputs); }, "positive");
    inputs["initial"] = "nan";
    rejects([&] { ts::bind(code, inputs); }, "finite");
    inputs          = note_inputs;
    inputs["extra"] = "1";
    rejects([&] { ts::bind(code, inputs); }, "unexpected parameter");
}
}  // namespace

int main()
{
    try
    {
        note_scenarios();
        examples();
        semantics();
        swaps();
        diagnostics();
        std::cout << "Contract checks passed\n";
        return 0;
    }
    catch (const std::exception& e)
    {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
