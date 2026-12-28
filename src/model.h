// SPDX-FileCopyrightText: Copyright (c) 2026 XSigma

#pragma once
#include "xscript/xscript.h"
#include <cstdint>

namespace xscript::detail
{
using node_id = std::size_t;
enum class kind : std::uint8_t
{
    NUMBER,
    MONEY,
    BOOLEAN,
    PARTY,
    INDEX,
    POSITIVE_NUMBER
};
enum class op : std::uint8_t
{
    CONSTANT,
    INPUT,
    OBSERVE,
    ADD,
    SUBTRACT,
    MULTIPLY,
    DIVIDE,
    LT,
    LE,
    GT,
    GE,
    EQ,
    NE
};
struct expression
{
    op          op_;
    kind        type_;
    std::string location_;
    std::string currency_;
    std::string name_;
    double      value_     = 0;
    day         fixing_    = day::min();
    day         available_ = day::min();
    node_id     left_      = 0;
    node_id     right_     = 0;
    unsigned    depth_     = 1;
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
};
struct program
{
    std::optional<swap_terms>   swap_;
    std::string                 name_;
    std::map<std::string, kind> parameters_;
    std::vector<expression>     nodes_;
    std::vector<obligation>     payments_;
};
struct state
{
    std::shared_ptr<const program> code_;
    terms                          terms_;
    std::map<std::string, double>  numbers_;
    std::vector<obligation>        active_;
    fixings                        known_;
    day                            through_ = day::min();
};
}  // namespace xscript::detail
