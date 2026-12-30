// SPDX-FileCopyrightText: Copyright (c) 2026 XSigma

#pragma once

#include <chrono>
#include <compare>
#include <cstddef>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace xscript
{
using day = std::chrono::sys_days;
day         parse_date(std::string_view text);
std::string iso_date(day date);
double      parse_number(std::string_view text);

class diagnostic : public std::runtime_error
{
public:
    using std::runtime_error::runtime_error;
};

struct fixing_key
{
    std::string index_;
    day         date_;
    auto        operator<=>(const fixing_key&) const = default;
};
using fixings = std::map<fixing_key, double>;
using terms   = std::map<std::string, std::string>;

struct observation
{
    fixing_key key_;
    day        available_;
    auto       operator<=>(const observation&) const = default;
};

struct payment
{
    std::size_t id_;
    day         date_;
    std::string payer_;
    std::string receiver_;
    std::string currency_;
    bool        operator==(const payment&) const = default;
};

struct cash_flow
{
    payment payment_;
    double  amount_;
    bool    operator==(const cash_flow&) const = default;
};

struct requirement
{
    payment                  payment_;
    std::vector<std::string> conditions_;
    std::vector<observation> observations_;
    std::optional<double>    known_amount_;
};

/// A published value that differs from the one a snapshot already stored.
struct fixing_conflict
{
    fixing_key key_;
    double     stored_;
    double     supplied_;
    bool       operator==(const fixing_conflict&) const = default;
};

/// Calendar arithmetic used to expand schedules at binding. XScript holds no
/// calendars. See xscript/datetime.h for the DateTime implementation.
class reference_data
{
public:
    virtual ~reference_data() = default;
    /// Business days from start to end, both included, ascending.
    virtual std::vector<day> business_days(std::string_view calendar, day start, day end) const = 0;
    /// Adjusted period end dates after start through end, ascending. rule is a
    /// calendar, meaning modified following, or "<convention>,<calendar>".
    virtual std::vector<day> periodic(
        std::string_view rule, day start, day end, std::string_view tenor) const = 0;
    /// date moved by count business days. Negative is earlier, zero adjusts.
    virtual day shift(std::string_view calendar, day date, int count) const = 0;
    /// date moved by a rule such as "MODFOLLOWING,EUTA" or "2BD,EUTA".
    virtual day adjust(std::string_view rule, day /*date*/) const
    {
        throw diagnostic("reference data cannot adjust by '" + std::string(rule) + "'");
    }
    /// Year fraction from start to end under a day count such as "ACT/360".
    virtual double year_fraction(std::string_view day_count, day /*start*/, day /*end*/) const
    {
        throw diagnostic("reference data has no day count '" + std::string(day_count) + "'");
    }
};

/// A contract state variable after the last event at or before the cutoff.
struct state_value
{
    std::string           name_;
    std::optional<double> value_;  ///< empty while it depends on a missing fixing
};

struct swap_leg
{
    std::string currency_;
    double      notional_;
    double      quote_;
};
struct swap_terms
{
    std::string           convention_;
    day                   start_;
    std::string           tenor_;
    std::vector<swap_leg> legs_;
    std::string           payer_;
    std::string           counterparty_;
};

namespace detail
{
struct program;
struct state;
}  // namespace detail
struct advancement;
struct trade_record;
class contract;
namespace ir
{
struct contract_ir;
contract_ir inspect(const contract&);
}  // namespace ir
class script
{
public:
    std::string_view name() const;
    bool             is_swap() const;
    swap_terms       bind_swap(const terms& inputs) const;

private:
    explicit script(std::shared_ptr<const detail::program> code);
    std::shared_ptr<const detail::program> code_;
    friend script                          parse(std::string_view, std::string);
    friend contract                        bind(const script&, const terms&);
    friend contract                        bind(const script&, const terms&, const reference_data&);
};

/// Parse and statically check all branches, including observation availability.
script parse(std::string_view source, std::string file = "<input>");

/// One observation the evaluation actually read. No value: missing, or not yet
/// published by the cutoff.
struct traced_read
{
    observation           observation_;
    std::optional<double> value_;
};
struct traced_condition
{
    std::string         text_;
    bool                expected_;
    std::optional<bool> value_;  ///< empty while undecided
};
struct traced_payment
{
    payment                       payment_;
    std::string                   location_;    ///< source position of the pay clause
    std::vector<traced_condition> conditions_;  ///< up to the first that fails or blocks
    std::vector<traced_read>      reads_;
    std::optional<double>         amount_;  ///< only if every condition holds
};
struct traced_state
{
    std::string           name_;
    std::optional<double> before_;
    std::optional<double> after_;
};
struct traced_event
{
    day                       date_;
    std::string               label_;
    std::vector<traced_read>  reads_;  ///< what the state changes read
    std::vector<traced_state> states_;
};
struct explanation
{
    std::vector<traced_payment> payments_;  ///< unpaid at the start, in source order
    std::vector<traced_event>   events_;    ///< dated at or before the cutoff
};

class contract
{
public:
    bool empty() const;

private:
    explicit contract(std::shared_ptr<const detail::state> data);
    std::shared_ptr<const detail::state> data_;
    friend contract                      bind(const script&, const terms&);
    friend contract                      bind(const script&, const terms&, const reference_data&);
    friend std::vector<state_value>      states(const contract&);
    friend std::vector<requirement>      requirements(const contract&);
    friend advancement                   advance(const contract&, day, const fixings&);
    friend std::vector<fixing_conflict>  find_conflicts(const contract&, day, const fixings&);
    friend std::vector<cash_flow>        advance(trade_record&, day, const fixings&);
    friend ir::contract_ir               ir::inspect(const contract&);
    friend explanation                   explain(const contract&, day, const fixings&);
};

struct advancement
{
    std::vector<cash_flow>  due_;
    contract                remaining_;
    std::vector<fixing_key> missing_;
};

contract bind(const script& source, const terms& inputs);
/// For contracts whose schedules or date lags need calendars.
contract bind(const script& source, const terms& inputs, const reference_data& calendars);
/// Empty for a contract without events. `alive` is false once terminated.
std::vector<state_value> states(const contract& trade);
std::vector<requirement> requirements(const contract& trade);
/// Inclusive cutoff. Missing published values block only dependent obligations.
/// Continue from remaining_ to avoid emitting a payment twice.
advancement advance(const contract& trade, day through, const fixings& history);
/// Values that advance() would ignore at this cutoff because trade already stores a
/// different one. Ordered by key. Throws if the cutoff moves backwards.
std::vector<fixing_conflict> find_conflicts(
    const contract& trade, day through, const fixings& history);
/// advance(), except that any conflict throws a diagnostic. To correct history,
/// replay the original booking and reconcile payments already emitted.
advancement            advance_strict(const contract& trade, day through, const fixings& history);
std::vector<cash_flow> evaluate(const contract& trade, const fixings& scenario);
/// How advance() decides each unpaid obligation at this cutoff. Read only: the
/// same inputs and failures as advance, and no inactive branch is evaluated.
/// A diagnostic view, not a stable trace format.
explanation explain(const contract& trade, day through, const fixings& history);
}  // namespace xscript
