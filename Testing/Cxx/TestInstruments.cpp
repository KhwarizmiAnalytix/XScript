// SPDX-FileCopyrightText: Copyright (c) 2026 XSigma

#include "xscript/xscript.h"

#ifdef XSCRIPT_TEST_NATIVE_SWAP
#include "calendar/calendar_registry.h"
#include "calendar/calendar_single.h"
#include "curve/forecasting/discount_implied_forecasting_curve.h"
#include "curve/forecasting/index_curve.h"
#include "pricer/pricer.h"
#include "xscript/instruments.h"
#endif

#include <cmath>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <stdexcept>

#ifdef XSCRIPT_TEST_NATIVE_SWAP
namespace
{
class flat_curve final : public market::discount_curve
{
public:
    explicit flat_curve(datetime::date valuation) : market::discount_curve(valuation) {}
    double log_df(datetime::date date) const override
    {
        return -0.02 * static_cast<double>((date - valuation_date()).count()) / 365.0;
    }
    void log_df_aad(datetime::date, double, double*) const override {}
    void finalize_aad(double*) const override {}
};

double pv(const instruments::ir::swap& trade)
{
    using namespace instruments::pricer;
    const datetime::date            date(2027, 1, 4);
    const market::currency          eur("EUR");
    const market::discount_curve_id key{eur, "ESTR"};
    auto                            discount = std::make_shared<const flat_curve>(date);
    const auto&                     coupon   = trade.legs().at(1).coupon_;
    if (!coupon)
    {
        throw std::runtime_error("expected floating leg");
    }
    auto&              benchmark = coupon->rate_convention_.forecasting_id_.index();
    market_environment environment(date);
    environment.add_discount(key, discount);
    environment.add_index_curve(std::make_shared<const market::index_curve>(
        std::make_shared<const market::discount_implied_forecasting_curve>(
            std::make_shared<const market::index_conventions>(benchmark), discount)));
    request_set               requests(date);
    swap_pricer               pricer(trade);
    auto                      slots = pricer.accumulate({date, "A", {key}}, requests);
    market::precomputed_table cache;
    precompute(environment, requests, cache);
    return pricer.price(slots, cache, swap_output_enum::PV);
}

void compare(
    const instruments::ir::priceable_swap& actual, const instruments::ir::priceable_swap& expected)
{
    if (actual.swap_streams_.size() != 2)
    {
        throw std::runtime_error("expected two legs");
    }
    for (std::size_t leg = 0; leg < 2; ++leg)
    {
        auto& a = actual.swap_streams_.at(leg);
        auto& b = expected.swap_streams_.at(leg);
        if (a.payer_party_reference_ != b.payer_party_reference_ ||
            a.receiver_party_reference_ != b.receiver_party_reference_ ||
            a.currency_ != b.currency_ || a.payments_.size() != b.payments_.size())
        {
            throw std::runtime_error("leg mismatch");
        }
        for (std::size_t i = 0; i < a.payments_.size(); ++i)
        {
            if (a.payment_date(i) != b.payment_date(i) ||
                a.periods(i).size() != b.periods(i).size())
            {
                throw std::runtime_error("schedule mismatch");
            }
            for (std::size_t j = 0; j < a.periods(i).size(); ++j)
            {
                if (a.periods(i)[j].year_fraction_ != b.periods(i)[j].year_fraction_)
                {
                    throw std::runtime_error("accrual mismatch");
                }
                if (leg == 0)
                {
                    continue;
                }
                auto left  = a.resolved_schedule().coupon_rates(i, j).periods();
                auto right = b.resolved_schedule().coupon_rates(i, j).periods();
                if (left.size() != right.size() || left.empty())
                {
                    throw std::runtime_error("observation count mismatch");
                }
                for (std::size_t k = 0; k < left.size(); ++k)
                {
                    if (left[k].fixing_date_ != right[k].fixing_date_)
                    {
                        throw std::runtime_error("fixing mismatch");
                    }
                }
            }
        }
    }
}
}  // namespace
#endif

int main()
{
    try
    {
        std::ifstream        input("Examples/FiveYearOIS.trade");
        std::string          source(std::istreambuf_iterator<char>{input}, {});
        const xscript::terms parties{{"bank", "A"}, {"client", "B"}};
        auto                 code  = xscript::parse(source);
        auto                 terms = code.bind_swap(parties);
        if (terms.convention_ != "EUR-FIXED-1Y-ESTR-OIS" || terms.tenor_ != "5Y" ||
            terms.start_ != xscript::parse_date("2027-01-05") || terms.payer_ != "A" ||
            terms.counterparty_ != "B" || terms.legs_.size() != 2 ||
            terms.legs_[0].notional_ != 1e7 || terms.legs_[0].quote_ != 0.0215 ||
            terms.legs_[1].notional_ != 1e7 || terms.legs_[1].quote_ != 0 ||
            terms.legs_[0].currency_ != "EUR" || terms.legs_[1].currency_ != "EUR")
        {
            throw std::runtime_error("unexpected swap terms");
        }
#ifdef XSCRIPT_TEST_NATIVE_SWAP
        for (auto name : {"CHZU", "EUTA", "FRPA", "GBLO", "JPTO", "USGS", "USNY"})
        {
            datetime::calendar_registry::register_calendar(name,
                std::make_shared<const datetime::calendar_single>(
                    datetime::weekend_enum::SATURDAY_SUNDAY, std::vector<datetime::date>{}));
        }
        auto                        scripted = xscript::make_swap(code, parties);
        const instruments::ir::swap direct("EUR-FIXED-1Y-ESTR-OIS",
            datetime::date(2027, 1, 5),
            datetime::tenor("5Y"),
            {1e7, 1e7},
            {0.0215, 0.0},
            instruments::ir::pay_receive_enum::PAY,
            std::nullopt,
            "A",
            "B");
        compare(instruments::ir::resolve(scripted), instruments::ir::resolve(direct));
        double result = pv(scripted), reference = pv(direct);
        if (!std::isfinite(result) || !std::isfinite(reference) ||
            std::abs(result - reference) > 1e-8 || reference == 0)
        {
            throw std::runtime_error("PV mismatch");
        }
        std::cout << "Scripted and native PV agree: " << result << '\n';
        source.replace(source.find("EUR 100"), 3, "USD");
        try
        {
            (void)xscript::make_swap(xscript::parse(source), parties);
        }
        catch (const xscript::diagnostic& e)
        {
            if (std::string_view(e.what()).find("currency differs") != std::string_view::npos)
            {
                return 0;
            }
            throw;
        }
        throw std::runtime_error("currency mismatch accepted");
#else
        return 0;
#endif
    }
    catch (const std::exception& e)
    {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
