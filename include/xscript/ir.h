// SPDX-FileCopyrightText: Copyright (c) 2026 XSigma

#pragma once

#include "xscript/xscript.h"

#include <cstdint>

/// Read-only, model-independent view of a bound or residual contract.
namespace xscript::ir
{
/// Raised when a field, operation or rule of the representation changes.
inline constexpr int kSchemaVersion = 3;

enum class value_type : std::uint8_t
{
    number,
    money,
    fx_rate,
    boolean
};

enum class operation : std::uint8_t
{
    constant,
    input,
    observe,
    add,
    subtract,
    multiply,
    divide,
    less,
    less_equal,
    greater,
    greater_equal,
    equal,
    not_equal,
    logical_and,
    logical_or,
    logical_not,
    minimum,
    maximum,
    absolute,
    clamp,
    exponential,
    logarithm,
    square_root,
    power,
    convert,
    inverse,
    select,  ///< condition, then, else; only the chosen branch is evaluated
    state    ///< the value of a state variable at an event boundary
};

enum class observable_kind : std::uint8_t
{
    index,  ///< untyped `language 1` Index
    equity,
    fx,
    rate,
    cms,
    external,
    exercise  ///< a party's decision on a date: 1 to exercise, 0 not to
};

/// Empty for a number. Money has a currency. An FX rate is units of
/// quote_currency_ per unit of currency_.
struct unit
{
    std::string currency_;
    std::string quote_currency_;
    bool        operator==(const unit&) const = default;
};

struct observable
{
    observable_kind kind_ = observable_kind::index;
    std::string     id_;
    std::string     currency_;
    std::string     quote_currency_;
    std::string     tenor_;
    std::string     category_;  ///< external only
    /// Canonical identity, also used as fixing_key::index_. For `index` it is id_.
    std::string key() const;
    bool        operator==(const observable&) const = default;
};

struct source_span
{
    std::uint32_t line_                                = 0;
    std::uint32_t column_                              = 0;
    std::uint32_t end_line_                            = 0;
    std::uint32_t end_column_                          = 0;  ///< one past the last character
    bool          operator==(const source_span&) const = default;
};

struct node
{
    operation                  op_   = operation::constant;
    value_type                 type_ = value_type::number;
    unit                       unit_;
    double                     value_ = 0;  ///< constant and input
    std::vector<std::size_t>   operands_;   ///< each smaller than this node's index
    std::optional<std::size_t> slot_;       ///< observe
    std::string                parameter_;  ///< input
    source_span                span_;
};

/// One observation the contract may read. Kernels address it by its index.
struct slot
{
    observable            observable_;
    day                   fixing_{};
    day                   available_{};
    std::optional<double> known_;  ///< stored for this key, even if this use publishes later
    fixing_key            key() const { return {observable_.key(), fixing_}; }
};

struct condition
{
    std::size_t node_     = 0;
    bool        expected_ = true;
};

struct payment_rule
{
    payment                payment_;
    std::size_t            amount_ = 0;
    std::vector<condition> conditions_;       ///< tested in order, stopping at the first failure
    std::uint32_t          instruction_ = 0;  ///< position of the pay clause in the source
    std::uint32_t          occurrence_  = 0;  ///< 0 outside events
};

struct state_variable
{
    std::string name_;
    value_type  type_ = value_type::number;
    unit        unit_;
};

/// One dated event. For each state variable, the node holding its value before
/// and after the event, when an unpaid obligation can still reach it.
struct event
{
    day                                     date_{};
    std::uint32_t                           occurrence_ = 0;
    std::string                             label_;
    std::vector<std::optional<std::size_t>> before_;
    std::vector<std::optional<std::size_t>> after_;
    std::vector<std::size_t>                payment_ids_;  ///< unpaid ones
};

struct contract_ir
{
    int                         schema_version_ = kSchemaVersion;
    std::string                 name_;
    int                         language_ = 1;
    std::optional<day>          through_;
    std::vector<node>           nodes_;
    std::vector<slot>           slots_;
    std::vector<payment_rule>   payments_;
    std::vector<state_variable> states_;
    std::vector<event>          events_;  ///< in execution order
};

/// Supplies observed or simulated values. XScript never produces them.
class observation_provider
{
public:
    virtual ~observation_provider() = default;
    /// The value in the units of slot.observable_, or nothing if unknown.
    virtual std::optional<double> value(const slot& request) const = 0;
};

/// The part of the contract its unpaid obligations can still reach.
contract_ir inspect(const contract& trade);
/// Throws diagnostic if indices, types, units or the schema version are invalid.
void validate(const contract_ir& representation);
/// Canonical text. Source positions are left out.
std::string dump(const contract_ir& representation);
/// 64-bit FNV-1a of dump(). A cache and comparison key, not a cryptographic digest.
std::string fingerprint(const contract_ir& representation);
/// Ask the provider once for each fixing published by the cutoff. The result is
/// the history argument of advance, advance_strict or evaluate.
fixings supply(const contract& trade, const observation_provider& provider, day through);
}  // namespace xscript::ir
