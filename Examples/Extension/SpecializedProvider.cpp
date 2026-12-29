// SPDX-FileCopyrightText: Copyright (c) 2026 XSigma

// A research pricer as an extension, using public headers only.
//
// A model with its own semi-analytical representation of a terminal
// distribution (an integral representation under a Cheyette model, say) exposes
// it as points and weights. The provider evaluates the unchanged contract at
// those points. XScript contains no formula of that model, and the lognormal
// stand-in below exists only so that the plumbing can be checked.

#include "xscript/black_scholes.h"

#include <cmath>
#include <exception>
#include <iostream>
#include <memory>
#include <numbers>
#include <stdexcept>

namespace ts = xscript;
namespace ex = xscript::exec;
namespace px = xscript::pricing;

namespace
{
struct rule
{
    std::vector<double> points_;
    std::vector<double> weights_;  // sum to one
};

// The capability a specialised model adds.
class density_model : public virtual px::model
{
public:
    // Nothing unless the model's assumptions cover this observable.
    virtual std::optional<rule> density(const ts::ir::observable& item, ts::day fixing) const = 0;
};

class density_provider final : public px::provider
{
public:
    std::string        name() const override { return "research-density"; }
    px::pricing_method method() const override { return px::pricing_method::semi_analytical; }

    std::vector<std::string> unsupported(const px::problem& request) const override
    {
        const auto* model = dynamic_cast<const density_model*>(&request.model_);
        if (model == nullptr)
        {
            return {"the model has no density representation"};
        }
        if (!request.contract_.events_.empty() || request.contract_.slots_.size() != 1 ||
            request.contract_.slots_[0].known_)
        {
            return {"one terminal observation without path dependence is required"};
        }
        const auto& slot = request.contract_.slots_[0];
        if (!model->density(slot.observable_, slot.fixing_))
        {
            return {"the model's assumptions do not cover " + slot.observable_.key()};
        }
        for (const auto& item : request.contract_.payments_)
        {
            if (item.payment_.currency_ != slot.observable_.currency_)
            {
                return {"payment in another currency needs a change of measure"};
            }
        }
        return {};
    }

    px::pricing_result price(const px::problem& request) const override
    {
        const auto& model = dynamic_cast<const density_model&>(request.model_);
        const auto& slot  = request.contract_.slots_[0];
        const auto  found = model.density(slot.observable_, slot.fixing_);
        if (!found)
        {
            throw ts::diagnostic("research-density: not covered by the model");
        }
        const rule& grid  = *found;
        auto        batch = ex::make_batch(request.program_, grid.points_.size());
        for (std::size_t p = 0; p < grid.points_.size(); ++p)
        {
            batch.set(0, p, grid.points_[p]);
        }
        ex::workspace space;
        ex::run(request.program_, batch, space);
        px::pricing_result result;
        for (std::size_t p = 0; p < grid.points_.size(); ++p)
        {
            const auto flows = ex::cash_flows(request.program_, space.results_, p);
            for (const auto& flow : flows)
            {
                const auto&  paid = flow.payment_;
                const double sign = paid.receiver_ == request.perspective_ ? 1 : -1;
                result.values_[paid.currency_] +=
                    sign * grid.weights_[p] * flow.amount_ *
                    model.discount(paid.currency_, paid.date_).value_or(0);
            }
        }
        result.samples_ = grid.points_.size();
        result.notes_.emplace_back("integrated over the model's own representation");
        return result;
    }
};

// Stand-in for a research model: flat rates and a lognormal density.
class stand_in final : public density_model
{
public:
    std::string           id() const override { return "stand-in"; }
    std::string           version() const override { return "0"; }
    ts::day               valuation_date() const override { return ts::parse_date("2027-01-05"); }
    std::optional<double> discount(std::string_view, ts::day date) const override
    {
        return std::exp(-0.02 * static_cast<double>((date - valuation_date()).count()) / 365);
    }
    std::optional<rule> density(const ts::ir::observable& item, ts::day) const override
    {
        if (item.id_ != "SX5E")
        {
            return {};
        }
        constexpr int size = 4000;
        rule          result;
        double        total = 0;
        for (int i = 0; i < size; ++i)
        {
            const double z = -8 + 16.0 * (i + 0.5) / size;
            result.points_.push_back(100 * std::exp(0.01 - 0.02 + 0.2 * z));
            result.weights_.push_back(std::exp(-0.5 * z * z));
            total += result.weights_.back();
        }
        for (auto& weight : result.weights_)
        {
            weight /= total;
        }
        return result;
    }
};

ts::contract call(const std::string& underlying)
{
    return ts::bind(ts::parse("language 2 trade Call(seller: Party, buyer: Party, "
                              "underlying: Equity<EUR>) { pay seller -> buyer on 2028-01-05 "
                              "amount max(observe(underlying, 2028-01-05) - EUR 100, EUR 0) }"),
        {{"seller", "A"}, {"buyer", "B"}, {"underlying", underlying}});
}

void require(bool ok, const char* what)
{
    if (!ok)
    {
        throw std::runtime_error(what);
    }
}
}  // namespace

int main()
{
    try
    {
        px::planner planner;
        planner.add(std::make_shared<density_provider>());
        const stand_in model;
        const auto     result = planner.price(call("SX5E"), model);
        require(std::abs(result.values_.at("EUR") - 8.34940577) < 1e-4, "reference value");

        auto refused = [&](const ts::contract& trade, const px::model& market)
        {
            try
            {
                planner.price(trade, market);
            }
            catch (const ts::diagnostic&)
            {
                return true;
            }
            return false;
        };
        require(refused(call("DAX"), model), "assumptions are checked");
        const px::black_scholes other(
            {"SX5E", "EUR", 100, 0.02, 0.01, 0.2, ts::parse_date("2027-01-05")});
        require(refused(call("SX5E"), other), "another model has no such representation");
        std::cout << "Extension example passed\n";
        return 0;
    }
    catch (const std::exception& e)
    {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
