// SPDX-FileCopyrightText: Copyright (c) 2026 XSigma

#include "xscript/joint.h"
#include "random.h"

#include <algorithm>
#include <cmath>

namespace xscript::pricing
{
namespace
{
constexpr std::size_t kMaxFactors = 64;

double years(day from, day to)
{
    return static_cast<double>((to - from).count()) / 365.0;
}

bool usable(double value, double volatility)
{
    return std::isfinite(value) && std::isfinite(volatility) && volatility >= 0;
}

// A lower triangular root of a positive semidefinite matrix.
std::vector<double> cholesky(const std::vector<double>& matrix, std::size_t n)
{
    constexpr double    kTolerance = 1e-10;
    std::vector<double> result(n * n);
    for (std::size_t j = 0; j < n; ++j)
    {
        double pivot = matrix[j * n + j];
        for (std::size_t k = 0; k < j; ++k)
        {
            pivot -= result[j * n + k] * result[j * n + k];
        }
        if (pivot < -kTolerance)
        {
            throw diagnostic("the correlation matrix is not positive semidefinite");
        }
        result[j * n + j] = pivot > kTolerance ? std::sqrt(pivot) : 0;
        for (std::size_t i = j + 1; i < n; ++i)
        {
            double rest = matrix[i * n + j];
            for (std::size_t k = 0; k < j; ++k)
            {
                rest -= result[i * n + k] * result[j * n + k];
            }
            if (result[j * n + j] > 0)
            {
                result[i * n + j] = rest / result[j * n + j];
            }
            else if (std::abs(rest) > std::sqrt(kTolerance))
            {
                throw diagnostic("the correlation matrix is not positive semidefinite");
            }
        }
    }
    return result;
}
}  // namespace

joint_model::joint_model(joint_inputs inputs) : inputs_(std::move(inputs))
{
    const auto find = [&](std::string_view code) -> const currency_factor*
    {
        const auto found = std::ranges::find(inputs_.currencies_, code, &currency_factor::code_);
        return found == inputs_.currencies_.end() ? nullptr : &*found;
    };
    const auto* home = find(inputs_.reporting_);
    if (home == nullptr || home->spot_ != 1 || home->volatility_ != 0)
    {
        throw diagnostic("the reporting currency needs an entry with spot 1 and no volatility");
    }
    const auto add = [&](factor item)
    {
        if (std::ranges::find(factors_, item.name_, &factor::name_) != factors_.end())
        {
            throw diagnostic("factor '" + item.name_ + "' is defined twice");
        }
        factors_.push_back(std::move(item));
    };
    for (const auto& item : inputs_.currencies_)
    {
        if (!usable(item.rate_, item.volatility_) || !(item.spot_ > 0) ||
            !std::isfinite(item.spot_))
        {
            throw diagnostic("invalid currency " + item.code_);
        }
        if (item.code_ != inputs_.reporting_)
        {
            add({item.code_,
                std::log(item.spot_),
                home->rate_ - item.rate_ - 0.5 * item.volatility_ * item.volatility_,
                item.volatility_});
        }
    }
    const auto        currencies = factors_.size();
    std::vector<bool> quanto(inputs_.equities_.size());
    for (const auto& item : inputs_.equities_)
    {
        const auto* quoted = find(item.currency_);
        if (quoted == nullptr || !usable(item.dividend_, item.volatility_) || !(item.spot_ > 0) ||
            !std::isfinite(item.spot_))
        {
            throw diagnostic("invalid equity " + item.id_ + " or unknown currency");
        }
        add({"equity:" + item.currency_ + ":" + item.id_,
            std::log(item.spot_),
            quoted->rate_ - item.dividend_ - 0.5 * item.volatility_ * item.volatility_,
            item.volatility_});
    }
    for (const auto& item : inputs_.rates_)
    {
        if (!usable(item.initial_, item.volatility_) || !std::isfinite(item.drift_))
        {
            throw diagnostic("invalid rate " + item.key_);
        }
        add({item.key_, item.initial_, item.drift_, item.volatility_});
    }
    const auto n = factors_.size();
    if (n > kMaxFactors)
    {
        throw diagnostic("too many factors");
    }
    correlation_.assign(n * n, 0.0);
    for (std::size_t i = 0; i < n; ++i)
    {
        correlation_[i * n + i] = 1;
    }
    for (const auto& [names, value] : inputs_.correlations_)
    {
        const auto a = std::ranges::find(factors_, names.first, &factor::name_);
        const auto b = std::ranges::find(factors_, names.second, &factor::name_);
        if (a == factors_.end() || b == factors_.end() || a == b || !(std::abs(value) <= 1))
        {
            throw diagnostic("invalid correlation of " + names.first + " and " + names.second);
        }
        const auto i            = static_cast<std::size_t>(a - factors_.begin());
        const auto j            = static_cast<std::size_t>(b - factors_.begin());
        correlation_[i * n + j] = value;
        correlation_[j * n + i] = value;
    }
    root_ = cholesky(correlation_, n);

    // An equity quoted abroad drifts differently in the reporting measure.
    for (std::size_t e = 0; e < inputs_.equities_.size(); ++e)
    {
        const auto& item = inputs_.equities_[e];
        if (item.currency_ == inputs_.reporting_)
        {
            continue;
        }
        const auto at = std::ranges::find(factors_, item.currency_, &factor::name_);
        factors_[currencies + e].drift_ -=
            covariance(currencies + e, static_cast<std::size_t>(at - factors_.begin()));
    }
}

double joint_model::covariance(std::size_t a, std::size_t b) const
{
    return correlation_[a * factors_.size() + b] * factors_[a].volatility_ *
           factors_[b].volatility_;
}

std::optional<joint_model::mapping> joint_model::map(const ir::observable& item) const
{
    const auto at = [&](std::string_view name) -> std::optional<std::size_t>
    {
        const auto found = std::ranges::find(factors_, name, &factor::name_);
        if (found == factors_.end())
        {
            return {};
        }
        return static_cast<std::size_t>(found - factors_.begin());
    };
    mapping result;
    switch (item.kind_)
    {
    case ir::observable_kind::equity:
    case ir::observable_kind::rate:
    case ir::observable_kind::cms:
        if (const auto found = at(item.key()))
        {
            result.terms_.emplace_back(*found, 1.0);
            result.level_ = item.kind_ != ir::observable_kind::equity;
            return result;
        }
        return {};
    case ir::observable_kind::fx:
        for (const auto& [code, sign] :
            {std::pair{item.currency_, 1.0}, std::pair{item.quote_currency_, -1.0}})
        {
            if (code == inputs_.reporting_)
            {
                continue;
            }
            const auto found = at(code);
            if (!found)
            {
                return {};
            }
            result.terms_.emplace_back(*found, sign);
        }
        return result;
    default:
        return {};
    }
}

std::optional<double> joint_model::discount(std::string_view currency, day date) const
{
    if (currency != inputs_.reporting_)
    {
        return {};
    }
    const auto home = std::ranges::find(inputs_.currencies_, currency, &currency_factor::code_);
    return std::exp(-home->rate_ * years(inputs_.valuation_date_, date));
}

std::optional<lognormal> joint_model::distribution(const ir::observable& item, day fixing) const
{
    const auto found = map(item);
    if (!found || found->level_ || fixing < inputs_.valuation_date_)
    {
        return {};
    }
    const double t        = years(inputs_.valuation_date_, fixing);
    double       mean     = 0;
    double       variance = 0;
    for (const auto& [i, sign] : found->terms_)
    {
        mean += sign * (factors_[i].start_ + factors_[i].drift_ * t);
        for (const auto& [j, other] : found->terms_)
        {
            variance += sign * other * covariance(i, j) * t;
        }
    }
    variance = std::max(variance, 0.0);
    return lognormal{std::exp(mean + 0.5 * variance), std::sqrt(variance)};
}

std::optional<diffusion> joint_model::process(const ir::observable& item) const
{
    const day  later = inputs_.valuation_date_ + std::chrono::days(365);
    const auto law   = distribution(item, later);
    const auto unit  = discount(inputs_.reporting_, later);
    const auto now   = distribution(item, inputs_.valuation_date_);
    if (!law || !unit || !now)
    {
        return {};
    }
    const double rate  = -std::log(*unit);
    const double drift = std::log(law->forward_ / now->forward_);
    return diffusion{now->forward_, law->deviation_, rate, rate - drift};
}

std::vector<std::string> joint_model::unsupported(std::span<const ir::slot> slots) const
{
    std::vector<std::string> result;
    for (const auto& slot : slots)
    {
        if (!slot.known_ && !map(slot.observable_))
        {
            result.push_back("the joint model does not cover " + slot.observable_.key());
        }
    }
    return result;
}

void joint_model::simulate(std::span<const ir::slot> slots,
    std::uint64_t                                    seed,
    std::uint64_t                                    first,
    exec::path_batch&                                batch) const
{
    struct request
    {
        std::size_t row_;
        mapping     map_;
    };
    std::map<day, std::vector<request>> dates;
    for (std::size_t i = 0; i < slots.size(); ++i)
    {
        if (!slots[i].known_)
        {
            auto found = map(slots[i].observable_);
            if (!found)
            {
                throw diagnostic("the joint model does not cover " + slots[i].observable_.key());
            }
            dates[slots[i].fixing_].push_back({i, std::move(*found)});
        }
    }
    const auto          n = factors_.size();
    std::vector<double> state(n);
    std::vector<double> draw(n);
    for (std::size_t p = 0; p < batch.paths_; ++p)
    {
        for (std::size_t i = 0; i < n; ++i)
        {
            state[i] = factors_[i].start_;
        }
        day           at   = inputs_.valuation_date_;
        std::uint64_t step = 0;
        for (const auto& [date, rows] : dates)
        {
            const double dt   = years(at, date);
            const double root = std::sqrt(dt);
            for (std::size_t i = 0; i < n; ++i)
            {
                draw[i] = detail::normal(seed, first + p, step++);
            }
            for (std::size_t i = 0; i < n; ++i)
            {
                double shock = 0;
                for (std::size_t j = 0; j <= i; ++j)
                {
                    shock += root_[i * n + j] * draw[j];
                }
                state[i] += factors_[i].drift_ * dt + factors_[i].volatility_ * root * shock;
            }
            at = date;
            for (const auto& item : rows)
            {
                double sum = 0;
                for (const auto& [i, sign] : item.map_.terms_)
                {
                    sum += sign * state[i];
                }
                batch.set(item.row_, p, item.map_.level_ ? sum : std::exp(sum));
            }
        }
    }
}
}  // namespace xscript::pricing
