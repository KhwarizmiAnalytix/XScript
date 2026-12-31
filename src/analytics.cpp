// SPDX-FileCopyrightText: Copyright (c) 2026 XSigma

// Providers for one lognormal observation, and the Black-Scholes reference
// model.

#include "random.h"
#include "xscript/black_scholes.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <numeric>

namespace xscript::pricing
{
namespace
{
using op = ir::operation;

constexpr double      kInfinity  = std::numeric_limits<double>::infinity();
constexpr std::size_t kMaxPieces = 1000;

double cumulative(double x)
{
    return 0.5 * std::erfc(-x / std::numbers::sqrt2);
}

// ---------------------------------------------------------------- one observation

// What one payment depends on. A sum of expectations is exact even when the
// payments observe different dates, so each is matched on its own.
struct terminal
{
    std::optional<std::size_t> slot_;
    lognormal                  law_{};
    std::vector<std::size_t>   boundaries_;
};

struct decomposition
{
    std::vector<terminal>    payments_;
    std::vector<std::string> reasons_;
};

decomposition match(const problem& request)
{
    decomposition result;
    const auto    backend = request.options_.backend_;
    if (backend != compute_backend::automatic && backend != compute_backend::interpreter)
    {
        result.reasons_.emplace_back("analytical providers run on the interpreter only");
        return result;
    }
    const auto& contract = request.contract_;
    if (!contract.states_.empty() || !contract.events_.empty())
    {
        result.reasons_.emplace_back("the contract has state or events");
        return result;
    }
    const auto* law = dynamic_cast<const lognormal_model*>(&request.model_);
    if (law == nullptr)
    {
        result.reasons_.emplace_back("the model gives no lognormal distribution");
        return result;
    }
    for (const auto& rule : contract.payments_)
    {
        std::vector<std::size_t> pending{rule.amount_};
        for (const auto& test : rule.conditions_)
        {
            pending.push_back(test.node_);
        }
        std::vector<bool> seen(contract.nodes_.size());
        terminal          found;
        while (!pending.empty())
        {
            const auto id = pending.back();
            pending.pop_back();
            if (seen[id])
            {
                continue;
            }
            seen[id]         = true;
            const auto& node = contract.nodes_[id];
            if (node.type_ == ir::value_type::boolean || node.op_ == op::maximum ||
                node.op_ == op::minimum || node.op_ == op::absolute || node.op_ == op::clamp)
            {
                found.boundaries_.push_back(id);
            }
            if (node.slot_ && !contract.slots_[*node.slot_].known_)
            {
                if (found.slot_ && *found.slot_ != *node.slot_)
                {
                    result.reasons_.emplace_back(
                        "a payment depends on more than one unknown observation");
                    return result;
                }
                found.slot_ = *node.slot_;
            }
            pending.insert(pending.end(), node.operands_.begin(), node.operands_.end());
        }
        if (found.slot_)
        {
            const auto& slot         = contract.slots_[*found.slot_];
            const auto  distribution = law->distribution(slot.observable_, slot.fixing_);
            if (!distribution)
            {
                result.reasons_.push_back("the model does not cover " + slot.observable_.key());
                return result;
            }
            found.law_ = *distribution;
            // The distribution is in the measure of the observable's currency.
            if (rule.payment_.currency_ != slot.observable_.currency_)
            {
                result.reasons_.emplace_back(
                    "payment in another currency needs a quanto or FX model");
                return result;
            }
        }
        result.payments_.push_back(found);
    }
    return result;
}

// ---------------------------------------------------------------- piecewise linear

// intercept_ + slope_ * s on (lower_, the next lower_).
struct piece
{
    double lower_;
    double intercept_;
    double slope_;
    double at(double s) const { return intercept_ + slope_ * s; }
};
using curve = std::vector<piece>;  // ascending, the first starts at 0

curve flat(double value)
{
    return {{0, value, 0}};
}

// Why a payoff has no closed form.
class nonlinear : public diagnostic
{
public:
    using diagnostic::diagnostic;
};

const piece& over(const curve& f, double s)
{
    auto after = std::ranges::upper_bound(f, s, {}, &piece::lower_);
    return *std::prev(after);
}

double inside(double lower, double upper)
{
    return std::isfinite(upper) ? std::midpoint(lower, upper) : 2 * lower + 1;
}

// Apply rule(pieces, lower, upper) on every interval on which all operands are
// linear.
template <class Rule> curve combine(std::span<const curve* const> operands, Rule rule)
{
    std::vector<double> edges;
    for (const auto* f : operands)
    {
        for (const auto& p : *f)
        {
            edges.push_back(p.lower_);
        }
    }
    std::ranges::sort(edges);
    edges.erase(std::ranges::unique(edges).begin(), edges.end());

    curve              result;
    std::vector<piece> pieces(operands.size());
    for (std::size_t i = 0; i < edges.size(); ++i)
    {
        const double lower = edges[i];
        const double upper = i + 1 < edges.size() ? edges[i + 1] : kInfinity;
        for (std::size_t k = 0; k < operands.size(); ++k)
        {
            pieces[k] = over(*operands[k], inside(lower, upper));
        }
        rule(std::span<const piece>(pieces), lower, upper, result);
        if (result.size() > kMaxPieces)
        {
            throw nonlinear{"the payoff has too many pieces"};
        }
    }
    return result;
}

double constant_of(const piece& p)
{
    if (p.slope_ != 0)
    {
        throw nonlinear{"the payoff is not piecewise linear in the observation"};
    }
    return p.intercept_;
}

// Split where two lines cross, then let pick(s) give the line on each side.
template <class Pick>
void crossing(const piece& x, const piece& y, double lower, double upper, curve& out, Pick pick)
{
    std::vector<double> cuts{lower};
    if (x.slope_ != y.slope_)
    {
        const double root = (y.intercept_ - x.intercept_) / (x.slope_ - y.slope_);
        if (root > lower && root < upper)
        {
            cuts.push_back(root);
        }
    }
    for (std::size_t i = 0; i < cuts.size(); ++i)
    {
        const double end   = i + 1 < cuts.size() ? cuts[i + 1] : upper;
        const piece  value = pick(inside(cuts[i], end));
        out.push_back({cuts[i], value.intercept_, value.slope_});
    }
}

curve operate(op operation, std::span<const curve* const> operands)
{
    return combine(operands,
        [&](std::span<const piece> x, double lower, double upper, curve& out)
        {
            auto emit = [&](double intercept, double slope)
            { out.push_back({lower, intercept, slope}); };
            auto compare = [&](auto test)
            {
                crossing(x[0],
                    x[1],
                    lower,
                    upper,
                    out,
                    [&](double s)
                    { return piece{0, test(x[0].at(s), x[1].at(s)) ? 1.0 : 0.0, 0}; });
            };
            auto extreme = [&](const piece& a, const piece& b, double from, double to, bool low)
            {
                crossing(a,
                    b,
                    from,
                    to,
                    out,
                    [&](double s) { return (a.at(s) < b.at(s)) == low ? a : b; });
            };
            switch (operation)
            {
            case op::add:
                emit(x[0].intercept_ + x[1].intercept_, x[0].slope_ + x[1].slope_);
                break;
            case op::subtract:
                emit(x[0].intercept_ - x[1].intercept_, x[0].slope_ - x[1].slope_);
                break;
            case op::multiply:
            case op::convert:
            {
                const bool   left   = x[0].slope_ == 0;
                const double factor = constant_of(left ? x[0] : x[1]);
                const auto&  other  = left ? x[1] : x[0];
                emit(factor * other.intercept_, factor * other.slope_);
                break;
            }
            case op::divide:
            {
                const double divisor = constant_of(x[1]);
                if (divisor == 0)
                {
                    throw nonlinear{"division by zero"};
                }
                emit(x[0].intercept_ / divisor, x[0].slope_ / divisor);
                break;
            }
            case op::less:
                compare([](double a, double b) { return a < b; });
                break;
            case op::less_equal:
                compare([](double a, double b) { return a <= b; });
                break;
            case op::greater:
                compare([](double a, double b) { return a > b; });
                break;
            case op::greater_equal:
                compare([](double a, double b) { return a >= b; });
                break;
            case op::equal:
                compare([](double a, double b) { return a == b; });
                break;
            case op::not_equal:
                compare([](double a, double b) { return a != b; });
                break;
            case op::logical_not:
                emit(constant_of(x[0]) == 0 ? 1 : 0, 0);
                break;
            case op::logical_and:
                emit(constant_of(x[0]) != 0 && constant_of(x[1]) != 0 ? 1 : 0, 0);
                break;
            case op::logical_or:
                emit(constant_of(x[0]) != 0 || constant_of(x[1]) != 0 ? 1 : 0, 0);
                break;
            case op::minimum:
                extreme(x[0], x[1], lower, upper, true);
                break;
            case op::maximum:
                extreme(x[0], x[1], lower, upper, false);
                break;
            case op::absolute:
                extreme(x[0], {0, -x[0].intercept_, -x[0].slope_}, lower, upper, false);
                break;
            case op::select:
            {
                const auto& chosen = constant_of(x[0]) != 0 ? x[1] : x[2];
                emit(chosen.intercept_, chosen.slope_);
                break;
            }
            default:
                throw nonlinear{"the payoff uses an operator without a closed form"};
            }
        });
}

curve linearize(
    const ir::contract_ir& contract, const ir::node& node, const std::vector<curve>& nodes)
{
    if (node.op_ == op::constant || node.op_ == op::input)
    {
        return flat(node.value_);
    }
    else if (node.op_ == op::observe)
    {
        const auto& slot = contract.slots_[node.slot_.value_or(0)];
        return slot.known_ ? flat(*slot.known_) : curve{{0, 0, 1}};
    }
    else
    {
        std::vector<const curve*> operands;
        operands.reserve(node.operands_.size());
        for (auto id : node.operands_)
        {
            operands.push_back(&nodes[id]);
        }
        // clamp is max(low, min(x, high)).
        if (node.op_ == op::clamp)
        {
            auto bound = [](const curve& f) { return f.size() == 1 && f[0].slope_ == 0; };
            if (!bound(*operands[1]) || !bound(*operands[2]) ||
                operands[1]->front().intercept_ > operands[2]->front().intercept_)
            {
                throw nonlinear{"clamp needs constant bounds in order"};
            }
            const curve* first[]  = {operands[0], operands[2]};
            const curve  capped   = operate(op::minimum, first);
            const curve* second[] = {operands[1], &capped};
            return operate(op::maximum, second);
        }
        else
        {
            return operate(node.op_, operands);
        }
    }
}

// The amount of each payment as a function of the observation, zero where it is
// not paid.
std::vector<curve> payoffs(const problem& request)
{
    const auto&        contract = request.contract_;
    std::vector<curve> nodes;
    nodes.reserve(contract.nodes_.size());
    for (const auto& node : contract.nodes_)
    {
        nodes.push_back(linearize(contract, node, nodes));
    }
    std::vector<curve> result;
    for (const auto& rule : contract.payments_)
    {
        curve amount = nodes[rule.amount_];
        for (const auto& test : rule.conditions_)
        {
            const curve* operands[] = {&nodes[test.node_], &amount};
            amount                  = combine(operands,
                [&](std::span<const piece> x, double lower, double, curve& out)
                {
                    const bool holds = (constant_of(x[0]) != 0) == test.expected_;
                    out.push_back({lower, holds ? x[1].intercept_ : 0, holds ? x[1].slope_ : 0});
                });
        }
        result.push_back(std::move(amount));
    }
    return result;
}

// E[f(S)] for lognormal S with a positive deviation.
double expectation(const curve& f, const lognormal& law)
{
    const double v = law.deviation_;
    // P(S > k) and E[S; S > k].
    auto above = [&](double k, double shift)
    {
        if (k <= 0)
        {
            return 1.0;
        }
        return std::isfinite(k) ? cumulative((std::log(law.forward_ / k) + shift) / v) : 0.0;
    };
    double result = 0;
    for (std::size_t i = 0; i < f.size(); ++i)
    {
        const double lower = f[i].lower_;
        const double upper = i + 1 < f.size() ? f[i + 1].lower_ : kInfinity;
        const double half  = 0.5 * v * v;
        result += f[i].intercept_ * (above(lower, -half) - above(upper, -half)) +
                  f[i].slope_ * law.forward_ * (above(lower, half) - above(upper, half));
    }
    return result;
}

// ---------------------------------------------------------------- providers

// Signed discount factor of one payment.
double factor(const problem& request, std::size_t k)
{
    const auto& item = request.program_.payments_[k];
    return request.signs_[k] * request.model_.discount(item.currency_, item.date_).value_or(0);
}

// Payment amounts, one row per payment, with one observation taking the given
// values. Unrelated observations stay absent, and unrelated payments unpaid.
std::vector<double> evaluate_at(const problem& request,
    std::size_t                                payment,
    const terminal&                            found,
    const std::vector<double>&                 points)
{
    exec::executable single = request.program_;
    single.payments_        = {request.program_.payments_[payment]};
    single.outputs_         = {request.program_.outputs_[payment]};
    auto batch              = exec::make_batch(single, points.size());
    for (std::size_t p = 0; found.slot_ && p < points.size(); ++p)
    {
        batch.set(*found.slot_, p, points[p]);
    }
    exec::workspace space;
    exec::run(single, batch, space);
    for (const auto& status : space.results_.status_)
    {
        if (status.code_ != kernel::status_code::ok)
        {
            throw diagnostic(exec::describe(single, status));
        }
    }
    return std::move(space.results_.amounts_);
}

// With nothing random a payment is evaluated once, with its own boundaries.
bool certain(const terminal& found)
{
    return !found.slot_ || !(found.law_.deviation_ > 0);
}

class closed_form final : public provider
{
public:
    std::string    name() const override { return "lognormal-closed-form"; }
    pricing_method method() const override { return pricing_method::closed_form; }

    std::vector<std::string> unsupported(const problem& request) const override
    {
        auto found = match(request);
        if (found.reasons_.empty())
        {
            try
            {
                payoffs(request);
            }
            catch (const nonlinear& e)
            {
                found.reasons_.emplace_back(e.what());
            }
        }
        return found.reasons_;
    }

    pricing_result price(const problem& request) const override
    {
        const auto     found   = match(request);
        const auto     amounts = payoffs(request);
        pricing_result result;
        for (std::size_t k = 0; k < amounts.size(); ++k)
        {
            const auto&  item   = found.payments_[k];
            const double amount = certain(item)
                                      ? evaluate_at(request, k, item, {item.law_.forward_}).front()
                                      : expectation(amounts[k], item.law_);
            const double value  = factor(request, k) * amount;
            if (!std::isfinite(value))
            {
                throw diagnostic("closed form produced a non-finite value");
            }
            result.values_[request.program_.payments_[k].currency_] += value;
        }
        return result;
    }
};

// Locate discontinuities independently of the size and shape of the payout.
// An empty curve marks a nonlinear subtree. Its siblings can still supply
// exact breakpoints, e.g. a linear range test guarding a quadratic payment.
std::vector<curve> partitions(const ir::contract_ir& contract)
{
    std::vector<curve> nodes;
    nodes.reserve(contract.nodes_.size());
    for (const auto& node : contract.nodes_)
    {
        if (std::ranges::any_of(node.operands_, [&](auto i) { return nodes[i].empty(); }))
        {
            nodes.emplace_back();
            continue;
        }
        try
        {
            nodes.push_back(linearize(contract, node, nodes));
        }
        catch (const nonlinear&)
        {
            nodes.emplace_back();
        }
    }
    return nodes;
}

class quadrature final : public provider
{
public:
    std::string    name() const override { return "lognormal-quadrature"; }
    pricing_method method() const override { return pricing_method::semi_analytical; }

    std::vector<std::string> unsupported(const problem& request) const override
    {
        auto found = match(request);
        if (found.reasons_.empty())
        {
            const auto pieces = partitions(request.contract_);
            for (const auto& payment : found.payments_)
            {
                for (auto id : payment.boundaries_)
                {
                    if (!certain(payment) && pieces[id].empty() &&
                        request.contract_.nodes_[id].type_ == ir::value_type::boolean)
                    {
                        return {"quadrature cannot locate a nonlinear decision boundary"};
                    }
                }
            }
        }
        if (!(request.options_.tolerance_ > 0))
        {
            found.reasons_.emplace_back("the tolerance must be positive");
        }
        return found.reasons_;
    }

    pricing_result price(const problem& request) const override
    {
        const auto     found  = match(request);
        const auto     pieces = partitions(request.contract_);
        pricing_result result;
        for (std::size_t k = 0; k < found.payments_.size(); ++k)
        {
            const auto& currency = request.program_.payments_[k].currency_;
            const auto  item     = integrate(request, k, found.payments_[k], pieces);
            result.values_[currency] += factor(request, k) * item.value_;
            result.errors_[currency] += std::abs(factor(request, k)) * item.change_;
            result.samples_ += item.points_;
            result.converged_ = result.converged_ && item.converged_;
        }
        if (!result.converged_ && !request.options_.allow_approximation_)
        {
            throw diagnostic(
                "quadrature did not reach the tolerance; raise it or set allow_approximation_");
        }
        result.notes_.emplace_back(result.converged_
                                       ? "numerical integration; the error is not a bound"
                                       : "numerical integration did not reach the tolerance");
        return result;
    }

private:
    struct integral
    {
        double      value_     = 0;
        double      change_    = 0;
        std::size_t points_    = 0;
        bool        converged_ = true;
    };

    // Two-point Gauss integration uses interior points only, so a jump at an
    // endpoint never contributes mass to either adjacent interval.
    static integral integrate(const problem& request,
        std::size_t                          k,
        const terminal&                      found,
        const std::vector<curve>&            pieces)
    {
        integral result;
        if (certain(found))
        {
            result.value_ = evaluate_at(request, k, found, {found.law_.forward_}).front();
            return result;
        }
        constexpr double      kWidth = 10;
        constexpr std::size_t kFirst = 256;
        constexpr std::size_t kLast  = std::size_t{1} << 17U;
        const double          v      = found.law_.deviation_;
        std::vector<double>   cuts{-kWidth, kWidth};
        for (auto id : found.boundaries_)
        {
            for (const auto& piece : pieces[id])
            {
                if (piece.lower_ <= 0)
                {
                    continue;
                }
                const double z = std::log(piece.lower_ / found.law_.forward_) / v + 0.5 * v;
                if (z > -kWidth && z < kWidth)
                {
                    cuts.push_back(z);
                }
            }
        }
        std::ranges::sort(cuts);
        cuts.erase(std::ranges::unique(cuts).begin(), cuts.end());
        std::optional<double> previous;
        for (std::size_t intervals = kFirst;; intervals *= 2)
        {
            std::vector<double> points;
            std::vector<double> weights;
            points.reserve(2 * intervals);
            weights.reserve(2 * intervals);
            for (std::size_t i = 1; i < cuts.size(); ++i)
            {
                const double width = cuts[i] - cuts[i - 1];
                const auto   count = std::max<std::size_t>(1,
                    static_cast<std::size_t>(
                        std::ceil(width * static_cast<double>(intervals) / (2 * kWidth))));
                const double half  = width / (2 * static_cast<double>(count));
                for (std::size_t j = 0; j < count; ++j)
                {
                    const double centre = cuts[i - 1] + (2 * static_cast<double>(j) + 1) * half;
                    for (double z :
                        {centre - half / std::numbers::sqrt3, centre + half / std::numbers::sqrt3})
                    {
                        points.push_back(found.law_.forward_ * std::exp(v * z - 0.5 * v * v));
                        weights.push_back(
                            half * std::exp(-0.5 * z * z) / std::sqrt(2 * std::numbers::pi));
                    }
                }
            }
            const auto amounts = evaluate_at(request, k, found, points);
            double     total   = 0;
            for (std::size_t p = 0; p < points.size(); ++p)
            {
                total += weights[p] * amounts[p];
            }
            result.value_  = total;
            result.points_ = points.size();
            if (previous)
            {
                result.change_ = std::abs(total - *previous);
                if (result.change_ <= request.options_.tolerance_)
                {
                    return result;
                }
            }
            if (intervals >= kLast)
            {
                result.converged_ = false;
                return result;
            }
            previous = total;
        }
    }
};

// ---------------------------------------------------------------- random numbers

double years(day from, day to)
{
    return static_cast<double>((to - from).count()) / 365.0;
}
}  // namespace

std::shared_ptr<const provider> closed_form_provider()
{
    return std::make_shared<closed_form>();
}

std::shared_ptr<const provider> quadrature_provider()
{
    return std::make_shared<quadrature>();
}

black_scholes::black_scholes(black_scholes_inputs inputs) : inputs_(std::move(inputs))
{
    if (!(inputs_.spot_ > 0) || !(inputs_.volatility_ >= 0) || !std::isfinite(inputs_.spot_) ||
        !std::isfinite(inputs_.volatility_) || !std::isfinite(inputs_.rate_) ||
        !std::isfinite(inputs_.dividend_))
    {
        throw diagnostic("Black-Scholes needs a positive spot and a non-negative volatility");
    }
}

bool black_scholes::covers(const ir::observable& item) const
{
    return item.kind_ == ir::observable_kind::equity && item.id_ == inputs_.underlying_ &&
           item.currency_ == inputs_.currency_;
}

std::optional<double> black_scholes::discount(std::string_view currency, day date) const
{
    if (currency != inputs_.currency_)
    {
        return {};
    }
    return std::exp(-inputs_.rate_ * years(inputs_.valuation_date_, date));
}

std::optional<lognormal> black_scholes::distribution(const ir::observable& item, day fixing) const
{
    if (!covers(item) || fixing < inputs_.valuation_date_)
    {
        return {};
    }
    const double t = years(inputs_.valuation_date_, fixing);
    return lognormal{inputs_.spot_ * std::exp((inputs_.rate_ - inputs_.dividend_) * t),
        inputs_.volatility_ * std::sqrt(t)};
}

std::optional<diffusion> black_scholes::process(const ir::observable& item) const
{
    if (!covers(item))
    {
        return {};
    }
    return diffusion{inputs_.spot_, inputs_.volatility_, inputs_.rate_, inputs_.dividend_};
}

std::vector<std::string> black_scholes::unsupported(std::span<const ir::slot> slots) const
{
    std::vector<std::string> result;
    for (const auto& slot : slots)
    {
        if (!slot.known_ && !covers(slot.observable_))
        {
            result.push_back("Black-Scholes on " + inputs_.underlying_ + " does not cover " +
                             slot.observable_.key());
        }
    }
    return result;
}

void black_scholes::simulate(std::span<const ir::slot> slots,
    std::uint64_t                                      seed,
    std::uint64_t                                      first,
    exec::path_batch&                                  batch) const
{
    // One Brownian path per simulated path, sampled at the fixing dates.
    std::map<day, std::vector<std::size_t>> dates;
    for (std::size_t i = 0; i < slots.size(); ++i)
    {
        if (!slots[i].known_)
        {
            dates[slots[i].fixing_].push_back(i);
        }
    }
    const double drift =
        inputs_.rate_ - inputs_.dividend_ - 0.5 * inputs_.volatility_ * inputs_.volatility_;
    for (std::size_t p = 0; p < batch.paths_; ++p)
    {
        double        level = std::log(inputs_.spot_);
        day           at    = inputs_.valuation_date_;
        std::uint64_t step  = 0;
        for (const auto& [date, rows] : dates)
        {
            const double dt = years(at, date);
            level += drift * dt +
                     inputs_.volatility_ * std::sqrt(dt) * detail::normal(seed, first + p, step++);
            at = date;
            for (auto row : rows)
            {
                batch.set(row, p, std::exp(level));
            }
        }
    }
}
}  // namespace xscript::pricing
