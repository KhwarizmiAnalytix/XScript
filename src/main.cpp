// SPDX-FileCopyrightText: Copyright (c) 2026 XSigma

#include "xscript/ir.h"
#include "xscript/record.h"
#include "xscript/xscript.h"
#ifdef XSCRIPT_CLI_DATETIME
#include "calendar/calendar.h"
#include "calendar/calendar_generator.h"
#include "xscript/datetime.h"
#endif

#include <algorithm>
#include <charconv>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <set>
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
  explain         Show how each payment is decided at --through YYYY-MM-DD
  compare         compare OLD NEW ...: what a template change does at --through
  book            Print the trade record of a booking; requires --id ID
  open            open RECORD: show a booked trade from its record alone
Options:
  --calendar NAME=FILE   Load the holidays of a calendar, repeatable (DateTime builds)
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

// Shortest form that round-trips: a level just under a barrier must not print
// as the barrier.
std::string number(std::optional<double> value)
{
    if (!value)
    {
        return "unknown";
    }
    char       buffer[32];
    const auto result = std::to_chars(buffer, buffer + sizeof(buffer), *value);
    return {buffer, result.ptr};
}

std::string route(const ts::payment& p)
{
    return ts::iso_date(p.date_) + " " + p.payer_ + " -> " + p.receiver_ + " " + p.currency_;
}

void print(const std::vector<ts::traced_read>& reads)
{
    for (const auto& read : reads)
    {
        std::cout << "  read " << read.observation_.key_.index_ << "@"
                  << ts::iso_date(read.observation_.key_.date_) << " available "
                  << ts::iso_date(read.observation_.available_) << " = " << number(read.value_)
                  << '\n';
    }
}

std::string status(const ts::traced_payment& item, ts::day through)
{
    for (const auto& condition : item.conditions_)
    {
        if (!condition.value_)
        {
            return "undecided";
        }
        if (*condition.value_ != condition.expected_)
        {
            return "not paid";
        }
    }
    if (!item.amount_)
    {
        return "blocked";
    }
    return item.payment_.date_ > through ? "pending" : "due";
}

void print(const ts::explanation& trace, ts::day through)
{
    for (const auto& event : trace.events_)
    {
        std::cout << "event " << ts::iso_date(event.date_) << " " << event.label_ << '\n';
        print(event.reads_);
        for (const auto& state : event.states_)
        {
            std::cout << "  state " << state.name_ << " " << number(state.before_) << " -> "
                      << number(state.after_) << '\n';
        }
    }
    for (const auto& item : trace.payments_)
    {
        std::cout << "payment #" << item.payment_.id_ << " " << route(item.payment_) << " "
                  << status(item, through);
        if (item.amount_)
        {
            std::cout << " " << number(item.amount_);
        }
        std::cout << "\n  at " << item.location_ << '\n';
        for (const auto& condition : item.conditions_)
        {
            std::cout << "  " << (condition.expected_ ? "if " : "unless ") << condition.text_
                      << " : "
                      << (!condition.value_      ? "unknown"
                             : *condition.value_ ? "true"
                                                 : "false")
                      << '\n';
        }
        print(item.reads_);
    }
}

// Obligations still standing after the cutoff, matched across versions by date,
// parties and currency because payment ids follow source positions.
using obligations = std::map<std::string, std::vector<std::string>>;
obligations standing(const ts::explanation& trace, ts::day through)
{
    obligations result;
    for (const auto& item : trace.payments_)
    {
        if (status(item, through) != "not paid")
        {
            result[route(item.payment_)].push_back(number(item.amount_));
        }
    }
    for (auto& [key, amounts] : result)
    {
        std::ranges::sort(amounts);
    }
    return result;
}

std::set<std::string> future_inputs(
    const ts::contract& trade, ts::day through, const ts::fixings& history)
{
    std::set<std::string> result;
    for (const auto& item : ts::requirements(ts::advance(trade, through, history).remaining_))
    {
        for (const auto& obs : item.observations_)
        {
            result.insert(obs.key_.index_ + "@" + ts::iso_date(obs.key_.date_));
        }
    }
    return result;
}

std::string joined(const std::vector<std::string>& amounts)
{
    std::string result;
    for (const auto& amount : amounts)
    {
        result += (result.empty() ? "" : ", ") + amount;
    }
    return result.empty() ? "none" : result;
}

void compare(const ts::contract& before,
    const ts::contract&          after,
    ts::day                      through,
    const ts::fixings&           history)
{
    const auto left    = ts::explain(before, through, history);
    const auto right   = ts::explain(after, through, history);
    const auto outcome = [](const ts::traced_condition& c)
    {
        return (c.expected_ ? "" : "not ") + c.text_ + " : " +
               (!c.value_      ? "unknown"
                   : *c.value_ ? "true"
                               : "false");
    };
    bool diverged = false;
    for (std::size_t i = 0; !diverged && i < left.payments_.size() && i < right.payments_.size();
        ++i)
    {
        const auto& a = left.payments_[i].conditions_;
        const auto& b = right.payments_[i].conditions_;
        for (std::size_t k = 0; !diverged && k < a.size() && k < b.size(); ++k)
        {
            if (a[k].value_ != b[k].value_ || a[k].expected_ != b[k].expected_)
            {
                std::cout << "first divergent condition, payment #"
                          << left.payments_[i].payment_.id_ << "\n  old " << outcome(a[k])
                          << "\n  new " << outcome(b[k]) << '\n';
                diverged = true;
            }
        }
    }

    const auto old_flows = standing(left, through), new_flows = standing(right, through);
    auto       keys = old_flows;
    keys.insert(new_flows.begin(), new_flows.end());
    bool changed = false;
    for (const auto& [key, unused] : keys)
    {
        const auto a = old_flows.contains(key) ? old_flows.at(key) : std::vector<std::string>{};
        const auto b = new_flows.contains(key) ? new_flows.at(key) : std::vector<std::string>{};
        if (a != b)
        {
            std::cout << (a.size() > 1 || b.size() > 1 ? "uncertain match " : "changed ") << key
                      << ": " << joined(a) << " => " << joined(b) << '\n';
            changed = true;
        }
    }
    const auto old_inputs = future_inputs(before, through, history);
    const auto new_inputs = future_inputs(after, through, history);
    for (const auto& key : old_inputs)
    {
        if (!new_inputs.contains(key))
        {
            std::cout << "no longer required " << key << '\n';
            changed = true;
        }
    }
    for (const auto& key : new_inputs)
    {
        if (!old_inputs.contains(key))
        {
            std::cout << "newly required " << key << '\n';
            changed = true;
        }
    }
    if (!changed)
    {
        std::cout << "no difference in payments or future inputs on this history\n";
    }
}

std::string read_file(const std::string& path, std::size_t limit = std::size_t{1} << 20U)
{
    std::ifstream file(path);
    if (!file)
    {
        throw ts::diagnostic("cannot open " + path);
    }
    // One byte past the limit is kept, so that the reader rejects a longer file.
    std::string source;
    char        block[4096];
    while (source.size() <= limit && file)
    {
        file.read(block, sizeof(block));
        source.append(block, static_cast<std::size_t>(file.gcount()));
    }
    if (file.bad())
    {
        throw ts::diagnostic("cannot read " + path);
    }
    source.resize(std::min(source.size(), limit + 1));
    return source;
}

ts::script read_script(const char* path)
{
    return ts::parse(read_file(path), path);
}

// The record holds the calendar answers, so no calendar is needed here.
void show(const std::string& path)
{
    const auto record = ts::load(read_file(path, std::size_t{64} << 20U));
    const auto trade  = ts::open(record);
    std::cout << std::setprecision(15) << "booking " << record.booking_id_ << " " << record.file_
              << '\n';
    for (const auto& [name, value] : record.terms_)
    {
        std::cout << "term " << name << "=" << value << '\n';
    }
    for (const auto& [key, value] : record.history_)
    {
        std::cout << "fixing " << key.index_ << "@" << ts::iso_date(key.date_) << "="
                  << number(value) << '\n';
    }
    if (record.through_)
    {
        std::cout << "through " << ts::iso_date(*record.through_) << '\n';
    }
    print(record.emitted_);
    describe(trade);
}

// NAME=FILE, the file holding the rules of datetime::calendar_generator. Outside
// the years generated the calendar fails instead of answering "no holiday".
void load_calendar(const std::string& option, std::set<std::string>& loaded)
{
    const auto eq = option.find('=');
    if (eq == std::string::npos || eq == 0 || eq + 1 == option.size())
    {
        throw ts::diagnostic("--calendar expects NAME=FILE, got '" + option + "'");
    }
    const auto name = option.substr(0, eq);
    if (!loaded.insert(name).second)
    {
        throw ts::diagnostic("duplicate calendar " + name);
    }
#ifdef XSCRIPT_CLI_DATETIME
    constexpr int first = 1970, last = 2199;
    const auto    rules = read_file(option.substr(eq + 1));
    try
    {
        const auto holidays =
            datetime::calendar::from_holidays(datetime::weekend_enum::SATURDAY_SUNDAY,
                datetime::calendar_generator(rules).generate(first, last));
        datetime::calendar::register_calendar(name,
            datetime::calendar::with_coverage(
                holidays, datetime::date(first, 1, 1), datetime::date(last, 12, 31)));
    }
    catch (const std::exception& e)
    {
        throw ts::diagnostic("calendar " + name + ": " + e.what());
    }
#else
    throw ts::diagnostic("--calendar needs a build with XSCRIPT_WITH_DATETIME=ON");
#endif
}

ts::contract bound(const ts::script& script, const ts::terms& terms)
{
#ifdef XSCRIPT_CLI_DATETIME
    return ts::bind(script, terms, ts::datetime_reference_data{});
#else
    return ts::bind(script, terms);
#endif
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
    if (command == "open")
    {
        if (argc != 3)
        {
            throw ts::diagnostic(usage);
        }
        show(argv[2]);
        return 0;
    }
    if (command != "check" && command != "requirements" && command != "advance" &&
        command != "evaluate" && command != "inspect" && command != "explain" &&
        command != "compare" && command != "book")
    {
        throw ts::diagnostic(usage);
    }
    const bool comparing = command == "compare";
    if (comparing && argc < 4)
    {
        throw ts::diagnostic(usage);
    }
    const bool             dated  = command == "advance" || command == "explain" || comparing;
    auto                   script = read_script(argv[2]);
    ts::terms              terms;
    ts::fixings            data;
    std::optional<ts::day> through;
    std::set<std::string>  calendars;
    std::string            booking_id;
    for (int i = comparing ? 4 : 3; i < argc; ++i)
    {
        std::string arg = argv[i];
        if (arg == "--through" && !through && dated && i + 1 < argc)
        {
            through = ts::parse_date(argv[++i]);
            continue;
        }
        if (arg == "--calendar" && i + 1 < argc)
        {
            load_calendar(argv[++i], calendars);
            continue;
        }
        if (arg == "--id" && booking_id.empty() && command == "book" && i + 1 < argc)
        {
            booking_id = argv[++i];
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
            if (at == 0 || (!dated && command != "evaluate"))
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
                (void)bound(script, terms);
            }
        }
        std::cout << script.name() << (script.is_swap() ? " (swap syntax only)" : "") << " OK\n";
        return 0;
    }
    if (command == "book")
    {
        if (booking_id.empty())
        {
            throw ts::diagnostic("book requires --id ID");
        }
#ifdef XSCRIPT_CLI_DATETIME
        const ts::datetime_reference_data data_source;
        const ts::reference_data* const   reference = &data_source;
#else
        const ts::reference_data* const reference = nullptr;
#endif
        std::cout << ts::save(ts::book(booking_id, read_file(argv[2]), terms, reference, argv[2]));
        return 0;
    }
    auto trade = bound(script, terms);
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
            throw ts::diagnostic(std::string(command) + " requires --through YYYY-MM-DD");
        }
        if (command == "explain")
        {
            print(ts::explain(trade, *through, data), *through);
            return 0;
        }
        if (comparing)
        {
            compare(trade, bound(read_script(argv[3]), terms), *through, data);
            return 0;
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
