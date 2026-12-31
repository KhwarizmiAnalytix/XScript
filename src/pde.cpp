// SPDX-FileCopyrightText: Copyright (c) 2026 XSigma

// Reference finite-difference provider: one diffusion in the logarithm of one
// observed level, and one value grid per reachable contract state.

#include "xscript/pricing.h"

#include <algorithm>
#include <cmath>
#include <map>

namespace xscript::pricing
{
namespace
{
using op = ir::operation;

constexpr std::size_t kMaxStates  = 256;
constexpr std::size_t kMaxCells   = 4'000'000;  // states x nodes
constexpr std::size_t kSubPoints  = 8;          // per cell, to average jumps
constexpr double      kDeviations = 7;
constexpr std::size_t kMaxSteps   = 2'000'000;
constexpr std::size_t kMaxNodes   = 200'000;

using regime = std::vector<double>;

// Everything that happens on one date, in order, for one event of the contract.
struct step
{
    day                        date_{};
    exec::executable           program_;
    std::vector<std::size_t>   payments_;  // indices into the contract
    std::vector<std::size_t>   inputs_;    // state index of each parameter
    std::vector<std::size_t>   updated_;   // state index of each extra output
    std::optional<std::size_t> level_;     // slot of the grid variable
    std::optional<std::size_t> choice_;    // slot of an exercise decision
    bool                       minimise_ = false;
};

struct plan
{
    std::vector<step>             steps_;    // in execution order
    std::vector<std::size_t>      settled_;  // payments already decided
    std::optional<ir::observable> underlying_;
    regime                        initial_;
    std::vector<std::string>      reasons_;
};

// The unknown slots a set of nodes can read.
std::vector<std::size_t> reads(const ir::contract_ir& contract, std::vector<std::size_t> roots)
{
    std::vector<bool>        seen(contract.nodes_.size());
    std::vector<std::size_t> result;
    while (!roots.empty())
    {
        const auto id = roots.back();
        roots.pop_back();
        if (seen[id])
        {
            continue;
        }
        seen[id]         = true;
        const auto& node = contract.nodes_[id];
        if (node.slot_ && !contract.slots_[*node.slot_].known_)
        {
            result.push_back(*node.slot_);
        }
        roots.insert(roots.end(), node.operands_.begin(), node.operands_.end());
    }
    std::ranges::sort(result);
    result.erase(std::ranges::unique(result).begin(), result.end());
    return result;
}

std::vector<std::size_t> roots_of(const ir::payment_rule& rule)
{
    std::vector<std::size_t> result{rule.amount_};
    for (const auto& test : rule.conditions_)
    {
        result.push_back(test.node_);
    }
    return result;
}

// Give one operator its grid variable and decision, or say why it has none.
void assign_slots(
    const problem& request, plan& result, step& item, std::span<const std::size_t> slots)
{
    for (auto index : slots)
    {
        const auto& slot = request.contract_.slots_[index];
        if (slot.fixing_ != item.date_)
        {
            result.reasons_.push_back("path dependence: " + slot.observable_.key() + "@" +
                                      iso_date(slot.fixing_) + " is used on " +
                                      iso_date(item.date_));
        }
        else if (slot.observable_.kind_ == ir::observable_kind::exercise)
        {
            if (item.choice_ && *item.choice_ != index)
            {
                result.reasons_.emplace_back("more than one exercise right in one event");
            }
            item.choice_   = index;
            item.minimise_ = slot.observable_.id_ != request.perspective_;
        }
        else if (result.underlying_ && !(*result.underlying_ == slot.observable_))
        {
            result.reasons_.emplace_back("more than one underlying needs more than one factor");
        }
        else
        {
            result.underlying_ = slot.observable_;
            item.level_        = index;
        }
    }
}

// The operator of one event: state before it becomes parameters, state after it
// becomes extra outputs.
step event_step(
    const problem& request, plan& result, const ir::event& event, std::span<const std::size_t> own)
{
    const auto&     contract = request.contract_;
    ir::contract_ir part     = contract;
    step            item;
    item.date_ = event.date_;
    part.payments_.clear();
    for (auto k : own)
    {
        part.payments_.push_back(contract.payments_[k]);
        item.payments_.push_back(k);
    }
    std::map<std::string, std::size_t> names;
    for (std::size_t i = 0; i < event.before_.size(); ++i)
    {
        const auto id = event.before_[i];
        if (id && contract.nodes_[*id].op_ == op::state)
        {
            auto& node      = part.nodes_[*id];
            node.op_        = op::input;
            node.parameter_ = "state:" + std::to_string(i);
            node.operands_.clear();
            node.value_ = 0;
            names.emplace(node.parameter_, i);
        }
    }
    std::vector<std::size_t> extra;
    for (std::size_t i = 0; i < event.after_.size(); ++i)
    {
        if (const auto& node = event.after_[i])
        {
            extra.push_back(*node);
            item.updated_.push_back(i);
        }
    }
    std::vector<std::size_t> roots = extra;
    for (const auto& rule : part.payments_)
    {
        const auto more = roots_of(rule);
        roots.insert(roots.end(), more.begin(), more.end());
    }
    assign_slots(request, result, item, reads(part, roots));
    item.program_ = exec::lower(part, extra);
    for (const auto& name : item.program_.parameter_names_)
    {
        const auto found = names.find(name);
        item.inputs_.push_back(found == names.end() ? contract.states_.size() : found->second);
    }
    return item;
}

plan analyse(const problem& request)
{
    plan        result;
    const auto& contract = request.contract_;
    if (dynamic_cast<const diffusion_model*>(&request.model_) == nullptr)
    {
        result.reasons_.emplace_back("the model gives no diffusion to solve");
        return result;
    }
    for (const auto& variable : contract.states_)
    {
        if (variable.type_ == ir::value_type::money || variable.type_ == ir::value_type::fx_rate)
        {
            result.reasons_.push_back(
                "state '" + variable.name_ + "' is continuous and needs its own dimension");
        }
    }
    if (!result.reasons_.empty())
    {
        return result;
    }
    std::map<std::size_t, std::size_t> index_of;
    for (std::size_t k = 0; k < contract.payments_.size(); ++k)
    {
        index_of.emplace(contract.payments_[k].payment_.id_, k);
    }
    if (!contract.states_.empty())
    {
        std::vector<bool> scheduled(contract.payments_.size());
        // All same-date blocks see one level and one decision per party.
        // Cut the state only at day boundaries. Intermediate state nodes
        // still run in source order inside the combined operator.
        for (std::size_t i = 0; i < contract.events_.size();)
        {
            auto event = contract.events_[i++];
            if (contract.through_ && event.date_ <= *contract.through_)
            {
                continue;
            }
            while (i < contract.events_.size() && contract.events_[i].date_ == event.date_)
            {
                const auto& next = contract.events_[i++];
                event.after_     = next.after_;
                event.payment_ids_.insert(
                    event.payment_ids_.end(), next.payment_ids_.begin(), next.payment_ids_.end());
            }
            std::vector<std::size_t> own;
            for (auto id : event.payment_ids_)
            {
                const auto k = index_of.at(id);
                own.push_back(k);
                scheduled[k] = true;
            }
            result.steps_.push_back(event_step(request, result, event, own));
        }
        for (std::size_t k = 0; k < scheduled.size(); ++k)
        {
            if (!scheduled[k])
            {
                if (!reads(contract, roots_of(contract.payments_[k])).empty())
                {
                    result.reasons_.emplace_back("a payment outside events reads the market");
                }
                result.settled_.push_back(k);
            }
        }
    }
    else
    {
        // Without events, payments are grouped by the date they observe.
        std::map<day, std::vector<std::size_t>> dates;
        for (std::size_t k = 0; k < contract.payments_.size(); ++k)
        {
            const auto slots = reads(contract, roots_of(contract.payments_[k]));
            if (slots.empty())
            {
                result.settled_.push_back(k);
                continue;
            }
            dates[contract.slots_[slots.back()].fixing_].push_back(k);
        }
        for (const auto& [date, own] : dates)
        {
            ir::event event;
            event.date_ = date;
            result.steps_.push_back(event_step(request, result, event, own));
        }
    }
    const auto& model = dynamic_cast<const diffusion_model&>(request.model_);
    if (result.underlying_)
    {
        if (!model.process(*result.underlying_))
        {
            result.reasons_.push_back("the model does not cover " + result.underlying_->key());
        }
        for (const auto& rule : contract.payments_)
        {
            if (rule.payment_.currency_ != result.underlying_->currency_)
            {
                result.reasons_.emplace_back(
                    "payment in another currency needs a quanto or FX model");
                break;
            }
        }
    }
    return result;
}

double years(day from, day to)
{
    return static_cast<double>((to - from).count()) / 365.0;
}

// Uniform grid in x = ln S.
struct grid
{
    double      lower_;
    double      spacing_;
    std::size_t size_;
    double      at(std::size_t i) const { return lower_ + spacing_ * static_cast<double>(i); }
    double      interpolate(std::span<const double> values, double x) const
    {
        if (size_ == 1)
        {
            return values[0];
        }
        const double position =
            std::clamp((x - lower_) / spacing_, 0.0, static_cast<double>(size_ - 1));
        const auto   left   = std::min(static_cast<std::size_t>(position), size_ - 2);
        const double weight = position - static_cast<double>(left);
        return values[left] * (1 - weight) + values[left + 1] * weight;
    }
};

// One theta step of V_t + nu V_x + D V_xx - r V = 0 backwards by dt, with zero
// second derivative in S at both ends.
void diffuse(
    std::vector<double>& value, const grid& mesh, const diffusion& process, double dt, double theta)
{
    const auto          n  = value.size();
    const double        h  = mesh.spacing_;
    const double        D  = 0.5 * process.volatility_ * process.volatility_;
    const double        nu = process.rate_ - process.dividend_ - D;
    std::vector<double> lower(n), diagonal(n), upper(n);
    for (std::size_t i = 1; i + 1 < n; ++i)
    {
        lower[i]    = D / (h * h) - nu / (2 * h);
        diagonal[i] = -2 * D / (h * h) - process.rate_;
        upper[i]    = D / (h * h) + nu / (2 * h);
    }
    // V_SS = 0 means V_xx = V_x, which leaves a one-sided drift of r - q.
    const double edge = (process.rate_ - process.dividend_) / h;
    diagonal[0]       = -edge - process.rate_;
    upper[0]          = edge;
    lower[n - 1]      = -edge;
    diagonal[n - 1]   = edge - process.rate_;

    std::vector<double> right(n);
    for (std::size_t i = 0; i < n; ++i)
    {
        double applied = diagonal[i] * value[i];
        applied += i > 0 ? lower[i] * value[i - 1] : 0;
        applied += i + 1 < n ? upper[i] * value[i + 1] : 0;
        right[i] = value[i] + (1 - theta) * dt * applied;
    }
    // Thomas algorithm for (I - theta dt L) V = right.
    std::vector<double> factor(n);
    double              pivot = 1 - theta * dt * diagonal[0];
    value[0]                  = right[0] / pivot;
    for (std::size_t i = 1; i < n; ++i)
    {
        factor[i] = -theta * dt * upper[i - 1] / pivot;
        pivot     = 1 - theta * dt * diagonal[i] - (-theta * dt * lower[i]) * factor[i];
        value[i]  = (right[i] - (-theta * dt * lower[i]) * value[i - 1]) / pivot;
    }
    for (std::size_t i = n - 1; i-- > 0;)
    {
        value[i] -= factor[i + 1] * value[i + 1];
    }
}

class solver
{
public:
    solver(const problem& request,
        const plan&       layout,
        std::uint32_t     points,
        std::uint32_t     steps,
        bool              lattice)
        : request_(request), plan_(layout), steps_per_year_(steps), lattice_(lattice)
    {
        if (plan_.underlying_)
        {
            const auto& model = dynamic_cast<const diffusion_model&>(request.model_);
            process_          = model.process(*plan_.underlying_).value_or(diffusion{});
        }
        day last = request.model_.valuation_date();
        for (const auto& item : plan_.steps_)
        {
            last = std::max(last, item.date_);
        }
        const double t         = years(request.model_.valuation_date(), last);
        const double deviation = process_.volatility_ * std::sqrt(t);
        if (deviation > 0 && lattice_)
        {
            // A trinomial tree fixes the spacing from the longest time step.
            const double spacing = process_.volatility_ * std::sqrt(3.0 / steps_per_year_);
            const double drift   = std::abs(process_.rate_ - process_.dividend_ -
                                          0.5 * process_.volatility_ * process_.volatility_) *
                                 t;
            const double wide = (kDeviations * deviation + drift) / spacing;
            if (wide > static_cast<double>(kMaxNodes) / 2)
            {
                throw diagnostic("the lattice needs too many nodes");
            }
            const auto half = static_cast<std::size_t>(std::ceil(wide));
            mesh_           = {std::log(process_.spot_) - spacing * static_cast<double>(half),
                          spacing,
                          2 * half + 1};
        }
        else if (deviation > 0)
        {
            const double drift = std::abs(process_.rate_ - process_.dividend_ -
                                          0.5 * process_.volatility_ * process_.volatility_) *
                                 t;
            const double half = kDeviations * deviation + drift;
            const auto   size = static_cast<std::size_t>(points) | 1U;  // spot on a node
            mesh_             = {
                std::log(process_.spot_) - half, 2 * half / static_cast<double>(size - 1), size};
        }
        else
        {
            mesh_ = {std::log(plan_.underlying_ ? process_.spot_ : 1.0), 0, 1};
        }
    }

    // The signed value per unit of discounting at the valuation date.
    double solve()
    {
        enumerate();
        std::vector<std::vector<double>> values(
            states_.back().size(), std::vector<double>(mesh_.size_, 0.0));
        const day today = request_.model_.valuation_date();
        for (auto i = plan_.steps_.size(); i-- > 0;)
        {
            values         = apply(i, values);
            const day from = i == 0 ? today : plan_.steps_[i - 1].date_;
            roll_back(values, years(from, plan_.steps_[i].date_));
        }
        const double x = std::log(plan_.underlying_ ? process_.spot_ : 1.0);
        return mesh_.interpolate(values.front(), x);
    }

    std::size_t regimes() const
    {
        std::size_t result = 1;
        for (const auto& set : states_)
        {
            result = std::max(result, set.size());
        }
        return result;
    }

private:
    // Cash and next state at each sample point, for one regime and decision.
    exec::path_results evaluate(const step& item,
        const regime&                       before,
        const std::vector<double>&          levels,
        double                              decision) const
    {
        auto program = item.program_;
        for (std::size_t p = 0; p < program.params_.size(); ++p)
        {
            if (item.inputs_[p] < before.size())
            {
                program.params_[p] = before[item.inputs_[p]];
            }
        }
        auto batch = exec::make_batch(program, levels.size());
        for (std::size_t p = 0; p < levels.size(); ++p)
        {
            if (item.level_)
            {
                batch.set(*item.level_, p, levels[p]);
            }
            if (item.choice_)
            {
                batch.set(*item.choice_, p, decision);
            }
        }
        exec::workspace space;
        exec::run(program, batch, space);
        for (const auto& status : space.results_.status_)
        {
            if (status.code_ != kernel::status_code::ok)
            {
                throw diagnostic("on the grid: " + exec::describe(program, status));
            }
        }
        return std::move(space.results_);
    }

    std::vector<double> samples(day date) const
    {
        if (mesh_.size_ == 1)
        {
            const double t = years(request_.model_.valuation_date(), date);
            return {plan_.underlying_
                        ? process_.spot_ * std::exp((process_.rate_ - process_.dividend_) * t)
                        : 1.0};
        }
        std::vector<double> result;
        result.reserve(mesh_.size_ * kSubPoints);
        for (std::size_t i = 0; i < mesh_.size_; ++i)
        {
            for (std::size_t j = 0; j < kSubPoints; ++j)
            {
                const double offset =
                    (static_cast<double>(j) + 0.5) / static_cast<double>(kSubPoints) - 0.5;
                result.push_back(std::exp(mesh_.at(i) + offset * mesh_.spacing_));
            }
        }
        return result;
    }

    static regime next(
        const step& item, const regime& before, const exec::path_results& out, std::size_t p)
    {
        regime result = before;
        for (std::size_t j = 0; j < item.updated_.size(); ++j)
        {
            const auto at            = (item.payments_.size() + j) * out.paths_ + p;
            result[item.updated_[j]] = out.amounts_[at];
        }
        return result;
    }

    // Forward pass: the states reachable before each step.
    void enumerate()
    {
        const auto grid_levels =
            mesh_.size_ > 1 ? samples(request_.model_.valuation_date()) : std::vector<double>{};
        states_.assign(1, {plan_.initial_});
        for (const auto& item : plan_.steps_)
        {
            const auto  forward = mesh_.size_ == 1 ? samples(item.date_) : std::vector<double>{};
            const auto& levels  = mesh_.size_ == 1 ? forward : grid_levels;
            std::map<regime, std::size_t>                      found;
            std::vector<regime>                                after;
            std::vector<std::vector<std::vector<std::size_t>>> table;
            for (const auto& before : states_.back())
            {
                std::vector<std::vector<std::size_t>> by_decision;
                for (int decision = 0; decision < (item.choice_ ? 2 : 1); ++decision)
                {
                    const auto               out = evaluate(item, before, levels, decision);
                    std::vector<std::size_t> targets(levels.size());
                    for (std::size_t p = 0; p < levels.size(); ++p)
                    {
                        auto       state = next(item, before, out, p);
                        const auto entry = found.try_emplace(std::move(state), after.size());
                        if (entry.second)
                        {
                            after.push_back(entry.first->first);
                            if (after.size() > kMaxStates || after.size() * mesh_.size_ > kMaxCells)
                            {
                                throw diagnostic("the contract has too many states for a grid");
                            }
                        }
                        targets[p] = entry.first->second;
                    }
                    by_decision.push_back(std::move(targets));
                }
                table.push_back(std::move(by_decision));
            }
            targets_.push_back(std::move(table));
            states_.push_back(std::move(after));
        }
    }

    // V before a step from V after it.
    std::vector<std::vector<double>> apply(
        std::size_t index, const std::vector<std::vector<double>>& after) const
    {
        const auto& item   = plan_.steps_[index];
        const auto  levels = samples(item.date_);
        const auto  width  = levels.size() / mesh_.size_;
        // Cash is discounted from its payment date back to the step.
        std::vector<double> weight;
        // A deterministic path has no diffusion rollback. Compare every
        // choice in today's money, using the supplied discount curve directly.
        const double here = mesh_.size_ == 1 ? 1.0 : discount(item.payments_, item.date_);
        for (auto k : item.payments_)
        {
            const auto& paid = request_.contract_.payments_[k].payment_;
            weight.push_back(request_.signs_[k] *
                             request_.model_.discount(paid.currency_, paid.date_).value_or(0) /
                             here);
        }
        std::vector<std::vector<double>> result;
        result.reserve(states_[index].size());
        for (std::size_t r = 0; r < states_[index].size(); ++r)
        {
            std::vector<double> best;
            for (int decision = 0; decision < (item.choice_ ? 2 : 1); ++decision)
            {
                const auto  out     = evaluate(item, states_[index][r], levels, decision);
                const auto& targets = targets_[index][r][static_cast<std::size_t>(decision)];
                std::vector<double> value(mesh_.size_, 0.0);
                for (std::size_t p = 0; p < levels.size(); ++p)
                {
                    double total = mesh_.interpolate(after[targets[p]], std::log(levels[p]));
                    for (std::size_t k = 0; k < weight.size(); ++k)
                    {
                        total += weight[k] * out.amounts_[k * out.paths_ + p];
                    }
                    value[p / width] += total / static_cast<double>(width);
                }
                if (best.empty())
                {
                    best = std::move(value);
                    continue;
                }
                for (std::size_t i = 0; i < best.size(); ++i)
                {
                    best[i] =
                        item.minimise_ ? std::min(best[i], value[i]) : std::max(best[i], value[i]);
                }
            }
            result.push_back(std::move(best));
        }
        return result;
    }

    // Deterministic discounting to a step date, from the first payment currency.
    double discount(const std::vector<std::size_t>& payments, day date) const
    {
        const auto& all = request_.contract_.payments_;
        if (all.empty())
        {
            return 1;
        }
        const auto k = payments.empty() ? std::size_t{0} : payments.front();
        return request_.model_.discount(all[k].payment_.currency_, date).value_or(1);
    }

    void roll_back(std::vector<std::vector<double>>& values, double span) const
    {
        if (span <= 0 || mesh_.size_ == 1)
        {
            return;
        }
        const auto steps =
            std::max<std::size_t>(4, static_cast<std::size_t>(std::ceil(span * steps_per_year_)));
        if (steps > kMaxSteps)
        {
            throw diagnostic("too many time steps");
        }
        const double dt = span / static_cast<double>(steps);
        if (lattice_)
        {
            for (auto& grid_values : values)
            {
                branch(grid_values, dt, steps);
            }
            return;
        }
        for (auto& grid_values : values)
        {
            // Two damped steps first, since each event leaves jumps behind.
            for (int half = 0; half < 4; ++half)
            {
                diffuse(grid_values, mesh_, process_, dt / 2, 1.0);
            }
            for (std::size_t i = 2; i < steps; ++i)
            {
                diffuse(grid_values, mesh_, process_, dt, 0.5);
            }
        }
    }

    // Backward induction over a trinomial tree that matches the first two
    // moments of each step, with the grid solver's boundary condition.
    void branch(std::vector<double>& value, double dt, std::size_t steps) const
    {
        const double h        = mesh_.spacing_;
        const double variance = process_.volatility_ * process_.volatility_;
        const double nu       = process_.rate_ - process_.dividend_ - 0.5 * variance;
        const double second   = (variance * dt + nu * nu * dt * dt) / (h * h);
        const double first    = nu * dt / h;
        const double up       = 0.5 * (second + first);
        const double down     = 0.5 * (second - first);
        const double middle   = 1 - second;
        if (up < 0 || down < 0 || middle < 0)
        {
            throw diagnostic("negative tree probability; raise steps_per_year_");
        }
        const double        factor = std::exp(-process_.rate_ * dt);
        const auto          n      = value.size();
        std::vector<double> previous(n);
        for (std::size_t step = 0; step < steps; ++step)
        {
            previous.swap(value);
            const double below = previous[0] - (previous[1] - previous[0]) * std::exp(-h);
            const double above =
                previous[n - 1] + (previous[n - 1] - previous[n - 2]) * std::exp(h);
            for (std::size_t i = 0; i < n; ++i)
            {
                const double low  = i == 0 ? below : previous[i - 1];
                const double high = i + 1 == n ? above : previous[i + 1];
                value[i]          = factor * (up * high + middle * previous[i] + down * low);
            }
        }
    }

    const problem&                                                  request_;
    const plan&                                                     plan_;
    diffusion                                                       process_{};
    std::uint32_t                                                   steps_per_year_;
    bool                                                            lattice_;
    grid                                                            mesh_{};
    std::vector<std::vector<regime>>                                states_;
    std::vector<std::vector<std::vector<std::vector<std::size_t>>>> targets_;
};

class backward final : public provider
{
public:
    explicit backward(bool lattice) : lattice_(lattice) {}
    std::string name() const override
    {
        return lattice_ ? "trinomial-lattice" : "finite-difference";
    }
    pricing_method method() const override
    {
        return lattice_ ? pricing_method::lattice : pricing_method::pde;
    }

    std::vector<std::string> unsupported(const problem& request) const override
    {
        auto       result  = analyse(request).reasons_;
        const auto backend = request.options_.backend_;
        if (backend != compute_backend::automatic && backend != compute_backend::interpreter)
        {
            result.emplace_back("the grid solver runs on the interpreter only");
        }
        if (request.options_.grid_points_ < 11 || request.options_.grid_points_ > 20001 ||
            request.options_.steps_per_year_ < 1 || request.options_.steps_per_year_ > 100000)
        {
            result.emplace_back("grid_points_ or steps_per_year_ is out of range");
        }
        return result;
    }

    pricing_result price(const problem& request) const override
    {
        auto layout     = analyse(request);
        layout.initial_ = initial_state(request);

        pricing_result result;
        if (request.contract_.payments_.empty())
        {
            return result;
        }
        const auto currency = request.contract_.payments_.front().payment_.currency_;
        for (const auto& rule : request.contract_.payments_)
        {
            if (rule.payment_.currency_ != currency)
            {
                throw diagnostic("the grid solver values one currency at a time");
            }
        }
        double settled = 0;
        if (!layout.settled_.empty())
        {
            // Do not execute unrelated stochastic outputs on a blank batch.
            auto known = request.program_;
            known.payments_.clear();
            known.outputs_.clear();
            for (auto k : layout.settled_)
            {
                known.payments_.push_back(request.program_.payments_[k]);
                known.outputs_.push_back(request.program_.outputs_[k]);
            }
            exec::workspace space;
            exec::run(known, exec::make_batch(known, 1), space);
            const auto status = space.results_.status_.front();
            if (status.code_ != kernel::status_code::ok)
            {
                throw diagnostic(exec::describe(known, status));
            }
            for (std::size_t j = 0; j < layout.settled_.size(); ++j)
            {
                const auto  k      = layout.settled_[j];
                const auto& paid   = known.payments_[j];
                const auto  factor = request.model_.discount(paid.currency_, paid.date_);
                if (!factor)
                {
                    throw diagnostic("missing discount factor for settled payment");
                }
                settled += request.signs_[k] * space.results_.amounts_[j] * *factor;
            }
        }
        // Twice, halving both steps, to show how far the grid has converged.
        const auto   points = request.options_.grid_points_;
        const auto   steps  = request.options_.steps_per_year_;
        solver       coarse(request, layout, points, steps, lattice_);
        solver       fine(request, layout, 2 * points, 2 * steps, lattice_);
        const double rough       = coarse.solve();
        const double better      = fine.solve();
        result.values_[currency] = better + settled;
        result.errors_[currency] = std::abs(better - rough);
        result.samples_          = 2 * std::uint64_t{points};
        if (lattice_)
        {
            result.samples_ = 2 * std::uint64_t{steps};
            result.notes_.push_back("trinomial tree with " + std::to_string(2 * steps) +
                                    " steps per year, " + std::to_string(fine.regimes()) +
                                    " contract state(s); the error is the change from half that "
                                    "number");
            return result;
        }
        result.notes_.push_back("grid " + std::to_string(2 * points) + " x " +
                                std::to_string(2 * steps) + " per year, " +
                                std::to_string(fine.regimes()) +
                                " contract state(s); the error is the change from half that "
                                "resolution; zero gamma at the boundaries");
        return result;
    }

private:
    // The state before the first remaining event, from the stored history.
    static regime initial_state(const problem& request)
    {
        const auto& contract = request.contract_;
        regime      result(contract.states_.size(), 0.0);
        for (const auto& event : contract.events_)
        {
            if (contract.through_ && event.date_ <= *contract.through_)
            {
                continue;
            }
            std::vector<std::size_t> nodes;
            std::vector<std::size_t> states;
            for (std::size_t i = 0; i < event.before_.size(); ++i)
            {
                if (const auto& node = event.before_[i])
                {
                    nodes.push_back(*node);
                    states.push_back(i);
                }
            }
            ir::contract_ir part = contract;
            part.payments_.clear();
            const auto      program = exec::lower(part, nodes);
            exec::workspace space;
            exec::run(program, exec::make_batch(program, 1), space);
            if (space.results_.status_.front().code_ != kernel::status_code::ok)
            {
                throw diagnostic("the contract state depends on a fixing that is not stored");
            }
            for (std::size_t j = 0; j < states.size(); ++j)
            {
                result[states[j]] = space.results_.amounts_[j];
            }
            break;
        }
        return result;
    }

    bool lattice_;
};
}  // namespace

std::shared_ptr<const provider> pde_provider()
{
    return std::make_shared<backward>(false);
}

std::shared_ptr<const provider> lattice_provider()
{
    return std::make_shared<backward>(true);
}
}  // namespace xscript::pricing
