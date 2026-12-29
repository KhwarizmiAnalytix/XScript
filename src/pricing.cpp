// SPDX-FileCopyrightText: Copyright (c) 2026 XSigma

// The planner and the Monte Carlo provider.

#include "xscript/pricing.h"

#include <algorithm>
#include <cmath>

namespace xscript::pricing
{
namespace
{
constexpr std::uint64_t kMaxSamples = 100'000'000;
constexpr std::size_t   kChunk      = 4096;

// Conditions that no provider may work around.
std::vector<std::string> common_reasons(const problem& request)
{
    std::vector<std::string> result;
    const day                today = request.model_.valuation_date();
    if (request.contract_.through_ && *request.contract_.through_ > today)
    {
        result.push_back("the contract is advanced past the valuation date");
    }
    for (const auto& slot : request.contract_.slots_)
    {
        if (!slot.known_ && slot.fixing_ < today)
        {
            result.push_back("missing historical fixing " + slot.observable_.key() + "@" +
                             iso_date(slot.fixing_) + "; advance the contract with history");
        }
    }
    for (const auto& rule : request.contract_.payments_)
    {
        const auto& payment = rule.payment_;
        if (payment.date_ < today)
        {
            result.push_back("payment " + std::to_string(payment.id_) +
                             " is due before the valuation date; advance the contract");
        }
        else if (const auto factor = request.model_.discount(payment.currency_, payment.date_);
            !factor || !std::isfinite(*factor) || *factor <= 0)
        {
            result.push_back("the model cannot discount " + payment.currency_);
        }
    }
    return result;
}

class monte_carlo final : public provider
{
public:
    explicit monte_carlo(kernel_source native) : native_(std::move(native)) {}
    std::string    name() const override { return "monte-carlo"; }
    pricing_method method() const override { return pricing_method::monte_carlo; }

    std::vector<std::string> unsupported(const problem& request) const override
    {
        std::vector<std::string> result;
        const auto*              paths = dynamic_cast<const path_model*>(&request.model_);
        if (paths == nullptr)
        {
            result.push_back("the model cannot generate paths");
        }
        else
        {
            result = paths->unsupported(request.contract_.slots_);
        }
        for (const auto& slot : request.contract_.slots_)
        {
            if (slot.observable_.kind_ == ir::observable_kind::exercise && !slot.known_)
            {
                result = {"the contract has an exercise right; use the regression provider"};
                break;
            }
        }
        const auto backend = request.options_.backend_;
        if (backend == compute_backend::cuda || backend == compute_backend::hip)
        {
            result.push_back("no GPU backend is available");
        }
        if (backend == compute_backend::cpu && !native_)
        {
            result.push_back("no native compiler was supplied");
        }
        if (request.options_.samples_ < 2 || request.options_.samples_ > kMaxSamples)
        {
            result.push_back("samples must be between 2 and 100000000");
        }
        return result;
    }

    pricing_result price(const problem& request) const override
    {
        const auto& paths   = dynamic_cast<const path_model&>(request.model_);
        const auto& program = request.program_;
        const bool  native  = request.options_.backend_ == compute_backend::cpu ||
                            (request.options_.backend_ == compute_backend::automatic && native_);
        const auto entry = native ? native_(program) : nullptr;

        std::vector<std::string> currencies;
        std::vector<std::size_t> column;
        std::vector<double>      factors;
        for (const auto& payment : program.payments_)
        {
            auto found = std::ranges::find(currencies, payment.currency_);
            column.push_back(static_cast<std::size_t>(found - currencies.begin()));
            if (found == currencies.end())
            {
                currencies.push_back(payment.currency_);
            }
            factors.push_back(
                request.signs_[factors.size()] *
                request.model_.discount(payment.currency_, payment.date_).value_or(0));
        }

        // Welford's running mean and sum of squares, one per currency.
        std::vector<double> mean(currencies.size());
        std::vector<double> squares(currencies.size());
        std::vector<double> value(currencies.size());
        exec::workspace     space;
        const auto          samples = request.options_.samples_;
        for (std::uint64_t done = 0; done < samples;)
        {
            const auto size =
                static_cast<std::size_t>(std::min<std::uint64_t>(kChunk, samples - done));
            auto batch = exec::make_batch(program, size);
            paths.simulate(program.slots_, request.options_.seed_, done, batch);
            exec::run(program, batch, space, entry);
            const auto& results = space.results_;
            for (std::size_t p = 0; p < size; ++p)
            {
                if (results.status_[p].code_ != kernel::status_code::ok)
                {
                    throw diagnostic("path " + std::to_string(done + p) + ": " +
                                     exec::describe(program, results.status_[p]));
                }
                std::ranges::fill(value, 0.0);
                for (std::size_t k = 0; k < factors.size(); ++k)
                {
                    value[column[k]] += factors[k] * results.amounts_[k * size + p];
                }
                const auto count = static_cast<double>(done + p + 1);
                for (std::size_t c = 0; c < value.size(); ++c)
                {
                    const double delta = value[c] - mean[c];
                    mean[c] += delta / count;
                    squares[c] += delta * (value[c] - mean[c]);
                }
            }
            done += size;
        }

        pricing_result result;
        result.backend_ = native ? compute_backend::cpu : compute_backend::interpreter;
        result.samples_ = samples;
        const auto n    = static_cast<double>(samples);
        for (std::size_t c = 0; c < currencies.size(); ++c)
        {
            result.values_.emplace(currencies[c], mean[c]);
            result.errors_.emplace(currencies[c], std::sqrt(squares[c] / (n - 1) / n));
        }
        result.notes_.push_back("seed " + std::to_string(request.options_.seed_) +
                                ", independent paths; the error is one standard error");
        return result;
    }

private:
    kernel_source native_;
};

// Value is signed from one party's side.
struct side
{
    std::string              party_;
    std::vector<double>      signs_;
    std::vector<std::string> reasons_;
};

side orient(const ir::contract_ir& contract, const std::string& requested)
{
    side result;
    result.party_ = requested;
    if (result.party_.empty() && !contract.payments_.empty())
    {
        result.party_ = contract.payments_.front().payment_.receiver_;
        for (const auto& rule : contract.payments_)
        {
            if (rule.payment_.receiver_ != result.party_)
            {
                result.reasons_.emplace_back("payments go both ways; set perspective_");
                break;
            }
        }
    }
    for (const auto& rule : contract.payments_)
    {
        const auto& payment = rule.payment_;
        if (payment.receiver_ != result.party_ && payment.payer_ != result.party_ &&
            result.reasons_.empty())
        {
            result.reasons_.push_back(result.party_ + " is not a party to every payment");
        }
        result.signs_.push_back(payment.receiver_ == result.party_ ? 1.0 : -1.0);
    }
    return result;
}

struct prepared
{
    ir::contract_ir  contract_;
    exec::executable program_;
    explicit prepared(const contract& trade)
        : contract_(ir::inspect(trade)), program_(exec::lower(contract_))
    {
    }
};

std::vector<candidate> assess(const std::vector<std::shared_ptr<const provider>>& providers,
    const problem&                                                                request,
    const side&                                                                   view)
{
    auto shared = common_reasons(request);
    shared.insert(shared.end(), view.reasons_.begin(), view.reasons_.end());
    std::vector<candidate> result;
    for (const auto& item : providers)
    {
        if (request.options_.method_ != pricing_method::automatic &&
            request.options_.method_ != item->method())
        {
            continue;
        }
        candidate entry{item->name(), item->method(), shared};
        auto      own = item->unsupported(request);
        entry.reasons_.insert(entry.reasons_.end(), own.begin(), own.end());
        result.push_back(std::move(entry));
    }
    return result;
}
}  // namespace

std::shared_ptr<const provider> monte_carlo_provider(kernel_source native)
{
    return std::make_shared<monte_carlo>(std::move(native));
}

void planner::add(std::shared_ptr<const provider> item)
{
    if (!item || item->method() == pricing_method::automatic)
    {
        throw diagnostic("a provider needs a method");
    }
    const auto name = item->name();
    if (std::ranges::any_of(providers_, [&](const auto& x) { return x->name() == name; }))
    {
        throw diagnostic("provider '" + name + "' is already registered");
    }
    const auto before = [](const auto& a, const auto& b)
    { return a->method() != b->method() ? a->method() < b->method() : a->name() < b->name(); };
    providers_.insert(std::ranges::upper_bound(providers_, item, before), std::move(item));
}

std::vector<candidate> planner::inspect(
    const contract& trade, const model& market, const pricing_options& options) const
{
    const prepared data(trade);
    const auto     view = orient(data.contract_, options.perspective_);
    return assess(providers_,
        {data.contract_, data.program_, market, options, view.party_, view.signs_},
        view);
}

pricing_result planner::price(
    const contract& trade, const model& market, const pricing_options& options) const
{
    const prepared data(trade);
    const auto     view = orient(data.contract_, options.perspective_);
    const problem request{data.contract_, data.program_, market, options, view.party_, view.signs_};
    const auto    candidates = assess(providers_, request, view);
    std::string   refused;
    for (const auto& entry : candidates)
    {
        if (!entry.eligible())
        {
            refused += "; " + entry.provider_ + ": " + entry.reasons_.front();
            continue;
        }
        const auto chosen = std::ranges::find_if(
            providers_, [&](const auto& x) { return x->name() == entry.provider_; });
        auto result            = (*chosen)->price(request);
        result.provider_       = entry.provider_;
        result.method_         = entry.method_;
        result.model_id_       = market.id();
        result.model_version_  = market.version();
        result.valuation_date_ = market.valuation_date();
        result.perspective_    = view.party_;
        std::string why        = "selected " + entry.provider_;
        if (options.method_ == pricing_method::automatic)
        {
            why += " automatically, as the first eligible method";
        }
        result.notes_.insert(result.notes_.begin(), why + refused);
        return result;
    }
    throw diagnostic("no provider can price this request" +
                     (refused.empty() ? std::string(": none has the requested method") : refused));
}
}  // namespace xscript::pricing
