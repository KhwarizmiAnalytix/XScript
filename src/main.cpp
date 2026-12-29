// SPDX-FileCopyrightText: Copyright (c) 2026 XSigma

#include "xscript/ir.h"
#include "xscript/xscript.h"

#include <fstream>
#include <iomanip>
#include <iostream>
#include <string>

namespace ts = xscript;
namespace
{
constexpr auto usage =
    R"(Usage: xscript COMMAND FILE [name=value ...] [index@YYYY-MM-DD=value ...]
  check           Parse and check a template, optionally bind its terms
  requirements    Show possible payments and outstanding observations
  advance         Apply history through --through YYYY-MM-DD (inclusive)
  evaluate        Emit undiscounted payments for one scenario
  inspect         Print the contract IR and its fingerprint
)";
void describe(const ts::contract& trade)
{
    for (const auto& item : ts::requirements(trade))
    {
        auto& p = item.payment_;
        std::cout << "pending #" << p.id_ << " " << ts::iso_date(p.date_) << " " << p.payer_
                  << " -> " << p.receiver_ << " " << p.currency_;
        if (item.known_amount_)
        {
            std::cout << " " << *item.known_amount_;
        }
        for (const auto& condition : item.conditions_)
        {
            std::cout << " if " << condition;
        }
        std::cout << '\n';
        for (const auto& obs : item.observations_)
        {
            std::cout << "  observe " << obs.key_.index_ << "@" << ts::iso_date(obs.key_.date_)
                      << " available " << ts::iso_date(obs.available_) << '\n';
        }
    }
}
void print(const std::vector<ts::cash_flow>& payments)
{
    for (auto& flow : payments)
    {
        auto& p = flow.payment_;
        std::cout << "due #" << p.id_ << " " << ts::iso_date(p.date_) << " " << p.payer_ << " -> "
                  << p.receiver_ << " " << p.currency_ << " " << flow.amount_ << '\n';
    }
}

int run(int argc, char** argv)
{
    if (argc == 2 && std::string_view(argv[1]) == "--help")
    {
        std::cout << usage;
        return 0;
    }
    if (argc < 3)
    {
        throw ts::diagnostic(usage);
    }
    std::string_view command = argv[1];
    if (command != "check" && command != "requirements" && command != "advance" &&
        command != "evaluate" && command != "inspect")
    {
        throw ts::diagnostic(usage);
    }
    std::ifstream file(argv[2]);
    if (!file)
    {
        throw ts::diagnostic("cannot open " + std::string(argv[2]));
    }
    std::string source(1024 * 1024 + 1, '\0');
    file.read(source.data(), static_cast<std::streamsize>(source.size()));
    if (file.bad())
    {
        throw ts::diagnostic("cannot read " + std::string(argv[2]));
    }
    source.resize(static_cast<std::size_t>(file.gcount()));
    auto                   script = ts::parse(source, argv[2]);
    ts::terms              terms;
    ts::fixings            data;
    std::optional<ts::day> through;
    for (int i = 3; i < argc; ++i)
    {
        std::string arg = argv[i];
        if (arg == "--through" && !through && command == "advance" && i + 1 < argc)
        {
            through = ts::parse_date(argv[++i]);
            continue;
        }
        auto eq = arg.find('=');
        if (eq == std::string::npos || eq == 0 || eq + 1 == arg.size())
        {
            throw ts::diagnostic("invalid argument '" + arg + "'");
        }
        auto key = arg.substr(0, eq), value = arg.substr(eq + 1);
        auto at = key.find('@');
        if (at == std::string::npos)
        {
            if (!terms.emplace(key, value).second)
            {
                throw ts::diagnostic("duplicate parameter " + key);
            }
        }
        else
        {
            if (at == 0 || (command != "advance" && command != "evaluate"))
            {
                throw ts::diagnostic("unexpected fixing " + key);
            }
            ts::fixing_key fixing{key.substr(0, at), ts::parse_date(key.substr(at + 1))};
            if (!data.emplace(fixing, ts::parse_number(value)).second)
            {
                throw ts::diagnostic("duplicate fixing " + key);
            }
        }
    }
    if (command == "check")
    {
        if (!terms.empty())
        {
            if (script.is_swap())
            {
                (void)script.bind_swap(terms);
            }
            else
            {
                (void)ts::bind(script, terms);
            }
        }
        std::cout << script.name() << (script.is_swap() ? " (swap syntax only)" : "") << " OK\n";
        return 0;
    }
    auto trade = ts::bind(script, terms);
    std::cout << std::setprecision(15);
    if (command == "inspect")
    {
        auto representation = ts::ir::inspect(trade);
        std::cout << ts::ir::dump(representation) << "fingerprint "
                  << ts::ir::fingerprint(representation) << '\n';
    }
    else if (command == "requirements")
    {
        describe(trade);
    }
    else if (command == "evaluate")
    {
        print(ts::evaluate(trade, data));
    }
    else
    {
        if (!through)
        {
            throw ts::diagnostic("advance requires --through YYYY-MM-DD");
        }
        auto result = ts::advance(trade, *through, data);
        print(result.due_);
        describe(result.remaining_);
        for (const auto& key : result.missing_)
        {
            std::cerr << "missing fixing " << key.index_ << "@" << ts::iso_date(key.date_) << '\n';
        }
        if (!result.missing_.empty())
        {
            return 2;
        }
    }
    return 0;
}
}  // namespace
int main(int argc, char** argv)
{
    try
    {
        return run(argc, argv);
    }
    catch (const std::exception& e)
    {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
