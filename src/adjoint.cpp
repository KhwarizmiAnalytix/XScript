// SPDX-FileCopyrightText: Copyright (c) 2026 XSigma

#include "xscript/risk.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace xscript::pricing
{
namespace
{
using op = ir::operation;

constexpr std::size_t kChunk      = 1024;
constexpr std::size_t kMaxSamples = 20'000'000;

bool continuous(op code)
{
    switch (code)
    {
    case op::constant:
    case op::input:
    case op::observe:
    case op::add:
    case op::subtract:
    case op::multiply:
    case op::convert:
    case op::divide:
    case op::inverse:
    case op::minimum:
    case op::maximum:
    case op::absolute:
    case op::clamp:
    case op::exponential:
    case op::logarithm:
    case op::square_root:
    case op::power:
        return true;
    default:
        return false;
    }
}

// The nodes whose value moves with the market, checked to be differentiable.
std::vector<bool> active_nodes(const ir::contract_ir& contract)
{
    std::vector<bool> active(contract.nodes_.size());
    for (std::size_t i = 0; i < contract.nodes_.size(); ++i)
    {
        const auto& node = contract.nodes_[i];
        active[i]        = node.slot_ && !contract.slots_[*node.slot_].known_;
        for (auto operand : node.operands_)
        {
            active[i] = active[i] || active[operand];
        }
        if (active[i] && !continuous(node.op_))
        {
            throw diagnostic(
                "adjoint sensitivities need a payoff that is continuous in the market");
        }
    }
    for (const auto& rule : contract.payments_)
    {
        if (std::ranges::any_of(
                rule.conditions_, [&](const auto& test) { return active[test.node_]; }))
        {
            throw diagnostic("a payment condition depends on the market; bump instead");
        }
    }
    return active;
}

// Push the adjoint of one node on to its operands.
void reverse(const ir::node&                  node,
    double                                    result,
    double                                    bar,
    const std::function<double(std::size_t)>& value,
    std::vector<double>&                      adjoint)
{
    const auto& in  = node.operands_;
    const auto  add = [&](std::size_t i, double weight) { adjoint[in[i]] += bar * weight; };
    switch (node.op_)
    {
    case op::add:
        add(0, 1);
        add(1, 1);
        break;
    case op::subtract:
        add(0, 1);
        add(1, -1);
        break;
    case op::multiply:
    case op::convert:
        add(0, value(in[1]));
        add(1, value(in[0]));
        break;
    case op::divide:
        add(0, 1 / value(in[1]));
        add(1, -result / value(in[1]));
        break;
    case op::inverse:
        add(0, -result * result);
        break;
    // At a kink either side is a valid pathwise derivative; match the kernel.
    case op::minimum:
        add(value(in[1]) < value(in[0]) ? 1 : 0, 1);
        break;
    case op::maximum:
        add(value(in[0]) < value(in[1]) ? 1 : 0, 1);
        break;
    case op::absolute:
        add(0, value(in[0]) < 0 ? -1 : 1);
        break;
    case op::clamp:
        add(value(in[0]) < value(in[1]) ? 1 : (value(in[2]) < value(in[0]) ? 2 : 0), 1);
        break;
    case op::exponential:
        add(0, result);
        break;
    case op::logarithm:
        add(0, 1 / value(in[0]));
        break;
    case op::square_root:
        if (result == 0)
        {
            throw diagnostic("sqrt is not differentiable at zero");
        }
        add(0, 0.5 / result);
        break;
    case op::power:
        if (value(in[0]) <= 0)
        {
            throw diagnostic("pow needs a positive base to be differentiated");
        }
        add(0, value(in[1]) * result / value(in[0]));
        add(1, result * std::log(value(in[0])));
        break;
    default:
        break;
    }
}

double years(day from, day to)
{
    return static_cast<double>((to - from).count()) / 365.0;
}

struct moments
{
    double mean_    = 0;
    double squares_ = 0;
    void   add(double x, double count)
    {
        const double delta = x - mean_;
        mean_ += delta / count;
        squares_ += delta * (x - mean_);
    }
    double error(double count) const { return std::sqrt(squares_ / (count - 1) / count); }
};
}  // namespace

adjoint_sensitivities black_scholes_adjoint(
    const contract& trade, const black_scholes_inputs& inputs, const pricing_options& options)
{
    const auto representation = ir::inspect(trade);
    if (representation.through_ && *representation.through_ > inputs.valuation_date_)
    {
        throw diagnostic("the contract is advanced past the valuation date");
    }
    if (options.backend_ != compute_backend::automatic &&
        options.backend_ != compute_backend::interpreter)
    {
        throw diagnostic("adjoint sensitivities run on the interpreter only");
    }
    if (!representation.states_.empty())
    {
        throw diagnostic("adjoint sensitivities do not cover contract state");
    }
    const auto          samples = options.samples_;
    const black_scholes model(inputs);
    if (const auto reasons = model.unsupported(representation.slots_); !reasons.empty())
    {
        throw diagnostic(reasons.front());
    }
    if (samples < 2 || samples > kMaxSamples || !(inputs.volatility_ > 0))
    {
        throw diagnostic("adjoint sensitivities need 2 to 20000000 samples and volatility");
    }
    const auto active = active_nodes(representation);

    // Every node a payment reaches becomes an output of one forward kernel.
    std::vector<bool> used(representation.nodes_.size());
    for (const auto& rule : representation.payments_)
    {
        used[rule.amount_] = true;
    }
    for (auto i = representation.nodes_.size(); i-- > 0;)
    {
        if (used[i])
        {
            for (auto operand : representation.nodes_[i].operands_)
            {
                used[operand] = true;
            }
        }
    }
    std::vector<std::size_t> nodes;
    std::vector<std::size_t> column(representation.nodes_.size());
    for (std::size_t i = 0; i < used.size(); ++i)
    {
        if (used[i])
        {
            column[i] = representation.payments_.size() + nodes.size();
            nodes.push_back(i);
        }
    }
    const auto program = exec::lower(representation, nodes);

    std::vector<double> factors;
    std::vector<double> durations;
    for (const auto& rule : representation.payments_)
    {
        const auto& payment = rule.payment_;
        const auto  unit    = model.discount(payment.currency_, payment.date_);
        if (!unit || payment.date_ < inputs.valuation_date_)
        {
            throw diagnostic("the model cannot discount a payment");
        }
        const auto& party = options.perspective_.empty()
                                ? representation.payments_.front().payment_.receiver_
                                : options.perspective_;
        if (options.perspective_.empty() && payment.receiver_ != party)
        {
            throw diagnostic("payments go both ways; set perspective_");
        }
        if (payment.receiver_ != party && payment.payer_ != party)
        {
            throw diagnostic(party + " is not a party to every payment");
        }
        factors.push_back((payment.receiver_ == party ? 1 : -1) * *unit);
        durations.push_back(years(inputs.valuation_date_, payment.date_));
    }

    std::array<moments, 4> totals;
    std::vector<double>    adjoint(representation.nodes_.size());
    exec::workspace        space;
    const double           sigma = inputs.volatility_;
    for (std::uint64_t done = 0; done < samples;)
    {
        const auto size = static_cast<std::size_t>(std::min<std::uint64_t>(kChunk, samples - done));
        auto       batch = exec::make_batch(program, size);
        model.simulate(program.slots_, options.seed_, done, batch);
        exec::run(program, batch, space);
        const auto& results = space.results_;
        for (std::size_t p = 0; p < size; ++p)
        {
            if (results.status_[p].code_ != kernel::status_code::ok)
            {
                throw diagnostic(exec::describe(program, results.status_[p]));
            }
            const auto value = [&](std::size_t node)
            { return results.amounts_[column[node] * size + p]; };
            std::ranges::fill(adjoint, 0.0);
            std::array<double, 4> path{};
            for (std::size_t k = 0; k < factors.size(); ++k)
            {
                if (results.paid_[k * size + p] != 0)
                {
                    const double amount = factors[k] * results.amounts_[k * size + p];
                    path[0] += amount;
                    path[3] -= durations[k] * amount;
                    adjoint[representation.payments_[k].amount_] += factors[k];
                }
            }
            for (auto i = nodes.size(); i-- > 0;)
            {
                const auto  id   = nodes[i];
                const auto& node = representation.nodes_[id];
                if (!active[id] || adjoint[id] == 0)
                {
                    continue;
                }
                if (node.op_ != op::observe)
                {
                    reverse(node, value(id), adjoint[id], value, adjoint);
                    continue;
                }
                // S = S0 exp((r - q - s^2/2) t + s W): differentiate at fixed W.
                const double level = value(id);
                const double t     = years(
                    inputs.valuation_date_, representation.slots_[node.slot_.value_or(0)].fixing_);
                if (t <= 0)
                {
                    path[1] += adjoint[id] * level / inputs.spot_;
                    continue;
                }
                const double drift = inputs.rate_ - inputs.dividend_ - 0.5 * sigma * sigma;
                const double noise = (std::log(level / inputs.spot_) - drift * t) / sigma;
                path[1] += adjoint[id] * level / inputs.spot_;
                path[2] += adjoint[id] * level * (noise - sigma * t);
                path[3] += adjoint[id] * level * t;
            }
            const auto count = static_cast<double>(done + p + 1);
            for (std::size_t j = 0; j < path.size(); ++j)
            {
                totals[j].add(path[j], count);
            }
        }
        done += size;
    }
    const auto n = static_cast<double>(samples);
    return {totals[0].mean_,
        totals[1].mean_,
        totals[2].mean_,
        totals[3].mean_,
        totals[0].error(n),
        totals[1].error(n),
        totals[2].error(n),
        totals[3].error(n)};
}
}  // namespace xscript::pricing
