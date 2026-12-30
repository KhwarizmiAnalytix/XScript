// SPDX-FileCopyrightText: Copyright (c) 2026 XSigma

#pragma once
#include "xscript/ir.h"
#include <cstdint>
#include <span>

namespace xscript::detail
{
using node_id = std::size_t;
using op      = ir::operation;
using ir::value_type;

/// Declared parameter type.
enum class kind : std::uint8_t
{
    NUMBER,
    POSITIVE_NUMBER,
    PARTY,
    INDEX,
    INTEGER,
    BOOLEAN,
    DATE,
    TENOR,
    CURRENCY,
    MONEY,
    FX_VALUE,
    CALENDAR,
    BUSINESS_DAY_CONVENTION,
    DAY_COUNT,
    EQUITY,
    FX_PAIR,
    RATE_INDEX,
    CMS_RATE,
    EXTERNAL
};
struct parameter
{
    kind type_;
    // A literal, or the name of a Currency or Tenor parameter.
    std::string currency_{};
    std::string quote_{};
    std::string tenor_{};
    std::string category_{};
};
struct expression
{
    op              op_;
    value_type      type_;
    std::string     location_{};
    ir::unit        unit_{};
    std::string     name_{};
    double          value_     = 0;
    day             fixing_    = day::min();
    day             available_ = day::min();
    node_id         args_[3]{};
    unsigned        arity_ = 0;
    unsigned        depth_ = 1;
    ir::source_span span_{};
};
// Date parameter names of one observation, resolved by bind.
struct date_refs
{
    node_id     node_;
    std::string fixing_;
    std::string available_;
};
struct guard
{
    node_id     test_;
    bool        expected_;
    std::string text_;
};
struct obligation
{
    payment            payment_;
    node_id            amount_;
    std::vector<guard> guards_;
    std::string        date_ref_{};
    std::string        location_{};
    // occurrence_ is 0 outside event blocks.
    std::uint32_t instruction_ = 0;
    std::uint32_t occurrence_  = 0;
};
struct state_variable
{
    std::string name_;
    value_type  type_;
    ir::unit    unit_{};
};
// One expansion of an `on` block.
struct event
{
    day                      date_;
    std::uint32_t            occurrence_;
    std::string              label_;
    std::vector<node_id>     before_;  // one per state variable
    std::vector<node_id>     after_;
    std::vector<std::size_t> payments_;  // payment ids
};
struct program
{
    std::optional<swap_terms>        swap_;
    std::string                      name_;
    int                              language_ = 1;
    std::map<std::string, parameter> parameters_;
    std::vector<expression>          nodes_;
    std::vector<obligation>          payments_;
    std::vector<date_refs>           date_refs_;
    std::vector<state_variable>      states_;  // the first one is `alive`
    std::vector<event>               events_;
    // Set when bind must expand the source again with the booking's dates.
    bool        dynamic_ = false;
    std::string source_;
    std::string file_;
};
struct state
{
    std::shared_ptr<const program> code_;
    std::map<std::string, double>  numbers_;
    // Bound identity of each observable parameter.
    std::shared_ptr<const std::map<std::string, ir::observable>> observables_;
    std::vector<obligation>                                      active_;
    fixings                                                      known_;
    day                                                          through_ = day::min();
};

// What bind knows and parse does not.
struct booking
{
    const terms&          inputs_;
    const reference_data* calendars_;
};
program parse_program(std::string_view source, const std::string& file, const booking* bound);

struct typed
{
    value_type type_;
    ir::unit   unit_{};
    bool       operator==(const typed&) const = default;
};
/// The result type of an operator, or nothing if the operands are incompatible.
/// constant, input and observe have no operands and are not handled.
std::optional<typed> result_type(op operation, std::span<const typed> args);
/// Operand count, 0 for leaves.
unsigned arity(op operation);
bool     is_currency(std::string_view word);
}  // namespace xscript::detail
