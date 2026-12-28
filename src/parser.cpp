// SPDX-FileCopyrightText: Copyright (c) 2026 XSigma

#include "model.h"

#include <algorithm>
#include <iterator>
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
bool currency(std::string_view word)
{
    return word.size() == 3 &&
           std::ranges::all_of(word, [](char c) { return c >= 'A' && c <= 'Z'; });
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
    std::string      slice(std::size_t start) const
    {
        auto view = source_.substr(start, start_ - start);
        return std::string(view.substr(0, view.find_last_not_of(" \t\r\n") + 1));
    }
    void next()
    {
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
};

struct binary_op
{
    std::string_view text_;
    op               code_;
    int              precedence_;
};
constexpr binary_op operators[] = {{"==", op::EQ, 1},
    {"!=", op::NE, 1},
    {"<", op::LT, 1},
    {"<=", op::LE, 1},
    {">", op::GT, 1},
    {">=", op::GE, 1},
    {"+", op::ADD, 2},
    {"-", op::SUBTRACT, 2},
    {"*", op::MULTIPLY, 3},
    {"/", op::DIVIDE, 3}};

class parser
{
public:
    parser(std::string_view source, std::string file) : lex_(source, std::move(file)) {}
    program run()
    {
        expect("language");
        expect("1");
        expect("trade");
        result_.name_ = identifier();
        expect("(");
        if (!accept(")"))
        {
            do
            {
                auto name = new_name();
                expect(":");
                kind type;
                if (accept("Party"))
                {
                    type = kind::PARTY;
                }
                else if (accept("Index"))
                {
                    type = kind::INDEX;
                }
                else if (accept("Number"))
                {
                    type = kind::NUMBER;
                }
                else if (accept("PositiveNumber"))
                {
                    type = kind::POSITIVE_NUMBER;
                }
                else
                {
                    lex_.fail("unknown parameter type");
                }
                result_.parameters_.emplace(name, type);
                if (type == kind::NUMBER || type == kind::POSITIVE_NUMBER)
                {
                    expression input{op::INPUT, kind::NUMBER, lex_.location(), {}, name};
                    names_.emplace(name, add(input));
                }
            } while (accept(","));
            expect(")");
        }
        expect("{");
        if (accept("swap"))
        {
            result_.swap_ = swap_constructor();
        }
        else
        {
            while (accept("let"))
            {
                auto name = new_name();
                expect("=");
                names_.emplace(name, expr());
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
        if (currency(name) || std::ranges::find(reserved, name) != std::end(reserved))
        {
            lex_.fail("reserved name '" + std::string(name) + "'");
        }
        if (names_.contains(std::string(name)) || result_.parameters_.contains(std::string(name)))
        {
            lex_.fail("duplicate name '" + std::string(name) + "'");
        }
        return identifier();
    }
    std::string parameter(kind type)
    {
        auto found = result_.parameters_.find(std::string(lex_.word()));
        if (found == result_.parameters_.end() || found->second != type)
        {
            lex_.fail(
                type == kind::INDEX ? "expected Index parameter" : "expected Party parameter");
        }
        return identifier();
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
            if (!currency(lex_.word()))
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
        swap.payer_ = parameter(kind::PARTY);
        field("counterparty");
        swap.counterparty_ = parameter(kind::PARTY);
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
    node_id combine(binary_op operation, node_id lhs, node_id rhs, const std::string& location)
    {
        const auto& a       = result_.nodes_[lhs];
        const auto& b       = result_.nodes_[rhs];
        auto        invalid = [&]
        {
            throw diagnostic(location + "incompatible types or currencies for '" +
                             std::string(operation.text_) + "'");
        };
        if (a.type_ == kind::BOOLEAN || b.type_ == kind::BOOLEAN)
        {
            invalid();
        }
        std::string unit = a.currency_;
        if (operation.code_ == op::MULTIPLY)
        {
            if (!unit.empty() && !b.currency_.empty())
            {
                invalid();
            }
            if (unit.empty())
            {
                unit = b.currency_;
            }
        }
        else if (operation.code_ == op::DIVIDE)
        {
            if (!b.currency_.empty())
            {
                if (unit != b.currency_)
                {
                    invalid();
                }
                unit.clear();
            }
        }
        else if (unit != b.currency_)
        {
            invalid();
        }
        auto type = unit.empty() ? kind::NUMBER : kind::MONEY;
        if (operation.precedence_ == 1)
        {
            type = kind::BOOLEAN;
            unit.clear();
        }
        return add({operation.code_,
            type,
            location,
            unit,
            {},
            0,
            day::min(),
            std::max(a.available_, b.available_),
            lhs,
            rhs,
            1 + std::max(a.depth_, b.depth_)});
    }
    node_id primary(unsigned depth)
    {
        auto loc = lex_.location();
        if (accept("("))
        {
            auto id = expr(1, depth + 1);
            expect(")");
            return id;
        }
        if (accept("-"))
        {
            auto minus = add({op::CONSTANT, kind::NUMBER, loc, {}, {}, -1});
            return combine({"*", op::MULTIPLY, 3}, minus, expr(4, depth + 1), loc);
        }
        if (accept("observe"))
        {
            expect("(");
            auto name = parameter(kind::INDEX);
            expect(",");
            auto fixing    = date();
            auto available = accept(",") ? date() : fixing;
            if (available < fixing)
            {
                throw diagnostic(loc + "publication precedes fixing");
            }
            expect(")");
            return add({op::OBSERVE, kind::NUMBER, loc, {}, name, 0, fixing, available});
        }
        if (accept("true"))
        {
            return add({op::CONSTANT, kind::BOOLEAN, loc, {}, {}, 1});
        }
        if (accept("false"))
        {
            return add({op::CONSTANT, kind::BOOLEAN, loc, {}, {}, 0});
        }
        std::string unit;
        if (currency(lex_.word()))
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
            return add(
                {op::CONSTANT, unit.empty() ? kind::NUMBER : kind::MONEY, loc, unit, {}, value});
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
        auto lhs = primary(depth);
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
            lhs      = combine(*it, lhs, rhs, loc);
        }
    }
    void pay()
    {
        auto payer = parameter(kind::PARTY);
        expect("->");
        auto receiver = parameter(kind::PARTY);
        expect("on");
        auto when = date();
        expect("amount");
        auto        amount = expr();
        const auto& node   = result_.nodes_[amount];
        if (node.type_ != kind::MONEY)
        {
            throw diagnostic(node.location_ + "payment amount must be money");
        }
        day available = node.available_;
        for (const auto& guard : path_)
        {
            available = std::max(available, result_.nodes_[guard.test_].available_);
        }
        if (available > when)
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
        payment p{result_.payments_.size() + 1, when, payer, receiver, node.currency_};
        result_.payments_.push_back({std::move(p), amount, path_});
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
            auto test  = expr();
            if (result_.nodes_[test].type_ != kind::BOOLEAN)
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
