// SPDX-FileCopyrightText: Copyright (c) 2026 XSigma

#pragma once

// Numerical ABI shared by the block interpreter and generated C++. Plain data
// only: generated sources include this header and nothing else from XScript.
#include <cmath>
#include <cstddef>
#include <cstdint>

// The same source builds for the host and, through nvcc or NVRTC, for a device.
#ifdef __CUDACC__
#define XSCRIPT_HD __host__ __device__
#else
#define XSCRIPT_HD
#endif

namespace xscript::kernel
{
/// Raised when a structure or an operator here changes meaning.
inline constexpr int kAbiVersion = 3;

inline constexpr std::uint32_t kNoSlot = 0xffffffffU;

enum class status_code : std::uint8_t
{
    ok,
    missing_fixing,  ///< index is the observation slot
    // The index of every code below is the register that failed.
    division_by_zero,
    clamp_bounds,
    log_non_positive,
    sqrt_negative,
    non_finite_result,
    non_finite_fixing,
    non_positive_fx,
    invalid_decision
};

struct path_status
{
    status_code   code_  = status_code::ok;
    std::uint32_t index_ = 0;
};

/// Scratch for one thread, sized for one kernel. `stamp` must start at zero.
struct workspace_view
{
    double*        value_;  ///< one per register
    std::uint32_t* stamp_;  ///< one per register
    std::uint32_t* stack_;  ///< one per register
    std::uint32_t* epoch_;
};

struct condition_view
{
    std::uint32_t register_;
    std::uint8_t  expected_;
};

/// One possible payment: conditions[begin_, end_) in order, then amount_.
struct output_view
{
    std::uint32_t amount_;
    std::uint32_t begin_;
    std::uint32_t end_;
};

/// Observation values are contiguous per slot: values[slot * paths + path].
/// amounts and paid use the same layout per output.
struct batch_view
{
    std::size_t           paths_;
    std::size_t           registers_;
    const double*         params_;
    const double*         values_;
    const std::uint8_t*   present_;
    const output_view*    outputs_;
    std::size_t           output_count_;
    const condition_view* conditions_;
    double*               amounts_;
    std::uint8_t*         paid_;
    path_status*          status_;
};

/// State of one path. A value that depends on an absent observation is NaN. All
/// other values are finite, because an operator that would produce anything else
/// fails the path.
struct context
{
    const batch_view* batch_;
    double*           value_;
    std::uint32_t*    stamp_;
    std::uint32_t     epoch_;
    std::size_t       path_;
    std::uint32_t     depth_   = 0;
    std::uint32_t*    stack_   = nullptr;
    path_status       error_   = {};
    std::uint32_t     missing_ = kNoSlot;

    XSCRIPT_HD bool failed() const { return error_.code_ != status_code::ok; }
    XSCRIPT_HD bool ready(std::uint32_t id) const { return stamp_[id] == epoch_; }
    XSCRIPT_HD void set(std::uint32_t id, double value)
    {
        value_[id] = value;
        stamp_[id] = epoch_;
    }
    /// Ask for a shared register before going on.
    void              need(std::uint32_t id) { stack_[depth_++] = id; }
    XSCRIPT_HD double fail(status_code code, std::uint32_t index)
    {
        error_ = {code, index};
        return unknown_value();
    }
    XSCRIPT_HD static double unknown_value() { return __builtin_nan(""); }
};

XSCRIPT_HD inline bool unknown(double x)
{
    return std::isnan(x);
}

XSCRIPT_HD inline double checked(context& c, std::uint32_t id, double result)
{
    return std::isfinite(result) ? result : c.fail(status_code::non_finite_result, id);
}

XSCRIPT_HD inline double load(context& c, std::uint32_t id, std::uint32_t slot, bool fx)
{
    const auto at = slot * c.batch_->paths_ + c.path_;
    if (c.batch_->present_[at] == 0)
    {
        c.missing_ = slot < c.missing_ ? slot : c.missing_;
        return context::unknown_value();
    }
    const double x = c.batch_->values_[at];
    if (!std::isfinite(x))
    {
        return c.fail(status_code::non_finite_fixing, id);
    }
    return fx && x <= 0 ? c.fail(status_code::non_positive_fx, id) : x;
}

XSCRIPT_HD inline double load_decision(context& c, std::uint32_t id, std::uint32_t slot)
{
    const double x = load(c, id, slot, false);
    return unknown(x) || x == 0 || x == 1 ? x : c.fail(status_code::invalid_decision, id);
}

#define XSCRIPT_KERNEL_BINARY(name, expression)                                                    \
    inline double name(context& c, std::uint32_t id, double x, double y)                           \
    {                                                                                              \
        if (unknown(x) || unknown(y))                                                              \
        {                                                                                          \
            return context::unknown_value();                                                       \
        }                                                                                          \
        return checked(c, id, expression);                                                         \
    }
XSCRIPT_KERNEL_BINARY(add, x + y)
XSCRIPT_KERNEL_BINARY(subtract, x - y)
XSCRIPT_KERNEL_BINARY(multiply, x* y)
XSCRIPT_KERNEL_BINARY(less, x < y ? 1.0 : 0.0)
XSCRIPT_KERNEL_BINARY(less_equal, x <= y ? 1.0 : 0.0)
XSCRIPT_KERNEL_BINARY(greater, x > y ? 1.0 : 0.0)
XSCRIPT_KERNEL_BINARY(greater_equal, x >= y ? 1.0 : 0.0)
XSCRIPT_KERNEL_BINARY(equal, x == y ? 1.0 : 0.0)
XSCRIPT_KERNEL_BINARY(not_equal, x != y ? 1.0 : 0.0)
XSCRIPT_KERNEL_BINARY(minimum, y < x ? y : x)
XSCRIPT_KERNEL_BINARY(maximum, x < y ? y : x)
XSCRIPT_KERNEL_BINARY(power, std::pow(x, y))
#undef XSCRIPT_KERNEL_BINARY

XSCRIPT_HD inline double divide(context& c, std::uint32_t id, double x, double y)
{
    if (unknown(x) || unknown(y))
    {
        return context::unknown_value();
    }
    return y == 0 ? c.fail(status_code::division_by_zero, id) : checked(c, id, x / y);
}

XSCRIPT_HD inline double inverse(context& c, std::uint32_t id, double x)
{
    return divide(c, id, 1.0, x);
}

XSCRIPT_HD inline double clamp(context& c, std::uint32_t id, double x, double low, double high)
{
    if (unknown(x) || unknown(low) || unknown(high))
    {
        return context::unknown_value();
    }
    if (low > high)
    {
        return c.fail(status_code::clamp_bounds, id);
    }
    return x < low ? low : (high < x ? high : x);
}

XSCRIPT_HD inline double logical_not(double x)
{
    return unknown(x) ? x : (x == 0 ? 1.0 : 0.0);
}

XSCRIPT_HD inline double absolute(double x)
{
    return std::fabs(x);
}

XSCRIPT_HD inline double exponential(context& c, std::uint32_t id, double x)
{
    return unknown(x) ? x : checked(c, id, std::exp(x));
}

XSCRIPT_HD inline double logarithm(context& c, std::uint32_t id, double x)
{
    if (unknown(x))
    {
        return x;
    }
    return x <= 0 ? c.fail(status_code::log_non_positive, id) : checked(c, id, std::log(x));
}

XSCRIPT_HD inline double square_root(context& c, std::uint32_t id, double x)
{
    if (unknown(x))
    {
        return x;
    }
    return x < 0 ? c.fail(status_code::sqrt_negative, id) : checked(c, id, std::sqrt(x));
}

/// Evaluate a shared register. `block` computes one register, or calls need()
/// and returns so that it runs again once the other one is ready. No recursion.
template <class Block> XSCRIPT_HD double require(context& c, std::uint32_t root, Block& block)
{
    c.depth_ = 0;
    if (!c.ready(root))
    {
        c.need(root);
    }
    while (c.depth_ != 0 && !c.failed())
    {
        const auto id   = c.stack_[c.depth_ - 1];
        const auto held = c.depth_;
        block(c, id);
        if (c.depth_ == held)
        {
            --c.depth_;
        }
    }
    return c.failed() ? context::unknown_value() : c.value_[root];
}

/// One path, with its own scratch. `epoch` differs from every value already in
/// stamp. A path that fails or misses a fixing pays nothing.
template <class Block>
XSCRIPT_HD void run_path(const batch_view& batch,
    double*                                value,
    std::uint32_t*                         stamp,
    std::uint32_t*                         stack,
    std::uint32_t                          epoch,
    std::size_t                            path,
    Block&                                 block)
{
    context c{&batch, value, stamp, epoch, path};
    c.stack_ = stack;
    for (std::size_t k = 0; k < batch.output_count_; ++k)
    {
        const auto at      = k * batch.paths_ + path;
        const auto output  = batch.outputs_[k];
        batch.paid_[at]    = 0;
        batch.amounts_[at] = 0;
        bool active        = true;
        for (auto i = output.begin_; active && i < output.end_; ++i)
        {
            const auto   test = batch.conditions_[i];
            const double held = require(c, test.register_, block);
            active            = !unknown(held) && (held != 0) == (test.expected_ != 0);
        }
        if (active)
        {
            const double amount = require(c, output.amount_, block);
            if (!unknown(amount))
            {
                batch.paid_[at]    = 1;
                batch.amounts_[at] = amount;
            }
        }
        if (c.failed())
        {
            break;
        }
    }
    if (!c.failed() && c.missing_ != kNoSlot)
    {
        c.error_ = {status_code::missing_fixing, c.missing_};
    }
    batch.status_[path] = c.error_;
    if (c.failed())
    {
        for (std::size_t k = 0; k < batch.output_count_; ++k)
        {
            batch.paid_[k * batch.paths_ + path]    = 0;
            batch.amounts_[k * batch.paths_ + path] = 0;
        }
    }
}

/// Every path in turn on one thread. Paths are independent.
template <class Block> void run(const batch_view& batch, const workspace_view& space, Block block)
{
    for (std::size_t path = 0; path < batch.paths_; ++path)
    {
        if (++*space.epoch_ == 0)
        {
            for (std::size_t i = 0; i < batch.registers_; ++i)
            {
                space.stamp_[i] = 0;
            }
            *space.epoch_ = 1;
        }
        run_path(batch, space.value_, space.stamp_, space.stack_, *space.epoch_, path, block);
    }
}

/// The entry point every generated kernel exports.
using entry_point = void (*)(const batch_view*, const workspace_view*);
}  // namespace xscript::kernel
