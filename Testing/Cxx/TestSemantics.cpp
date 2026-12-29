// SPDX-FileCopyrightText: Copyright (c) 2026 XSigma

// Regression fixtures for the version 1 invariants in docs/semantics.md.

#include "TestSupport.h"

#include <cmath>
#include <exception>
#include <limits>
#include <vector>

namespace ts = xscript;
using ts::testing::booking_terms;
using ts::testing::on;
using ts::testing::rejects;
using ts::testing::require;
using ts::testing::snippet;

namespace
{
std::string pay_clause()
{
    return "pay a -> b on 2028-01-10 amount EUR 1 ";
}

// Redeems 1080 when the fixing reaches 100, otherwise 1000.
ts::contract threshold()
{
    return ts::bind(snippet("if observe(x,2028-01-05) >= 100 then " + pay_clause() +
                            "* 1080 else " + pay_clause() + "* 1000 end"),
        booking_terms());
}

ts::fixing_key first_key()
{
    return {"X", on("2028-01-05")};
}

void conflicting_history()
{
    auto booking = threshold();
    auto stored  = ts::advance(booking, on("2028-01-05"), {{first_key(), 100}}).remaining_;
    const ts::fixings corrected{{first_key(), 95}};

    // Version 1 keeps the first value.
    auto ignored = ts::advance(stored, on("2028-01-10"), corrected);
    require(ignored.due_.at(0).amount_ == 1080, "first stored value wins");

    auto found = ts::find_conflicts(stored, on("2028-01-10"), corrected);
    require(found == std::vector{ts::fixing_conflict{first_key(), 100, 95}}, "conflict reported");
    rejects([&] { ts::advance_strict(stored, on("2028-01-10"), corrected); },
        "conflicting fixing X@2028-01-05: stored 100, supplied 95 (1 in total)");

    // Rejection leaves the snapshot usable, and repeating a value is not a conflict.
    require(
        ts::find_conflicts(stored, on("2028-01-10"), {{first_key(), 100}}).empty(), "same value");
    auto strict = ts::advance_strict(stored, on("2028-01-10"), {{first_key(), 100}});
    require(strict.due_ == ignored.due_, "strict matches advance");

    // Correction is a replay of the original booking.
    require(ts::advance_strict(booking, on("2028-01-10"), corrected).due_.at(0).amount_ == 1000,
        "replay with corrected history");

    // A paid contract still remembers what it was paid on.
    require(ts::find_conflicts(ignored.remaining_, on("2028-01-10"), corrected).size() == 1,
        "conflict after payment");
    rejects([&] { ts::find_conflicts(stored, on("2028-01-04"), corrected); }, "backwards");

    // The smallest possible correction is still visible, and printed exactly.
    rejects(
        [&]
        {
            ts::advance_strict(
                stored, on("2028-01-10"), {{first_key(), std::nextafter(100.0, 0.0)}});
        },
        "supplied 99.99999999999999 ");

    const double nan = std::numeric_limits<double>::quiet_NaN();
    auto         bad = ts::advance(booking, on("2028-01-04"), {}).remaining_;
    auto         both =
        snippet("if false then " + pay_clause() + "* observe(x,2028-01-05) end " + pay_clause());
    auto kept = ts::advance(ts::bind(both, booking_terms()), on("2028-01-05"), {{first_key(), nan}})
                    .remaining_;
    require(ts::find_conflicts(kept, on("2028-01-05"), {{first_key(), nan}}).empty(), "NaN replay");
    rejects([&] { ts::evaluate(bad, {{first_key(), nan}}); }, "non-finite fixing");
}

void conflict_order()
{
    const ts::fixing_key later{"X", on("2028-01-06")};
    auto                 trade =
        ts::bind(snippet(pay_clause() + "* (observe(x,2028-01-06) + " + "observe(x,2028-01-05))"),
            booking_terms());
    auto half = ts::advance(trade, on("2028-01-06"), {{later, 2}, {first_key(), 1}});
    auto found =
        ts::find_conflicts(half.remaining_, on("2028-01-06"), {{later, 4}, {first_key(), 3}});
    require(
        found.size() == 2 && found[0].key_ == first_key() && found[1].key_ == later, "key order");
}

// One fixing identity is (index, date). A publication date gates one use of it.
void publication_assumptions()
{
    const std::string early = "pay a -> b on 2028-01-10 amount EUR 1 * observe(x,2028-01-05) ";
    const std::string late =
        "pay a -> b on 2028-01-10 amount EUR 2 * observe(x,2028-01-05,2028-01-07) ";
    for (const auto& body : {early + late, late + early})
    {
        auto trade = ts::bind(snippet(body), booking_terms());
        auto rows  = ts::requirements(trade);
        require(rows.size() == 2 && rows[0].observations_.at(0).available_ !=
                                        rows[1].observations_.at(0).available_,
            "both declarations visible");

        auto before = ts::advance(trade, on("2028-01-06"), {{first_key(), 10}});
        require(before.missing_.empty(), "later use waits");
        auto after = ts::advance(before.remaining_, on("2028-01-10"), {{first_key(), 99}});
        require(after.due_.size() == 2, "both paid");
        for (const auto& flow : after.due_)
        {
            require(flow.amount_ ==
                        (flow.payment_.id_ == (body.starts_with(early) ? 1U : 2U) ? 10 : 20),
                "one value per fixing identity");
        }
        rejects([&]
            { ts::advance_strict(before.remaining_, on("2028-01-10"), {{first_key(), 99}}); },
            "conflicting fixing");
    }

    // Two parameters bound to one index share the identity.
    auto aliased = ts::bind(ts::parse("language 1 trade T(a: Party,b: Party,x: Index,y: Index){"
                                      "pay a -> b on 2028-01-10 amount EUR 1 * "
                                      "(observe(x,2028-01-05) - observe(y,2028-01-05))}"),
        {{"a", "A"}, {"b", "B"}, {"x", "X"}, {"y", "X"}});
    require(ts::evaluate(aliased, {{first_key(), 7}}).at(0).amount_ == 0, "shared identity");
}

void branch_laziness()
{
    // Neither the missing fixing nor the division in the dead branch is touched.
    auto trade = ts::bind(snippet("if observe(x,2028-01-05) >= 1 then " + pay_clause() + " else " +
                                  pay_clause() + "* observe(x,2028-01-06) / 0 end"),
        booking_terms());
    require(ts::evaluate(trade, {{first_key(), 1}}).size() == 1, "dead branch ignored");
    auto open = ts::advance(trade, on("2028-01-10"), {{first_key(), 1}});
    require(open.missing_.empty() && open.remaining_.empty(), "no inactive requirement");

    // Before the guard resolves, nothing behind it is evaluated or reported missing.
    auto waiting = ts::advance(trade, on("2028-01-10"), {});
    require(waiting.missing_ == std::vector{first_key()}, "only the guard is missing");

    // Zero is a payment. A branch not taken is no payment.
    auto zero = ts::bind(
        snippet(pay_clause() + "* 0 if false then " + pay_clause() + " end"), booking_terms());
    auto paid = ts::evaluate(zero, {});
    require(paid.size() == 1 && paid[0].amount_ == 0, "zero is not absent");

    // Constants determined at booking are evaluated, and rejected, by bind.
    rejects([&] { ts::bind(snippet(pay_clause() + "/ 0"), booking_terms()); }, "division by zero");
}

void late_fixings()
{
    auto trade   = threshold();
    auto blocked = ts::advance(trade, on("2028-01-10"), {});
    require(blocked.due_.empty() && blocked.missing_ == std::vector{first_key()}, "blocked");
    // Same cutoff, value arrives late.
    auto repaired = ts::advance(blocked.remaining_, on("2028-01-10"), {{first_key(), 100}});
    require(repaired.due_.size() == 1 && repaired.due_[0].amount_ == 1080, "late fixing");
    require(repaired.due_[0].payment_.date_ == on("2028-01-10"), "contractual date is kept");
}

void exact_barriers()
{
    auto note   = ts::bind(snippet("let w = observe(x,2028-01-05) / 100 "
                                   "if w >= 1 then " +
                                 pay_clause() + "* 3 else if w < 0.60 then " + pay_clause() +
                                 "* 1 else " + pay_clause() + "* 2 end"),
        booking_terms());
    auto branch = [&](double fixing)
    { return ts::evaluate(note, {{first_key(), fixing}}).at(0).amount_; };
    require(branch(100) == 3 && branch(std::nextafter(100.0, 0.0)) == 2, "upper barrier");
    require(branch(60) == 2, "lower barrier");
    // The barrier applies to the computed ratio: one step below 60 rounds onto 0.60.
    const double below = std::nextafter(60.0, 0.0);
    require(branch(below) == 2 && branch(std::nextafter(below, 0.0)) == 1, "ratio rounding");

    // No tolerance is applied to comparisons.
    auto sum = ts::bind(
        snippet("if 0.1 + 0.2 == 0.3 then " + pay_clause() + " else " + pay_clause() + "* 2 end"),
        booking_terms());
    require(ts::evaluate(sum, {}).at(0).amount_ == 2, "exact binary comparison");
}

void payment_ids_and_pending()
{
    // IDs follow source order, including dead branches, and survive reduction.
    auto trade = ts::bind(snippet("if false then " + pay_clause() + " end " +
                                  "pay a -> b on 2028-01-20 amount EUR 5 " +
                                  "pay a -> b on 2028-01-07 amount EUR 1 * observe(x,2028-01-05)"),
        booking_terms());
    auto rows  = ts::requirements(trade);
    require(rows.size() == 2 && rows[0].payment_.id_ == 2 && rows[1].payment_.id_ == 3,
        "source order ids");

    auto known = ts::advance(trade, on("2028-01-05"), {{first_key(), 4}});
    auto left  = ts::requirements(known.remaining_);
    require(known.due_.empty() && left.size() == 2 && left[1].known_amount_ == 4,
        "known amount stays pending");

    auto first = ts::advance(known.remaining_, on("2028-01-07"), {});
    require(first.due_.size() == 1 && first.due_[0].payment_.id_ == 3, "earlier date first");
    require(ts::requirements(first.remaining_).at(0).payment_.id_ == 2, "later stays pending");

    // Alternative futures of one snapshot do not affect each other.
    auto again = ts::advance(known.remaining_, on("2028-01-20"), {});
    require(again.due_.size() == 2 && again.due_[0].payment_.id_ == 3 &&
                again.due_[1].payment_.id_ == 2 && again.remaining_.empty(),
        "immutable snapshot, date order");
    auto oneshot = ts::advance(trade, on("2028-01-20"), {{first_key(), 4}});
    require(oneshot.due_ == again.due_, "stepwise equals one-shot");
}
}  // namespace

int main()
{
    try
    {
        conflicting_history();
        conflict_order();
        publication_assumptions();
        branch_laziness();
        late_fixings();
        exact_barriers();
        payment_ids_and_pending();
        std::cout << "Semantic regressions passed\n";
        return 0;
    }
    catch (const std::exception& e)
    {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
