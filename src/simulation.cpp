// SPDX-FileCopyrightText: Copyright (c) 2026 XSigma

// Path based providers beyond plain Monte Carlo: exercise by regression, and a
// control variate against an exactly known forward.

#include "xscript/pricing.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace xscript::pricing
{
namespace
{
constexpr std::uint64_t kMaxSamples = 20'000'000;
constexpr std::size_t   kChunk      = 4096;
constexpr std::uint64_t kTraining   = 0x7261696eULL;  // separates the two path sets

struct moments
{
    double mean_    = 0;
    double squares_ = 0;
    double count_   = 0;
    void   add(double x)
    {
        count_ += 1;
        const double delta = x - mean_;
        mean_ += delta / count_;
        squares_ += delta * (x - mean_);
    }
    double error() const { return std::sqrt(squares_ / (count_ - 1) / count_); }
};

// Signed present value of each path of a run.
std::vector<double> present_values(const problem& request, const exec::path_results& results)
{
    std::vector<double> value(results.paths_, 0.0);
    for (std::size_t p = 0; p < results.paths_; ++p)
    {
        if (results.status_[p].code_ != kernel::status_code::ok)
        {
            throw diagnostic(exec::describe(request.program_, results.status_[p]));
        }
    }
    for (std::size_t k = 0; k < request.program_.payments_.size(); ++k)
    {
        const auto&  item = request.program_.payments_[k];
        const double weight =
            request.signs_[k] * request.model_.discount(item.currency_, item.date_).value_or(0);
        for (std::size_t p = 0; p < results.paths_; ++p)
        {
            value[p] += weight * results.amounts_[k * results.paths_ + p];
        }
    }
    return value;
}

std::vector<std::string> sampling_reasons(const problem& request)
{
    std::vector<std::string> result;
    const auto               backend = request.options_.backend_;
    if (backend != compute_backend::automatic && backend != compute_backend::interpreter)
    {
        result.emplace_back("this provider runs on the interpreter only");
    }
    if (request.options_.samples_ < 100 || request.options_.samples_ > kMaxSamples)
    {
        result.emplace_back("samples must be between 100 and 20000000");
    }
    for (const auto& rule : request.contract_.payments_)
    {
        if (rule.payment_.currency_ != request.contract_.payments_.front().payment_.currency_)
        {
            result.emplace_back("values one currency at a time");
            break;
        }
    }
    return result;
}

// Slots a model has to generate. Decisions are marked known so it skips them.
std::vector<ir::slot> market_slots(const ir::contract_ir& contract)
{
    auto result = contract.slots_;
    for (auto& slot : result)
    {
        if (slot.observable_.kind_ == ir::observable_kind::exercise && !slot.known_)
        {
            slot.known_ = 0.0;
        }
    }
    return result;
}

// ---------------------------------------------------------------- exercise

struct right
{
    std::size_t decision_;  // slot
    std::size_t level_;     // slot of the regression variable, same date
    bool        minimise_;
};

struct layout
{
    std::vector<right>       rights_;  // in date order
    std::vector<ir::slot>    slots_;   // the contract's, then regression levels
    std::vector<std::string> reasons_;
};

layout find_rights(const problem& request)
{
    layout      result;
    const auto& contract = request.contract_;
    if (contract.states_.size() > 1)
    {
        result.reasons_.emplace_back(
            "the regression uses the market level only; contract state is not supported");
    }
    std::optional<ir::observable> underlying;
    std::map<day, std::size_t>    levels;
    for (std::size_t i = 0; i < contract.slots_.size(); ++i)
    {
        const auto& slot = contract.slots_[i];
        if (slot.known_ || slot.observable_.kind_ == ir::observable_kind::exercise)
        {
            continue;
        }
        if (underlying && !(*underlying == slot.observable_))
        {
            result.reasons_.emplace_back("the regression supports one underlying");
            return result;
        }
        underlying = slot.observable_;
        levels.emplace(slot.fixing_, i);
    }
    std::map<day, right> rights;
    result.slots_ = market_slots(contract);
    for (std::size_t i = 0; i < contract.slots_.size(); ++i)
    {
        const auto& slot = contract.slots_[i];
        if (slot.known_ || slot.observable_.kind_ != ir::observable_kind::exercise)
        {
            continue;
        }
        if (!underlying)
        {
            result.reasons_.emplace_back("the contract observes no underlying to regress on");
            return result;
        }
        // A right on a date without an observation still needs the level there.
        auto level = levels.find(slot.fixing_);
        if (level == levels.end())
        {
            level = levels.emplace(slot.fixing_, result.slots_.size()).first;
            result.slots_.push_back({*underlying, slot.fixing_, slot.fixing_, {}});
        }
        const right item{i, level->second, slot.observable_.id_ != request.perspective_};
        if (!rights.emplace(slot.fixing_, item).second)
        {
            result.reasons_.emplace_back("two parties have a right on one date");
        }
    }
    if (rights.empty())
    {
        result.reasons_.emplace_back("the contract has no open exercise right");
    }
    for (const auto& [date, item] : rights)
    {
        result.rights_.push_back(item);
    }
    return result;
}

// A cubic in the standardised logarithm of the level, on the range it was
// fitted on. An empty policy never exercises.
struct policy
{
    std::array<double, 4> weights_{};
    double                centre_ = 0;
    double                scale_  = 1;
    double                low_    = 0;
    double                high_   = -1;
    bool                  exercises(double level, bool minimise) const
    {
        if (high_ < low_)
        {
            return false;
        }
        // Outside the training range use the closest fitted decision.
        const double z    = (std::log(std::clamp(level, low_, high_)) - centre_) / scale_;
        const double gain = weights_[0] + z * (weights_[1] + z * (weights_[2] + z * weights_[3]));
        return minimise ? gain < 0 : gain > 0;
    }
};

// Least squares of the gain from exercising on a cubic, by normal equations.
policy fit(const std::vector<double>& levels, const std::vector<double>& gains)
{
    policy result;
    if (levels.size() < 16)
    {
        return result;
    }
    moments spread;
    for (double level : levels)
    {
        spread.add(std::log(level));
    }
    const auto [low, high]      = std::ranges::minmax(levels);
    result.low_                 = low;
    result.high_                = high;
    result.centre_              = spread.mean_;
    const double      deviation = std::sqrt(spread.squares_ / spread.count_);
    const std::size_t size      = deviation > 1e-12 ? 4 : 1;
    result.scale_               = size > 1 ? deviation : 1;

    std::array<std::array<double, 5>, 4> system{};
    for (std::size_t p = 0; p < levels.size(); ++p)
    {
        const double          z = (std::log(levels[p]) - result.centre_) / result.scale_;
        std::array<double, 4> basis{1, z, z * z, z * z * z};
        for (std::size_t i = 0; i < size; ++i)
        {
            for (std::size_t j = 0; j < size; ++j)
            {
                system[i][j] += basis[i] * basis[j];
            }
            system[i][4] += basis[i] * gains[p];
        }
    }
    for (std::size_t i = 0; i < size; ++i)  // positive definite, so no pivoting
    {
        if (!(system[i][i] > 1e-12))
        {
            return policy{};
        }
        for (std::size_t r = i + 1; r < size; ++r)
        {
            const double factor = system[r][i] / system[i][i];
            for (std::size_t j = i; j < 5; ++j)
            {
                system[r][j] -= factor * system[i][j];
            }
        }
    }
    for (std::size_t i = size; i-- > 0;)
    {
        double value = system[i][4];
        for (std::size_t j = i + 1; j < size; ++j)
        {
            value -= system[i][j] * result.weights_[j];
        }
        result.weights_[i] = value / system[i][i];
    }
    return result;
}

// The paths of the model, and the part of them the contract reads.
struct sample
{
    exec::path_batch market_;
    exec::path_batch contract_;
};

sample generate(const problem& request,
    const layout&              plan,
    std::uint64_t              seed,
    std::uint64_t              first,
    std::size_t                size)
{
    sample result;
    auto&  all = result.market_;
    all.paths_ = size;
    all.values_.assign(plan.slots_.size() * size, 0);
    all.present_.assign(plan.slots_.size() * size, 0);
    dynamic_cast<const path_model&>(request.model_).simulate(plan.slots_, seed, first, all);
    result.contract_ = exec::make_batch(request.program_, size);
    for (std::size_t slot = 0; slot < request.program_.slots_.size(); ++slot)
    {
        if (plan.slots_[slot].known_)
        {
            continue;
        }
        for (std::size_t at = slot * size; at < (slot + 1) * size; ++at)
        {
            result.contract_.values_[at]  = all.values_[at];
            result.contract_.present_[at] = all.present_[at];
        }
    }
    return result;
}

void follow(sample& paths, const right& item, const policy& rule)
{
    auto& batch = paths.contract_;
    for (std::size_t p = 0; p < batch.paths_; ++p)
    {
        const double level = paths.market_.values_[item.level_ * batch.paths_ + p];
        batch.set(item.decision_, p, rule.exercises(level, item.minimise_) ? 1.0 : 0.0);
    }
}

class regression final : public provider
{
public:
    std::string    name() const override { return "regression-monte-carlo"; }
    pricing_method method() const override { return pricing_method::monte_carlo; }

    std::vector<std::string> unsupported(const problem& request) const override
    {
        auto        result = find_rights(request).reasons_;
        const auto  more   = sampling_reasons(request);
        const auto* paths  = dynamic_cast<const path_model*>(&request.model_);
        result.insert(result.end(), more.begin(), more.end());
        if (paths == nullptr)
        {
            result.emplace_back("the model cannot generate paths");
        }
        else
        {
            const auto own = paths->unsupported(find_rights(request).slots_);
            result.insert(result.end(), own.begin(), own.end());
        }
        return result;
    }

    pricing_result price(const problem& request) const override
    {
        const auto  plan    = find_rights(request);
        const auto& rights  = plan.rights_;
        const auto  samples = static_cast<std::size_t>(request.options_.samples_);
        const auto& program = request.program_;

        // Training: backwards, one policy per exercise date.
        std::vector<policy> rules(rights.size());
        {
            const auto size  = std::min<std::size_t>(samples, 100'000);
            auto       drawn = generate(request, plan, request.options_.seed_ ^ kTraining, 0, size);
            auto&      batch = drawn.contract_;
            exec::workspace space;
            for (auto k = rights.size(); k-- > 0;)
            {
                for (std::size_t j = 0; j < rights.size(); ++j)
                {
                    follow(drawn, rights[j], j > k ? rules[j] : policy{});
                }
                exec::run(program, batch, space);
                const auto held = present_values(request, space.results_);
                for (std::size_t p = 0; p < size; ++p)
                {
                    batch.set(rights[k].decision_, p, 1);
                }
                exec::run(program, batch, space);
                const auto taken = present_values(request, space.results_);

                std::vector<double> levels;
                std::vector<double> gains;
                levels.reserve(size);
                gains.reserve(size);
                for (std::size_t p = 0; p < size; ++p)
                {
                    // Exercising for zero can avoid a liability. Fit the signed
                    // difference on all paths, including zero redemption.
                    levels.push_back(drawn.market_.values_[rights[k].level_ * size + p]);
                    gains.push_back(taken[p] - held[p]);
                }
                rules[k] = fit(levels, gains);
            }
        }

        // Valuation on new paths: each decision uses that date's level only.
        moments         value;
        exec::workspace space;
        for (std::size_t done = 0; done < samples;)
        {
            const auto size  = std::min(kChunk, samples - done);
            auto       drawn = generate(request, plan, request.options_.seed_, done, size);
            for (std::size_t j = 0; j < rights.size(); ++j)
            {
                follow(drawn, rights[j], rules[j]);
            }
            exec::run(program, drawn.contract_, space);
            for (double x : present_values(request, space.results_))
            {
                value.add(x);
            }
            done += size;
        }

        pricing_result result;
        const auto&    currency  = program.payments_.front().currency_;
        result.values_[currency] = value.mean_;
        result.errors_[currency] = value.error();
        result.samples_          = samples;
        result.notes_.push_back(
            "exercise policy by cubic regression on " + std::to_string(rights.size()) +
            " date(s), valued on independent paths; a suboptimal policy biases the value "
            "against the holder of the right");
        return result;
    }
};

// ---------------------------------------------------------------- control variate

// The unknown slot with the latest fixing, if its forward is known exactly.
struct control
{
    std::size_t              slot_    = 0;
    double                   forward_ = 0;
    std::vector<std::string> reasons_;
};

control find_control(const problem& request)
{
    control     result;
    const auto* law      = dynamic_cast<const lognormal_model*>(&request.model_);
    const auto& contract = request.contract_;
    if (law == nullptr || dynamic_cast<const path_model*>(&request.model_) == nullptr)
    {
        result.reasons_.emplace_back("needs a model with both paths and known forwards");
        return result;
    }
    std::optional<std::size_t> latest;
    for (std::size_t i = 0; i < contract.slots_.size(); ++i)
    {
        const auto& slot = contract.slots_[i];
        if (slot.observable_.kind_ == ir::observable_kind::exercise && !slot.known_)
        {
            result.reasons_.emplace_back("exercise rights need the regression provider");
            return result;
        }
        if (!slot.known_ && (!latest || slot.fixing_ > contract.slots_[*latest].fixing_))
        {
            latest = i;
        }
    }
    const auto found = latest ? law->distribution(contract.slots_[*latest].observable_,
                                    contract.slots_[*latest].fixing_)
                              : std::nullopt;
    if (!found)
    {
        result.reasons_.emplace_back("no observation with a known forward");
        return result;
    }
    // E[S] is the forward only in the measure of the observable's currency.
    for (const auto& rule : contract.payments_)
    {
        if (rule.payment_.currency_ != contract.slots_[*latest].observable_.currency_)
        {
            result.reasons_.emplace_back("payment in another currency changes the measure");
            break;
        }
    }
    result.slot_    = *latest;
    result.forward_ = found->forward_;
    return result;
}

class control_variate final : public provider
{
public:
    std::string    name() const override { return "forward-control-variate"; }
    pricing_method method() const override { return pricing_method::hybrid; }

    std::vector<std::string> unsupported(const problem& request) const override
    {
        auto result = find_control(request).reasons_;
        if (result.empty())
        {
            const auto& paths = dynamic_cast<const path_model&>(request.model_);
            result            = paths.unsupported(request.contract_.slots_);
        }
        const auto more = sampling_reasons(request);
        result.insert(result.end(), more.begin(), more.end());
        return result;
    }

    pricing_result price(const problem& request) const override
    {
        const auto&     paths   = dynamic_cast<const path_model&>(request.model_);
        const auto      target  = find_control(request);
        const auto      samples = static_cast<std::size_t>(request.options_.samples_);
        const auto&     program = request.program_;
        exec::workspace space;

        auto sweep = [&](std::uint64_t seed, std::size_t count, auto&& visit)
        {
            for (std::size_t done = 0; done < count;)
            {
                const auto size  = std::min(kChunk, count - done);
                auto       batch = exec::make_batch(program, size);
                paths.simulate(request.contract_.slots_, seed, done, batch);
                exec::run(program, batch, space);
                const auto values = present_values(request, space.results_);
                for (std::size_t p = 0; p < size; ++p)
                {
                    visit(values[p], batch.values_[target.slot_ * size + p] - target.forward_);
                }
                done += size;
            }
        };

        // The coefficient comes from separate paths, so it adds no bias.
        moments x;
        moments y;
        double  product = 0;
        sweep(request.options_.seed_ ^ kTraining,
            std::min<std::size_t>(samples, 10'000),
            [&](double value, double offset)
            {
                const double before = y.mean_;
                x.add(value);
                y.add(offset);
                product += (value - x.mean_) * (offset - before);
            });
        const double beta = y.squares_ > 0 ? product / y.squares_ : 0;

        moments adjusted;
        moments plain;
        sweep(request.options_.seed_,
            samples,
            [&](double value, double offset)
            {
                plain.add(value);
                adjusted.add(value - beta * offset);
            });

        pricing_result result;
        const auto&    currency  = program.payments_.front().currency_;
        result.values_[currency] = adjusted.mean_;
        result.errors_[currency] = adjusted.error();
        result.samples_          = samples;
        result.notes_.push_back("Monte Carlo of the contract, less " + std::to_string(beta) +
                                " times (level - exact forward) of " +
                                request.contract_.slots_[target.slot_].observable_.key() +
                                "; standard error " + std::to_string(plain.error()) +
                                " without the control");
        return result;
    }
};
}  // namespace

std::shared_ptr<const provider> regression_provider()
{
    return std::make_shared<regression>();
}

std::shared_ptr<const provider> control_variate_provider()
{
    return std::make_shared<control_variate>();
}
}  // namespace xscript::pricing
