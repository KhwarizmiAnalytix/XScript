// SPDX-FileCopyrightText: Copyright (c) 2026 XSigma

#pragma once

#include "xscript/ir.h"
#include "xscript/kernel.h"

#include <span>

/// The numerical form of the unpaid part of a contract, for evaluating many
/// complete paths. It is derived from the contract IR and never replaces it.
namespace xscript::exec
{
enum class opcode : std::uint8_t
{
    constant,        ///< dst = constant_
    parameter,       ///< dst = params[a]
    load,            ///< dst = slot a; b is 1 for an FX rate, 2 for a decision
    need,            ///< dst = shared register a, computing its block first
    apply,           ///< dst = op_ applied to a, b, c
    move,            ///< dst = a
    jump,            ///< go to target_
    jump_if_false,   ///< go to target_ when a is zero
    jump_if_true,    ///< go to target_ when a is not zero
    jump_if_unknown  ///< go to target_ when a is NaN
};

struct instruction
{
    opcode        code_     = opcode::constant;
    ir::operation op_       = ir::operation::constant;  ///< apply
    std::uint32_t dst_      = 0;
    std::uint32_t a_        = 0;
    std::uint32_t b_        = 0;
    std::uint32_t c_        = 0;
    std::uint32_t target_   = 0;  ///< always a later instruction, or the end
    double        constant_ = 0;
};

/// Computes register_ once per path. Only blocks and apply can fail a path.
struct block
{
    std::uint32_t            register_ = 0;
    std::vector<instruction> code_;
};

/// Registers are the node numbers of the contract IR it was lowered from.
struct executable
{
    std::size_t                         registers_ = 0;
    std::vector<block>                  blocks_;  ///< ascending register_
    std::vector<double>                 params_;
    std::vector<std::string>            parameter_names_;
    std::vector<ir::slot>               slots_;
    std::vector<payment>                payments_;  ///< one per output
    std::vector<kernel::output_view>    outputs_;
    std::vector<kernel::condition_view> conditions_;
    std::vector<ir::source_span>        spans_;  ///< one per register
};

/// Lowers a validated representation. Throws diagnostic if it is too large.
executable lower(const ir::contract_ir& representation);
/// As lower(), with extra_registers also computed, for each path, into one output
/// apiece after the payments. Numbers, amounts and Booleans are all allowed, so
/// a backward method can read the state after an event.
executable lower(
    const ir::contract_ir& representation, std::span<const std::size_t> extra_registers);
/// lower(ir::inspect(trade)).
executable prepare(const contract& trade);
/// Throws diagnostic unless every register, slot and jump is in range and every
/// value is defined before it is read.
void        validate(const executable& program);
std::string dump(const executable& program);
/// Self-contained C++ apart from xscript/kernel.h. It holds no date, name or
/// booking value other than literals, so bookings of one shape share it.
std::string emit_cpp(const executable& program);

/// CUDA source for the same blocks: one thread per path. Each thread uses
/// registers_ entries of value_, stamp_ and stack_, so the workspace holds
/// registers_ * paths_ of each, and every pointer is a device pointer. Errors are
/// read back through describe(). XScript does not compile or launch it.
std::string emit_cuda(const executable& program);

struct path_batch
{
    std::size_t               paths_ = 0;
    std::vector<double>       values_;   ///< slot * paths_ + path
    std::vector<std::uint8_t> present_;  ///< same layout
    void                      set(std::size_t slot, std::size_t path, double value);
};

/// Every observation absent, apart from the values the contract already stores.
path_batch make_batch(const executable& program, std::size_t paths);
/// One path per scenario. Stored values take precedence, as in evaluate().
path_batch make_batch(const executable& program, std::span<const fixings> scenarios);

struct path_results
{
    std::size_t                      paths_ = 0;
    std::vector<double>              amounts_;  ///< output * paths_ + path
    std::vector<std::uint8_t>        paid_;     ///< an amount of zero can be paid
    std::vector<kernel::path_status> status_;
};

/// Reusable scratch and outputs. One per thread.
class workspace
{
public:
    path_results results_;

private:
    friend void         run(const executable&, const path_batch&, workspace&, kernel::entry_point);
    std::vector<double> value_;
    std::vector<std::uint32_t> stamp_;
    std::vector<std::uint32_t> stack_;
    std::uint32_t              epoch_ = 0;
};

/// Runs the blocks with the interpreter, or with a compiled entry point that was
/// built from emit_cpp(program).
void run(const executable& program,
    const path_batch&      batch,
    workspace&             space,
    kernel::entry_point    compiled = nullptr);

/// The message of a failed path, or an empty string.
std::string describe(const executable& program, const kernel::path_status& status);
/// The payments of one path in date order. Throws if the path failed.
std::vector<cash_flow> cash_flows(
    const executable& program, const path_results& results, std::size_t path);
}  // namespace xscript::exec
