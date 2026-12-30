// SPDX-FileCopyrightText: Copyright (c) 2026 XSigma

#include "model.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <functional>
#include <iterator>
#include <tuple>
#include <utility>

namespace xscript
{
namespace
{
using namespace detail;
bool digit(char c)
{
    return c >= '0' && c <= '9';
}
bool letter(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}
class lexer
{
public:
    lexer(std::string_view source, std::string file) : source_(source), file_(std::move(file))
    {
        next();
    }
    std::string location() const
    {
        return file_ + ":" + std::to_string(line_) + ":" +
               std::to_string(start_ - line_start_ + 1) + ": ";
    }
    [[noreturn]] void fail(const std::string& reason) const
    {
        throw diagnostic(location() + reason);
    }
    std::string_view word() const { return source_.substr(start_, pos_ - start_); }
    std::size_t      offset() const { return start_; }
    // Position of the current token, and one past the previous one.
    std::pair<std::size_t, std::size_t> position() const
    {
        return {line_, start_ - line_start_ + 1};
    }
    std::pair<std::size_t, std::size_t> previous_end() const { return end_; }
    std::string                         slice(std::size_t start) const
    {
        auto view = source_.substr(start, start_ - start);
        return std::string(view.substr(0, view.find_last_not_of(" \t\r\n") + 1));
    }
    void next()
    {
        end_ = {line_, pos_ - line_start_ + 1};
        while (pos_ < source_.size())
        {
            if (peek() == '#')
            {
                while (pos_ < source_.size() && peek() != '\n')
                {
                    ++pos_;
                }
            }
            else if (peek() == '\n')
            {
                ++line_;
                line_start_ = ++pos_;
            }
            else if (peek() == ' ' || peek() == '\t' || peek() == '\r')
            {
                ++pos_;
            }
            else
            {
                break;
            }
        }
        start_ = pos_;
        if (pos_ == source_.size())
        {
            return;
        }
        char c = source_[pos_++];
        if (c == '"')
        {
            while (pos_ < source_.size() && peek() != '"' && peek() != '\n')
            {
                ++pos_;
            }
            if (peek() != '"')
            {
                fail("unterminated string");
            }
            ++pos_;
        }
        else if (letter(c))
        {
            while (letter(peek()) || digit(peek()))
            {
                ++pos_;
            }
        }
        else if (digit(c))
        {
            while (digit(peek()))
            {
                ++pos_;
            }
            if (pos_ - start_ == 4 && peek() == '-' && peek(3) == '-' && digit(peek(1)) &&
                digit(peek(2)) && digit(peek(4)) && digit(peek(5)))
            {
                pos_ += 6;
            }
            else if (peek() == '.')
            {
                ++pos_;
                if (!digit(peek()))
                {
                    fail("expected digits after decimal point");
                }
                while (digit(peek()))
                {
                    ++pos_;
                }
            }
        }
        else if ((c == '-' && peek() == '>') ||
                 (std::string_view("<>=!").find(c) != std::string_view::npos && peek() == '='))
        {
            ++pos_;
        }
    }

private:
    char peek(std::size_t n = 0) const
    {
        return pos_ + n < source_.size() ? source_[pos_ + n] : '\0';
    }
    std::string_view source_;
    std::string      file_;
    std::size_t      start_ = 0, pos_ = 0, line_ = 1, line_start_ = 0;

    std::pair<std::size_t, std::size_t> end_{1, 1};
};

struct binary_op
{
    std::string_view text_;
    op               code_;
    int              precedence_;
};
constexpr binary_op operators[] = {{"==", op::equal, 1},
    {"!=", op::not_equal, 1},
    {"<", op::less, 1},
    {"<=", op::less_equal, 1},
    {">", op::greater, 1},
    {">=", op::greater_equal, 1},
    {"+", op::add, 2},
    {"-", op::subtract, 2},
    {"*", op::multiply, 3},
    {"/", op::divide, 3}};

class parser
{
public:
    parser(std::string_view source, const std::string& file, const booking* bound)
        : bound_(bound), lex_(source, file)
    {
    }
    program run()
    {
        result_.nodes_.reserve(32);  // nodes are large to move
        expect("language");
        if (accept("2"))
        {
            result_.language_ = 2;
        }
        else
        {
            expect("1");
        }
        expect("trade");
        result_.name_ = identifier();
        expect("(");
        if (!accept(")"))
        {
            do
            {
                declare();
            } while (accept(","));
            expect(")");
        }
        check_references();
        expect("{");
        if (result_.language_ == 1 && accept("swap"))
        {
            result_.swap_ = swap_constructor();
        }
        else
        {
            declarations();
            if (result_.language_ == 1 || lex_.word() != "on")
            {
                bundle();
            }
            while (result_.language_ > 1 && accept("on"))
            {
                event_block();
            }
        }
        expect("}");
        if (!lex_.word().empty())
        {
            lex_.fail("unexpected text after trade");
        }
        run_events();
        return std::move(result_);
    }

private:
    bool accept(std::string_view text)
    {
        if (lex_.word() != text)
        {
            return false;
        }
        lex_.next();
        return true;
    }
    void expect(std::string_view text)
    {
        if (!accept(text))
        {
            lex_.fail(
                "expected '" + std::string(text) + "', got '" + std::string(lex_.word()) + "'");
        }
    }
    std::string identifier()
    {
        auto name = lex_.word();
        if (name.size() > 128)
        {
            lex_.fail("identifier too long");
        }
        if (name.empty() || !letter(name.front()))
        {
            lex_.fail("expected identifier");
        }
        lex_.next();
        return std::string(name);
    }
    // A position in the source, for the span of the next node.
    ir::source_span open() const
    {
        // The source size limit keeps every position within 32 bits.
        const auto line   = static_cast<std::uint32_t>(lex_.position().first);
        const auto column = static_cast<std::uint32_t>(lex_.position().second);
        return {line, column, line, column};
    }
    ir::source_span close(ir::source_span span) const
    {
        span.end_line_   = static_cast<std::uint32_t>(lex_.previous_end().first);
        span.end_column_ = static_cast<std::uint32_t>(lex_.previous_end().second);
        return span;
    }
    // A literal of the given shape, or a parameter of the given type.
    std::string reference(const std::string& expected)
    {
        if (lex_.word().empty())
        {
            lex_.fail("expected " + expected);
        }
        return identifier();
    }
    std::string tenor()
    {
        if (!lex_.word().empty() && digit(lex_.word().front()))
        {
            auto count = std::string(lex_.word());
            lex_.next();
            if (lex_.word() != "D" && lex_.word() != "W" && lex_.word() != "M" &&
                lex_.word() != "Y")
            {
                lex_.fail("expected D, W, M or Y");
            }
            if (count.front() == '0' || count.size() > 5 || !std::ranges::all_of(count, digit))
            {
                lex_.fail("expected positive tenor");
            }
            return count + identifier();
        }
        return reference("a tenor");
    }
    void declare()
    {
        auto span = open();
        auto name = new_name();
        expect(":");
        const std::pair<std::string_view, kind> names[] = {{"Party", kind::PARTY},
            {"Index", kind::INDEX},
            {"Number", kind::NUMBER},
            {"PositiveNumber", kind::POSITIVE_NUMBER},
            {"Rate", kind::NUMBER},
            {"Integer", kind::INTEGER},
            {"Boolean", kind::BOOLEAN},
            {"Date", kind::DATE},
            {"Tenor", kind::TENOR},
            {"Currency", kind::CURRENCY},
            {"Money", kind::MONEY},
            {"FxRate", kind::FX_VALUE},
            {"Equity", kind::EQUITY},
            {"FxPair", kind::FX_PAIR},
            {"RateIndex", kind::RATE_INDEX},
            {"CmsRate", kind::CMS_RATE},
            {"External", kind::EXTERNAL},
            {"Calendar", kind::CALENDAR},
            {"BusinessDayConvention", kind::BUSINESS_DAY_CONVENTION},
            {"DayCount", kind::DAY_COUNT}};
        const auto found = std::ranges::find(names, lex_.word(), [](auto& x) { return x.first; });
        // Version 1 knows the first four.
        if (found == std::end(names) || (result_.language_ == 1 && found - std::begin(names) >= 4))
        {
            lex_.fail("unknown parameter type");
        }
        lex_.next();
        parameter declared{found->second};
        auto      type = declared.type_;
        if (type == kind::MONEY || type == kind::EQUITY || type == kind::FX_VALUE ||
            type == kind::FX_PAIR || type == kind::RATE_INDEX || type == kind::CMS_RATE ||
            type == kind::EXTERNAL)
        {
            expect("<");
            if (type == kind::EXTERNAL)
            {
                declared.category_ = identifier();
            }
            else
            {
                declared.currency_ = reference("a currency");
            }
            if (type == kind::FX_VALUE || type == kind::FX_PAIR)
            {
                expect(",");
                declared.quote_ = reference("a currency");
            }
            if (type == kind::RATE_INDEX || type == kind::CMS_RATE)
            {
                expect(",");
                declared.tenor_ = tenor();
            }
            expect(">");
        }
        result_.parameters_.emplace(name, declared);
        typed value{value_type::number};
        if (type == kind::MONEY)
        {
            value = {value_type::money, {declared.currency_, {}}};
        }
        else if (type == kind::FX_VALUE)
        {
            value = {value_type::fx_rate, {declared.currency_, declared.quote_}};
        }
        else if (type == kind::BOOLEAN)
        {
            value = {value_type::boolean};
        }
        else if (type != kind::NUMBER && type != kind::POSITIVE_NUMBER && type != kind::INTEGER)
        {
            return;
        }
        expression input{op::input, value.type_, lex_.location(), value.unit_, name};
        input.span_ = close(span);
        names_.emplace(name, add(input));
    }
    bool declared_as(const std::string& name, kind type) const
    {
        auto found = result_.parameters_.find(name);
        return found != result_.parameters_.end() && found->second.type_ == type;
    }
    [[noreturn]] void fail_reference(
        const std::string& name, const std::string& text, const char* expected) const
    {
        std::string reason = name;
        reason.append(": '").append(text).append("' is not a ").append(expected);
        lex_.fail(reason.append(" parameter"));
    }
    void check_references()
    {
        for (const auto& [name, declared] : result_.parameters_)
        {
            for (const auto& unit : {declared.currency_, declared.quote_})
            {
                if (!unit.empty() && !is_currency(unit) && !declared_as(unit, kind::CURRENCY))
                {
                    fail_reference(name, unit, "currency or Currency");
                }
            }
            const auto& tenor = declared.tenor_;
            if (!tenor.empty() && !digit(tenor.front()) && !declared_as(tenor, kind::TENOR))
            {
                fail_reference(name, tenor, "tenor or Tenor");
            }
        }
    }
    std::string new_name()
    {
        static constexpr std::string_view reserved[] = {"if",
            "then",
            "end",
            "else",
            "pay",
            "let",
            "observe",
            "amount",
            "on",
            "true",
            "false",
            "empty",
            "swap",
            "trade",
            "language"};
        auto                              name       = lex_.word();
        if (is_currency(name) || std::ranges::find(reserved, name) != std::end(reserved))
        {
            lex_.fail("reserved name '" + std::string(name) + "'");
        }
        static constexpr std::string_view reserved_2[] = {"and",
            "or",
            "not",
            "min",
            "max",
            "abs",
            "clamp",
            "exp",
            "log",
            "sqrt",
            "pow",
            "convert",
            "inverse",
            "state",
            "schedule",
            "terminate",
            "alive",
            "event_date",
            "lag",
            "dates",
            "periodic",
            "business_days",
            "adjust",
            "year_fraction",
            "period_start",
            "exercise"};
        if (result_.language_ > 1 && std::ranges::find(reserved_2, name) != std::end(reserved_2))
        {
            lex_.fail("reserved name '" + std::string(name) + "'");
        }
        const auto key = std::string(name);
        if (names_.contains(key) || result_.parameters_.contains(key) ||
            state_names_.contains(key) || schedules_.contains(key))
        {
            lex_.fail("duplicate name '" + std::string(name) + "'");
        }
        return identifier();
    }
    std::string parameter_name(kind type)
    {
        if (!declared_as(std::string(lex_.word()), type))
        {
            lex_.fail(
                type == kind::INDEX ? "expected Index parameter" : "expected Party parameter");
        }
        return identifier();
    }
    // A date and, while it is unknown, a non-empty reference for bind.
    std::pair<day, std::string> date_value()
    {
        if (result_.language_ == 1)
        {
            return {date(), {}};
        }
        const auto word = std::string(lex_.word());
        if (word == "event_date")
        {
            if (!in_event_)
            {
                lex_.fail("event_date is only known inside an event block");
            }
            lex_.next();
            return event_date_ ? std::pair{*event_date_, std::string{}}
                               : std::pair{day::min(), std::string("?")};
        }
        if (accept("lag"))
        {
            return lagged();
        }
        if (accept("adjust"))
        {
            return adjusted();
        }
        if (word == "period_start")
        {
            if (!in_event_)
            {
                lex_.fail("period_start is only known inside an event block");
            }
            if (event_date_ && !period_start_)
            {
                lex_.fail("this event has no previous date");
            }
            lex_.next();
            return period_start_ ? std::pair{*period_start_, std::string{}}
                                 : std::pair{day::min(), std::string("?")};
        }
        if (declared_as(word, kind::DATE))
        {
            lex_.next();
            return bound_ != nullptr
                       ? std::pair{parse_date(bound_->inputs_.at(word)), std::string{}}
                       : std::pair{day::min(), word};
        }
        return {date(), {}};
    }
    bool starts_date() const
    {
        const auto word = lex_.word();
        return word == "event_date" || word == "lag" || word == "adjust" ||
               word == "period_start" ||
               (word.size() == 10 && word[4] == '-' && digit(word.front())) ||
               declared_as(std::string(word), kind::DATE);
    }
    std::pair<day, std::string> lagged()
    {
        // Only bind, with calendars, can resolve this.
        result_.dynamic_ = true;
        expect("(");
        auto [from, ref] = date_value();
        expect(",");
        const double count = literal();
        if (count != static_cast<double>(static_cast<int>(count)) || std::abs(count) > 1000)
        {
            lex_.fail("a lag is a whole number of business days, at most 1000");
        }
        expect(",");
        const auto calendar = calendar_name();
        expect(")");
        if (bound_ == nullptr || !ref.empty())
        {
            return {day::min(), "?"};
        }
        return {ask([&] { return calendars().shift(calendar, from, static_cast<int>(count)); }), {}};
    }
    std::pair<day, std::string> adjusted()
    {
        result_.dynamic_ = true;
        expect("(");
        auto [from, ref] = date_value();
        expect(",");
        const auto rule = name_string(kind::BUSINESS_DAY_CONVENTION, "a business day convention");
        expect(")");
        if (bound_ == nullptr || !ref.empty())
        {
            return {day::min(), "?"};
        }
        return {ask([&] { return calendars().adjust(rule, from); }), {}};
    }
    // year_fraction(start, end, day_count): settled by bind, as a constant.
    node_id year_fraction(const std::string& location, ir::source_span span)
    {
        result_.dynamic_ = true;
        expect("(");
        const auto [start, start_ref] = date_value();
        expect(",");
        const auto [end, end_ref] = date_value();
        expect(",");
        const auto day_count = name_string(kind::DAY_COUNT, "a day count");
        expect(")");
        double value = 0;
        if (bound_ != nullptr && start_ref.empty() && end_ref.empty())
        {
            value = ask([&] { return calendars().year_fraction(day_count, start, end); });
            if (!std::isfinite(value))
            {
                lex_.fail("year fraction is not finite");
            }
        }
        return constant(value_type::number, location, {}, value, span);
    }
    bool quoted() const { return lex_.word().starts_with('"'); }
    // A quoted string, or a parameter of the given type that supplies one.
    std::string name_string(kind type, const char* expected)
    {
        if (quoted())
        {
            auto text = std::string(lex_.word().substr(1, lex_.word().size() - 2));
            lex_.next();
            return text;
        }
        const auto name = std::string(lex_.word());
        if (!declared_as(name, type))
        {
            lex_.fail(std::string("expected ") + expected + " string or parameter");
        }
        lex_.next();
        return bound_ != nullptr ? bound_->inputs_.at(name) : name;
    }
    // A quoted string, a parameter, or a bare calendar name.
    std::string calendar_name()
    {
        if (quoted())
        {
            return name_string(kind::CALENDAR, "a calendar");
        }
        auto name = reference("a calendar");
        if ((declared_as(name, kind::CALENDAR) ||
                declared_as(name, kind::BUSINESS_DAY_CONVENTION)) &&
            bound_ != nullptr)
        {
            return bound_->inputs_.at(name);
        }
        return name;
    }
    // Reports what the reference data refuses at the script position.
    template <class Question> auto ask(Question question) const -> decltype(question())
    {
        try
        {
            return question();
        }
        catch (const diagnostic& e)
        {
            lex_.fail(e.what());
        }
    }
    const reference_data& calendars() const
    {
        if (bound_->calendars_ == nullptr)
        {
            lex_.fail("this contract needs reference data: pass calendars to bind");
        }
        return *bound_->calendars_;
    }
    day date()
    {
        try
        {
            auto d = parse_date(lex_.word());
            lex_.next();
            return d;
        }
        catch (const diagnostic& e)
        {
            lex_.fail(e.what());
        }
    }
    double literal()
    {
        bool negative = accept("-");
        if (lex_.word().empty() || !digit(lex_.word().front()))
        {
            lex_.fail("expected numeric literal");
        }
        auto   text = lex_.word();
        double result;
        try
        {
            result = parse_number(text);
        }
        catch (const diagnostic& e)
        {
            lex_.fail(e.what());
        }
        lex_.next();
        return negative ? -result : result;
    }
    swap_terms swap_constructor()
    {
        swap_terms swap;
        expect("(");
        if (!quoted())
        {
            lex_.fail("expected a quoted swap convention");
        }
        swap.convention_ = std::string(lex_.word().substr(1, lex_.word().size() - 2));
        if (swap.convention_.empty() ||
            swap.convention_.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_") !=
                std::string::npos)
        {
            lex_.fail("invalid swap convention");
        }
        lex_.next();
        auto field = [&](std::string_view name)
        {
            expect(",");
            expect(name);
            expect("=");
        };
        field("start");
        swap.start_ = date();
        field("end");
        auto count = lex_.word();
        if (count.empty() || count.front() == '0' || count.size() > 5 ||
            !std::ranges::all_of(count, digit))
        {
            lex_.fail("expected positive tenor");
        }
        lex_.next();
        if (lex_.word() != "M" && lex_.word() != "Y")
        {
            lex_.fail("expected M or Y");
        }
        swap.tenor_ = std::string(count) + identifier();
        field("notional");
        expect("[");
        do
        {
            if (!is_currency(lex_.word()))
            {
                lex_.fail("expected currency");
            }
            auto   unit   = identifier();
            double amount = literal();
            if (amount <= 0)
            {
                lex_.fail("expected positive notional");
            }
            swap.legs_.push_back({unit, amount, 0});
        } while (accept(","));
        expect("]");
        field("fixed_rate_or_spread");
        expect("[");
        for (std::size_t i = 0; i < swap.legs_.size(); ++i)
        {
            if (i != 0)
            {
                expect(",");
            }
            swap.legs_[i].quote_ = literal();
        }
        expect("]");
        field("pay_first_leg");
        swap.payer_ = parameter_name(kind::PARTY);
        field("counterparty");
        swap.counterparty_ = parameter_name(kind::PARTY);
        expect(")");
        if (result_.parameters_.size() != 2 || swap.payer_ == swap.counterparty_)
        {
            lex_.fail("swap requires two distinct Party parameters");
        }
        return swap;
    }
    node_id add(expression node)
    {
        if (node.depth_ > 128 || result_.nodes_.size() >= 200000)
        {
            lex_.fail("expression limit exceeded");
        }
        result_.nodes_.push_back(std::move(node));
        return result_.nodes_.size() - 1;
    }
    node_id apply(op             operation,
        std::string_view         text,
        std::span<const node_id> args,
        const std::string&       location,
        ir::source_span          span)
    {
        typed      types[3];  // no operator takes more
        expression node{operation, value_type::number, location};
        for (auto id : args)
        {
            const auto& arg           = result_.nodes_[id];
            types[node.arity_]        = {arg.type_, arg.unit_};
            node.available_           = std::max(node.available_, arg.available_);
            node.depth_               = std::max(node.depth_, 1 + arg.depth_);
            node.args_[node.arity_++] = id;
        }
        auto result = result_type(operation, std::span(types, args.size()));
        if (!result)
        {
            throw diagnostic(
                location + "incompatible types or currencies for '" + std::string(text) + "'");
        }
        node.type_ = result->type_;
        node.unit_ = std::move(result->unit_);
        node.span_ = close(span);
        return add(std::move(node));
    }
    node_id constant(value_type type,
        const std::string&      location,
        ir::unit                unit,
        double                  value,
        ir::source_span         span)
    {
        expression node{op::constant, type, location, std::move(unit), {}, value};
        node.span_ = close(span);
        return add(std::move(node));
    }
    node_id function(
        const std::string& name, const std::string& location, ir::source_span span, unsigned depth)
    {
        static constexpr std::pair<std::string_view, op> functions[] = {{"min", op::minimum},
            {"max", op::maximum},
            {"abs", op::absolute},
            {"clamp", op::clamp},
            {"exp", op::exponential},
            {"log", op::logarithm},
            {"sqrt", op::square_root},
            {"pow", op::power},
            {"convert", op::convert},
            {"inverse", op::inverse}};
        const auto                                       code =
            std::ranges::find(functions, name, [](auto& x) { return x.first; })->second;
        expect("(");
        std::vector<node_id> args;
        do
        {
            args.push_back(value_expression(depth + 1));
        } while (accept(","));
        expect(")");
        const bool variadic = code == op::minimum || code == op::maximum;
        if (variadic ? args.size() < 2 : args.size() != arity(code))
        {
            throw diagnostic(location + "wrong number of arguments for '" + name + "'");
        }
        if (!variadic)
        {
            return apply(code, name, args, location, span);
        }
        auto result = args.front();
        for (std::size_t i = 1; i < args.size(); ++i)
        {
            result = apply(code, name, std::array{result, args[i]}, location, span);
        }
        return result;
    }
    bool is_function(std::string_view word) const
    {
        static constexpr std::string_view functions[] = {
            "min", "max", "abs", "clamp", "exp", "log", "sqrt", "pow", "convert", "inverse"};
        return result_.language_ > 1 && std::ranges::find(functions, word) != std::end(functions);
    }
    // A right of a party to act on the event date. The choice is an observation:
    // history records it, and a pricing method supplies it for future dates.
    node_id decision(const std::string& location, ir::source_span span)
    {
        if (!in_event_)
        {
            lex_.fail("exercise needs an event");
        }
        lex_.next();
        expect("(");
        const auto party = parameter_name(kind::PARTY);
        expect(")");
        expression node{op::observe, value_type::boolean, location, {}, party};
        node.fixing_    = event_date_.value_or(day::min());
        node.available_ = node.fixing_;
        node.span_      = close(span);
        return add(std::move(node));
    }
    node_id observe(const std::string& location, ir::source_span span)
    {
        expect("(");
        auto  name  = std::string(lex_.word());
        auto  found = result_.parameters_.find(name);
        typed value{value_type::number};
        if (result_.language_ == 1)
        {
            name = parameter_name(kind::INDEX);
        }
        else
        {
            if (found == result_.parameters_.end() ||
                (found->second.type_ != kind::INDEX && found->second.type_ < kind::EQUITY))
            {
                lex_.fail("expected an observable parameter");
            }
            lex_.next();
            if (found->second.type_ == kind::EQUITY)
            {
                value = {value_type::money, {found->second.currency_, {}}};
            }
            else if (found->second.type_ == kind::FX_PAIR)
            {
                value = {value_type::fx_rate, {found->second.currency_, found->second.quote_}};
            }
        }
        std::pair<day, std::string> fixed{day::min(), "?"};
        if (in_event_ && lex_.word() == ")")
        {
            // Inside an event the fixing date defaults to the event date.
            if (event_date_)
            {
                fixed = {*event_date_, {}};
            }
        }
        else
        {
            expect(",");
            fixed = date_value();
        }
        auto [fixing, fixing_ref]       = fixed;
        auto [available, available_ref] = std::pair{fixing, fixing_ref};
        if (accept(","))
        {
            std::tie(available, available_ref) = date_value();
        }
        // With a Date parameter the order is only known after binding.
        if (fixing_ref.empty() && available_ref.empty() && available < fixing)
        {
            throw diagnostic(location + "publication precedes fixing");
        }
        expect(")");
        expression node{op::observe, value.type_, location, value.unit_, name};
        node.fixing_    = fixing;
        node.available_ = available;
        node.span_      = close(span);
        auto id         = add(std::move(node));
        if (!fixing_ref.empty() || !available_ref.empty())
        {
            result_.date_refs_.push_back({id, fixing_ref, available_ref});
        }
        return id;
    }
    // Dates are booking data, so a comparison is settled by bind.
    node_id date_comparison(const std::string& location, ir::source_span span)
    {
        const auto [lhs, lhs_ref] = date_value();
        const auto it             = std::ranges::find(operators, lex_.word(), &binary_op::text_);
        if (it == std::end(operators) || it->precedence_ != 1)
        {
            lex_.fail("a date can only be compared with another date");
        }
        lex_.next();
        const auto [rhs, rhs_ref] = date_value();
        bool result               = false;
        switch (it->code_)
        {
        case op::equal:
            result = lhs == rhs;
            break;
        case op::not_equal:
            result = lhs != rhs;
            break;
        case op::less:
            result = lhs < rhs;
            break;
        case op::less_equal:
            result = lhs <= rhs;
            break;
        case op::greater:
            result = lhs > rhs;
            break;
        default:
            result = lhs >= rhs;
            break;
        }
        return constant(value_type::boolean, location, {}, result ? 1 : 0, span);
    }
    node_id value_expression(unsigned depth)
    {
        if (depth > 128)
        {
            lex_.fail("expression nesting limit exceeded");
        }
        auto loc  = lex_.location();
        auto span = open();
        if (!accept("if"))
        {
            return disjunction(depth);
        }
        const auto test = value_expression(depth + 1);
        expect("then");
        const auto chosen = value_expression(depth + 1);
        expect("else");
        const auto other = value_expression(depth + 1);
        return apply(op::select, "if", std::array{test, chosen, other}, loc, span);
    }
    node_id primary(unsigned depth)
    {
        auto loc  = lex_.location();
        auto span = open();
        if (accept("("))
        {
            auto id = result_.language_ > 1 ? value_expression(depth + 1) : expr(1, depth + 1);
            expect(")");
            return id;
        }
        if (accept("-"))
        {
            auto minus = constant(value_type::number, loc, {}, -1, span);
            auto value = expr(4, depth + 1);
            return apply(op::multiply, "*", std::array{minus, value}, loc, span);
        }
        if (lex_.word() == "exercise")
        {
            return decision(lex_.location(), open());
        }
        if (accept("observe"))
        {
            return observe(loc, span);
        }
        if (accept("true"))
        {
            return constant(value_type::boolean, loc, {}, 1, span);
        }
        if (accept("false"))
        {
            return constant(value_type::boolean, loc, {}, 0, span);
        }
        if (result_.language_ > 1 && accept("year_fraction"))
        {
            return year_fraction(loc, span);
        }
        if (result_.language_ > 1 && starts_date())
        {
            return date_comparison(loc, span);
        }
        if (auto it = state_names_.find(std::string(lex_.word())); it != state_names_.end())
        {
            if (!in_event_)
            {
                lex_.fail("state is only readable inside an event block");
            }
            lex_.next();
            return current_[it->second];
        }
        if (is_function(lex_.word()))
        {
            return function(identifier(), loc, span, depth);
        }
        std::string unit;
        if (is_currency(lex_.word()) ||
            (result_.language_ > 1 && declared_as(std::string(lex_.word()), kind::CURRENCY)))
        {
            unit = identifier();
        }
        if (!unit.empty() || (!lex_.word().empty() && digit(lex_.word().front())))
        {
            double value;
            try
            {
                value = parse_number(lex_.word());
            }
            catch (const diagnostic& e)
            {
                lex_.fail(e.what());
            }
            lex_.next();
            return constant(unit.empty() ? value_type::number : value_type::money,
                loc,
                {unit, {}},
                value,
                span);
        }
        auto it = names_.find(std::string(lex_.word()));
        if (it == names_.end())
        {
            lex_.fail("unknown expression '" + std::string(lex_.word()) + "'");
        }
        lex_.next();
        return it->second;
    }
    node_id expr(int minimum = 1, unsigned depth = 0)
    {
        if (depth > 128)
        {
            lex_.fail("expression nesting limit exceeded");
        }
        auto span = open();
        auto lhs  = primary(depth);
        while (true)
        {
            auto it = std::ranges::find(operators, lex_.word(), &binary_op::text_);
            if (it == std::end(operators) || it->precedence_ < minimum)
            {
                return lhs;
            }
            auto loc = lex_.location();
            lex_.next();
            auto rhs = expr(it->precedence_ + 1, depth + 1);
            lhs      = apply(it->code_, it->text_, std::array{lhs, rhs}, loc, span);
        }
    }
    // Version 2 Boolean operators bind more loosely than comparisons.
    node_id negation(unsigned depth)
    {
        if (depth > 128)
        {
            lex_.fail("expression nesting limit exceeded");
        }
        auto loc  = lex_.location();
        auto span = open();
        if (accept("not"))
        {
            auto value = negation(depth + 1);
            return apply(op::logical_not, "not", std::array{value}, loc, span);
        }
        return expr(1, depth);
    }
    node_id conjunction(unsigned depth)
    {
        auto span = open();
        auto lhs  = negation(depth);
        while (lex_.word() == "and")
        {
            auto loc = lex_.location();
            lex_.next();
            auto rhs = negation(depth + 1);
            lhs      = apply(op::logical_and, "and", std::array{lhs, rhs}, loc, span);
        }
        return lhs;
    }
    node_id disjunction(unsigned depth)
    {
        auto span = open();
        auto lhs  = conjunction(depth);
        while (lex_.word() == "or")
        {
            auto loc = lex_.location();
            lex_.next();
            auto rhs = conjunction(depth + 1);
            lhs      = apply(op::logical_or, "or", std::array{lhs, rhs}, loc, span);
        }
        return lhs;
    }
    node_id top() { return result_.language_ > 1 ? value_expression(0) : expr(); }
    void    pay(std::uint32_t instruction)
    {
        auto payer = parameter_name(kind::PARTY);
        expect("->");
        auto receiver = parameter_name(kind::PARTY);
        expect("on");
        // bind repeats the date check for version 2, and reports it here.
        const auto location   = result_.language_ > 1 ? lex_.location() : std::string{};
        auto [when, date_ref] = date_value();
        expect("amount");
        auto        amount = top();
        const auto& node   = result_.nodes_[amount];
        if (node.type_ != value_type::money)
        {
            throw diagnostic(node.location_ + "payment amount must be money");
        }
        std::vector<guard> guards;
        if (in_event_)
        {
            const auto alive = current_[0];
            if (!always(alive_before_))
            {
                guards.push_back({alive_before_, true, "not terminated"});
            }
            if (alive != alive_before_)
            {
                guards.push_back({alive, true, "not terminated"});
            }
            if (event_date_ && date_ref.empty() && when < *event_date_)
            {
                throw diagnostic(location + "payment precedes its event");
            }
        }
        guards.insert(guards.end(), path_.begin(), path_.end());
        day available = node.available_;
        for (const auto& guard : guards)
        {
            available = std::max(available, result_.nodes_[guard.test_].available_);
        }
        // With a Date parameter, bind repeats this check.
        if (date_ref.empty() && available > when)
        {
            throw diagnostic(node.location_ + "payment on " + iso_date(when) +
                             " depends on information available " + iso_date(available));
        }
        // A guard may be shared by many payments. Bound the total expanded path size.
        for (const auto& guard : guards)
        {
            path_bytes_ += guard.text_.size() + sizeof(guard);
            if (path_bytes_ > std::size_t{8} * 1024 * 1024)
            {
                lex_.fail("expanded condition limit exceeded");
            }
        }
        if (instruction > 99999 || result_.payments_.size() >= 100000)
        {
            lex_.fail("payment limit exceeded");
        }
        // Scheduled payments are numbered by clause and occurrence.
        const std::size_t id =
            in_event_ ? std::size_t{instruction} * 100000 + occurrence_ : instruction;
        payment p{id, when, payer, receiver, node.unit_.currency_};
        result_.payments_.push_back({std::move(p),
            amount,
            std::move(guards),
            date_ref,
            location,
            instruction,
            in_event_ ? occurrence_ : 0});
    }
    void conditional()
    {
        auto outer = path_.size();
        do
        {
            if (path_.size() >= 64)
            {
                lex_.fail("conditional nesting limit exceeded");
            }
            auto start = lex_.offset();
            auto test  = top();
            if (result_.nodes_[test].type_ != value_type::boolean)
            {
                lex_.fail("if requires a boolean condition");
            }
            path_.push_back({test, true, lex_.slice(start)});
            expect("then");
            bundle();
            if (!accept("else"))
            {
                break;
            }
            path_.back().expected_ = false;
            if (!accept("if"))
            {
                bundle();
                break;
            }
        } while (true);
        expect("end");
        path_.resize(outer);
    }
    void bundle()
    {
        if (accept("empty"))
        {
            return;
        }
        bool any = false;
        while (true)
        {
            if (accept("if"))
            {
                conditional();
            }
            else if (accept("pay"))
            {
                pay(++instructions_);
            }
            else
            {
                break;
            }
            any = true;
        }
        if (!any)
        {
            lex_.fail("expected pay, if or empty");
        }
    }
    // Version 2: state, schedules and events.
    struct schedule
    {
        std::vector<day>   dates_;    // empty until bind
        std::optional<day> opening_;  // start of the first periodic period
    };
    struct block
    {
        std::string        label_;
        std::vector<day>   dates_;  // empty until bind
        std::optional<day> opening_;
        lexer              start_;
    };
    void declarations()
    {
        while (true)
        {
            if (accept("let"))
            {
                auto name = new_name();
                expect("=");
                names_.emplace(name, top());
            }
            else if (result_.language_ > 1 && accept("state"))
            {
                state_declaration();
            }
            else if (result_.language_ > 1 && accept("schedule"))
            {
                schedule_declaration();
            }
            else
            {
                return;
            }
        }
    }
    bool always(node_id id) const
    {
        while (result_.nodes_[id].op_ == op::state)
        {
            id = result_.nodes_[id].args_[0];
        }
        return result_.nodes_[id].op_ == op::constant && result_.nodes_[id].value_ == 1;
    }
    // Marks the value a state variable holds at an event boundary.
    node_id marker(node_id value, std::size_t index)
    {
        const auto id = apply(
            op::state, "state", std::array{value}, lex_.location(), result_.nodes_[value].span_);
        result_.nodes_[id].name_  = result_.states_[index].name_;
        result_.nodes_[id].value_ = static_cast<double>(index);
        result_.nodes_[id].depth_ = 1;
        return id;
    }
    void ensure_alive()
    {
        if (result_.states_.empty())
        {
            result_.dynamic_ = true;
            result_.states_.push_back({"alive", value_type::boolean, {}});
            current_.push_back(
                marker(constant(value_type::boolean, lex_.location(), {}, 1, open()), 0));
        }
    }
    void state_declaration()
    {
        ensure_alive();
        auto name = new_name();
        expect(":");
        state_variable declared{name, value_type::number, {}};
        if (accept("Boolean"))
        {
            declared.type_ = value_type::boolean;
        }
        else if (accept("Money"))
        {
            expect("<");
            declared.type_           = value_type::money;
            declared.unit_.currency_ = reference("a currency");
            if (!is_currency(declared.unit_.currency_) &&
                !declared_as(declared.unit_.currency_, kind::CURRENCY))
            {
                lex_.fail("expected a currency");
            }
            expect(">");
        }
        else if (!accept("Number") && !accept("Integer"))
        {
            lex_.fail("a state is Number, Integer, Boolean or Money<ccy>");
        }
        expect("=");
        const auto initial = top();
        check_state(declared, initial);
        if (result_.states_.size() >= 64)
        {
            lex_.fail("state variable limit exceeded");
        }
        const auto index = result_.states_.size();
        result_.states_.push_back(std::move(declared));
        state_names_.emplace(name, index);
        current_.push_back(marker(initial, index));
    }
    void check_state(const state_variable& variable, node_id value) const
    {
        const auto& node = result_.nodes_[value];
        if (node.type_ != variable.type_ || node.unit_ != variable.unit_)
        {
            lex_.fail("value does not have the type of state '" + variable.name_ + "'");
        }
    }
    void schedule_declaration()
    {
        result_.dynamic_ = true;
        auto name        = new_name();
        expect("=");
        std::vector<day>   dates;
        std::optional<day> opening;
        if (accept("dates"))
        {
            expect("(");
            do
            {
                auto [date, ref] = date_value();
                if (ref.empty())
                {
                    if (!dates.empty() && date <= dates.back())
                    {
                        lex_.fail("schedule dates must be increasing");
                    }
                    dates.push_back(date);
                }
            } while (accept(","));
            expect(")");
        }
        else
        {
            const bool periodic = accept("periodic");
            if (!periodic)
            {
                expect("business_days");
            }
            expect("(");
            const auto [start, start_ref] = date_value();
            expect(",");
            const auto [end, end_ref] = date_value();
            expect(",");
            std::string period;
            if (periodic)
            {
                period = tenor();
                if (bound_ != nullptr && declared_as(period, kind::TENOR))
                {
                    period = bound_->inputs_.at(period);
                }
                expect(",");
            }
            const auto calendar = calendar_name();
            expect(")");
            if (bound_ != nullptr)
            {
                // A century of daily dates is the most any schedule needs.
                if (end < start || end - start > std::chrono::days(36600))
                {
                    lex_.fail("a schedule runs forward for at most 100 years");
                }
                dates = ask(
                    [&]
                    {
                        return periodic ? calendars().periodic(calendar, start, end, period)
                                        : calendars().business_days(calendar, start, end);
                    });
                if (periodic)
                {
                    // Under a convention the first period opens on an adjusted date too.
                    opening = calendar.find(',') == std::string::npos
                                  ? start
                                  : ask([&] { return calendars().adjust(calendar, start); });
                }
                if (std::ranges::adjacent_find(dates, std::greater_equal{}) != dates.end())
                {
                    lex_.fail("reference data returned dates out of order");
                }
            }
        }
        if (bound_ != nullptr && (dates.empty() || dates.size() > 10000))
        {
            lex_.fail("a schedule needs between 1 and 10000 dates");
        }
        schedules_.emplace(name, schedule{std::move(dates), opening});
    }
    // Record the block and skip it. It is parsed once per date, in date order.
    void event_block()
    {
        ensure_alive();
        std::string      label(lex_.word());
        std::vector<day>   dates;
        std::optional<day> opening;
        if (auto found = schedules_.find(label); found != schedules_.end())
        {
            dates   = found->second.dates_;
            opening = found->second.opening_;
            lex_.next();
        }
        else
        {
            auto [date, ref] = date_value();
            if (ref.empty())
            {
                dates.push_back(date);
            }
        }
        expect("{");
        blocks_.push_back({std::move(label), std::move(dates), opening, lex_});
        while (lex_.word() != "}")
        {
            if (lex_.word().empty() || lex_.word() == "{")
            {
                lex_.fail("expected '}'");
            }
            if (lex_.word() == "pay")
            {
                clauses_.emplace(lex_.offset(), ++instructions_);
            }
            lex_.next();
        }
        lex_.next();
    }
    void run_events()
    {
        struct item
        {
            day           date_;
            std::size_t   block_;
            std::uint32_t occurrence_;
        };
        std::vector<item> agenda;
        for (std::size_t i = 0; i < blocks_.size(); ++i)
        {
            const auto& dates = blocks_[i].dates_;
            // parse() checks each block once, without a date.
            const auto count = bound_ != nullptr ? dates.size() : 1;
            for (std::size_t n = 0; n < count; ++n)
            {
                agenda.push_back({bound_ != nullptr ? dates[n] : day::min(),
                    i,
                    static_cast<std::uint32_t>(n + 1)});
                if (agenda.size() > 10000)
                {
                    lex_.fail("event limit exceeded");
                }
            }
        }
        // Same date: the order in which the blocks are declared.
        std::ranges::stable_sort(agenda, {}, &item::date_);
        for (const auto& next : agenda)
        {
            run_event(blocks_[next.block_], next.date_, next.occurrence_);
        }
    }
    void run_event(const block& source, day date, std::uint32_t occurrence)
    {
        lex_          = source.start_;
        period_start_ = bound_ != nullptr && occurrence > 1
                            ? std::optional{source.dates_[occurrence - 2]}
                            : source.opening_;
        in_event_         = true;
        event_date_       = bound_ != nullptr ? std::optional{date} : std::nullopt;
        occurrence_       = occurrence;
        const auto before = current_;
        alive_before_     = before[0];
        const auto paid   = result_.payments_.size();
        const auto outer  = names_;
        statements();
        if (lex_.word() != "}")
        {
            lex_.fail("unexpected '" + std::string(lex_.word()) + "'");
        }
        names_ = outer;
        for (std::size_t i = 0; i < current_.size(); ++i)
        {
            if (current_[i] == before[i])
            {
                continue;
            }
            // After termination nothing in this event is evaluated.
            if (!always(before[0]))
            {
                const auto loc  = lex_.location();
                const auto span = result_.nodes_[current_[i]].span_;
                current_[i] =
                    i == 0
                        ? apply(
                              op::logical_and, "and", std::array{before[0], current_[0]}, loc, span)
                        : apply(op::select,
                              "if",
                              std::array{before[0], current_[i], before[i]},
                              loc,
                              span);
            }
        }
        // Mark only after all guards on `before` have been built.
        for (std::size_t i = 0; i < current_.size(); ++i)
        {
            if (current_[i] != before[i])
            {
                current_[i] = marker(current_[i], i);
            }
        }
        event record{date, occurrence, source.label_, before, current_, {}};
        for (auto i = paid; i < result_.payments_.size(); ++i)
        {
            record.payments_.push_back(result_.payments_[i].payment_.id_);
        }
        result_.events_.push_back(std::move(record));
        in_event_ = false;
    }
    bool block_ends() const
    {
        const auto word = lex_.word();
        return word == "}" || word == "end" || word == "else" || word.empty();
    }
    void statements()
    {
        while (!block_ends())
        {
            const auto at = lex_.offset();
            if (accept("empty"))
            {
                continue;
            }
            if (accept("let"))
            {
                auto name = new_name();
                expect("=");
                names_.emplace(name, top());
            }
            else if (accept("if"))
            {
                branch(0);
            }
            else if (accept("pay"))
            {
                pay(clauses_.at(at));
            }
            else if (accept("terminate"))
            {
                current_[0] = constant(value_type::boolean, lex_.location(), {}, 0, open());
                if (!block_ends())
                {
                    lex_.fail("terminate must be the last statement of its block");
                }
            }
            else if (auto found = state_names_.find(std::string(lex_.word()));
                found != state_names_.end())
            {
                assign(found->second);
            }
            else
            {
                lex_.fail("expected a statement, got '" + std::string(lex_.word()) + "'");
            }
        }
    }
    // Decisions use only what is published by the event date.
    void check_timing(node_id value) const
    {
        const auto available = result_.nodes_[value].available_;
        if (event_date_ && available > *event_date_)
        {
            lex_.fail("event on " + iso_date(*event_date_) + " depends on information available " +
                      iso_date(available));
        }
    }
    void assign(std::size_t index)
    {
        lex_.next();
        expect("=");
        auto value = top();
        check_state(result_.states_[index], value);
        check_timing(value);
        // A conditional termination earlier in this event stops later updates.
        if (current_[0] != alive_before_)
        {
            const auto span = result_.nodes_[value].span_;
            value           = apply(op::select,
                "if",
                std::array{current_[0], value, current_[index]},
                lex_.location(),
                span);
        }
        current_[index] = value;
    }
    void branch(unsigned depth)
    {
        if (depth >= 64 || path_.size() >= 64)
        {
            lex_.fail("conditional nesting limit exceeded");
        }
        const auto loc   = lex_.location();
        const auto span  = open();
        const auto start = lex_.offset();
        const auto test  = top();
        if (result_.nodes_[test].type_ != value_type::boolean)
        {
            lex_.fail("if requires a boolean condition");
        }
        check_timing(test);
        path_.push_back({test, true, lex_.slice(start)});
        expect("then");
        const auto before = current_;
        const auto outer  = names_;
        statements();
        const auto chosen      = std::exchange(current_, before);
        names_                 = outer;
        path_.back().expected_ = false;
        if (!accept("else"))
        {
            expect("end");
        }
        else if (accept("if"))
        {
            branch(depth + 1);  // consumes the shared `end`
        }
        else
        {
            statements();
            expect("end");
        }
        names_ = outer;
        path_.pop_back();
        // A test settled by booking data keeps the other branch out of the state.
        const bool settled = result_.nodes_[test].op_ == op::constant;
        if (settled && result_.nodes_[test].value_ != 0)
        {
            current_ = chosen;
        }
        for (std::size_t i = 0; !settled && i < current_.size(); ++i)
        {
            if (chosen[i] != current_[i])
            {
                current_[i] =
                    apply(op::select, "if", std::array{test, chosen[i], current_[i]}, loc, span);
            }
        }
    }

    const booking*                          bound_;
    std::map<std::string, std::size_t>      state_names_;
    std::map<std::string, schedule>         schedules_;
    std::vector<block>                      blocks_;
    std::map<std::size_t, std::uint32_t>    clauses_;  // pay offset to number
    std::vector<node_id>                    current_;  // state values
    std::optional<day>                      event_date_;
    std::optional<day>                      period_start_;
    bool                                    in_event_     = false;
    node_id                                 alive_before_ = 0;
    std::uint32_t                           occurrence_   = 0;
    std::uint32_t                           instructions_ = 0;
    std::size_t                             path_bytes_   = 0;
    lexer                                   lex_;
    program                                 result_;
    std::map<std::string, node_id>          names_;
    std::vector<guard>                      path_;
};
}  // namespace

namespace detail
{
program parse_program(std::string_view source, const std::string& file, const booking* bound)
{
    return parser(source, file, bound).run();
}
}  // namespace detail

script::script(std::shared_ptr<const detail::program> code) : code_(std::move(code)) {}
std::string_view script::name() const
{
    return code_->name_;
}
script parse(std::string_view source, std::string file)
{
    if (source.size() > std::size_t{1024} * 1024)
    {
        throw diagnostic(file + ": source exceeds 1 MiB");
    }
    auto code = std::make_shared<detail::program>(detail::parse_program(source, file, nullptr));
    if (code->dynamic_)
    {
        code->source_ = source;
        code->file_   = std::move(file);
    }
    return script(std::move(code));
}
}  // namespace xscript
