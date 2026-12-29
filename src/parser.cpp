// SPDX-FileCopyrightText: Copyright (c) 2026 XSigma

#include "model.h"

#include <algorithm>
#include <array>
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
        if (letter(c))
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
    parser(std::string_view source, std::string file) : lex_(source, std::move(file)) {}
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
            while (accept("let"))
            {
                auto name = new_name();
                expect("=");
                names_.emplace(name, top());
            }
            bundle();
        }
        expect("}");
        if (!lex_.word().empty())
        {
            lex_.fail("unexpected text after trade");
        }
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
            {"External", kind::EXTERNAL}};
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
            "inverse"};
        if (result_.language_ > 1 && std::ranges::find(reserved_2, name) != std::end(reserved_2))
        {
            lex_.fail("reserved name '" + std::string(name) + "'");
        }
        if (names_.contains(std::string(name)) || result_.parameters_.contains(std::string(name)))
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
    // A literal date, or in version 2 a Date parameter to be resolved by bind.
    std::pair<day, std::string> date_value()
    {
        if (result_.language_ > 1 && declared_as(std::string(lex_.word()), kind::DATE))
        {
            return {day::min(), identifier()};
        }
        return {date(), {}};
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
        expect("\"");
        auto start = lex_.offset();
        while (!lex_.word().empty() && lex_.word() != "\"")
        {
            lex_.next();
        }
        swap.convention_ = lex_.slice(start);
        if (swap.convention_.empty() ||
            swap.convention_.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_") !=
                std::string::npos)
        {
            lex_.fail("invalid swap convention");
        }
        expect("\"");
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
        if (node.depth_ > 128 || result_.nodes_.size() >= 100000)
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
            args.push_back(disjunction(depth + 1));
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
        expect(",");
        auto [fixing, fixing_ref]       = date_value();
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
    node_id primary(unsigned depth)
    {
        auto loc  = lex_.location();
        auto span = open();
        if (accept("("))
        {
            auto id = result_.language_ > 1 ? disjunction(depth + 1) : expr(1, depth + 1);
            expect(")");
            return id;
        }
        if (accept("-"))
        {
            auto minus = constant(value_type::number, loc, {}, -1, span);
            auto value = expr(4, depth + 1);
            return apply(op::multiply, "*", std::array{minus, value}, loc, span);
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
    node_id top() { return result_.language_ > 1 ? disjunction(0) : expr(); }
    void    pay()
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
        day available = node.available_;
        for (const auto& guard : path_)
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
        for (const auto& guard : path_)
        {
            path_bytes_ += guard.text_.size() + sizeof(guard);
            if (path_bytes_ > std::size_t{8} * 1024 * 1024)
            {
                lex_.fail("expanded condition limit exceeded");
            }
        }
        payment p{result_.payments_.size() + 1, when, payer, receiver, node.unit_.currency_};
        result_.payments_.push_back({std::move(p), amount, path_, date_ref, location});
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
                pay();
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
    std::size_t                    path_bytes_ = 0;
    lexer                          lex_;
    program                        result_;
    std::map<std::string, node_id> names_;
    std::vector<guard>             path_;
};
}  // namespace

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
    return script(std::make_shared<detail::program>(parser(source, std::move(file)).run()));
}
}  // namespace xscript
