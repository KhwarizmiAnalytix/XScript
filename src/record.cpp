// SPDX-FileCopyrightText: Copyright (c) 2026 XSigma

#include "xscript/record.h"

#include "model.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <set>

namespace xscript
{
namespace
{
constexpr std::size_t kMaxText  = std::size_t{64} << 20U;
constexpr std::size_t kMaxItems = 1'000'000;

calendar_answer question(
    char query, std::string_view calendar, day start, day end, std::string_view tenor, int count)
{
    return {query, std::string(calendar), start, end, std::string(tenor), count, {}};
}

bool same_question(const calendar_answer& a, const calendar_answer& b)
{
    return a.query_ == b.query_ && a.calendar_ == b.calendar_ && a.start_ == b.start_ &&
           a.end_ == b.end_ && a.tenor_ == b.tenor_ && a.count_ == b.count_;
}

class recorder final : public reference_data
{
public:
    recorder(const reference_data& source, std::vector<calendar_answer>& log)
        : source_(source), log_(log)
    {
    }
    std::vector<day> business_days(std::string_view calendar, day start, day end) const override
    {
        return keep(question('b', calendar, start, end, {}, 0),
            source_.business_days(calendar, start, end));
    }
    std::vector<day> periodic(
        std::string_view calendar, day start, day end, std::string_view tenor) const override
    {
        return keep(question('p', calendar, start, end, tenor, 0),
            source_.periodic(calendar, start, end, tenor));
    }
    day shift(std::string_view calendar, day date, int count) const override
    {
        const day moved = source_.shift(calendar, date, count);
        keep(question('s', calendar, date, date, {}, count), {moved});
        return moved;
    }
    day adjust(std::string_view rule, day date) const override
    {
        const day moved = source_.adjust(rule, date);
        keep(question('a', rule, date, date, {}, 0), {moved});
        return moved;
    }
    double year_fraction(std::string_view day_count, day start, day end) const override
    {
        const double value = source_.year_fraction(day_count, start, end);
        keep(question('y', day_count, start, end, {}, 0), {}, value);
        return value;
    }

private:
    std::vector<day> keep(calendar_answer entry, std::vector<day> dates, double value = 0) const
    {
        if (std::ranges::none_of(log_, [&](const auto& x) { return same_question(x, entry); }))
        {
            entry.dates_ = dates;
            entry.value_ = value;
            log_.push_back(std::move(entry));
        }
        return dates;
    }
    const reference_data&         source_;
    std::vector<calendar_answer>& log_;
};

class replay final : public reference_data
{
public:
    explicit replay(const std::vector<calendar_answer>& log) : log_(log) {}
    std::vector<day> business_days(std::string_view calendar, day start, day end) const override
    {
        return find(question('b', calendar, start, end, {}, 0));
    }
    std::vector<day> periodic(
        std::string_view calendar, day start, day end, std::string_view tenor) const override
    {
        return find(question('p', calendar, start, end, tenor, 0));
    }
    day shift(std::string_view calendar, day date, int count) const override
    {
        return single(question('s', calendar, date, date, {}, count));
    }
    day adjust(std::string_view rule, day date) const override
    {
        return single(question('a', rule, date, date, {}, 0));
    }
    double year_fraction(std::string_view day_count, day start, day end) const override
    {
        return stored(question('y', day_count, start, end, {}, 0)).value_;
    }

private:
    day single(const calendar_answer& wanted) const
    {
        const auto dates = find(wanted);
        if (dates.size() != 1)
        {
            throw diagnostic("record: a moved date needs exactly one answer");
        }
        return dates.front();
    }
    std::vector<day> find(const calendar_answer& wanted) const { return stored(wanted).dates_; }
    const calendar_answer& stored(const calendar_answer& wanted) const
    {
        for (const auto& entry : log_)
        {
            if (same_question(entry, wanted))
            {
                return entry;
            }
        }
        throw diagnostic("record: no stored calendar answer for " + wanted.calendar_);
    }
    const std::vector<calendar_answer>& log_;
};

contract bound(const trade_record& record)
{
    const replay calendars(record.calendars_);
    return xscript::bind(parse(record.source_, record.file_), record.terms_, calendars);
}

// Every field is "<length>:<bytes>", so no value needs escaping.
class writer
{
public:
    void text(std::string_view value)
    {
        out_ += std::to_string(value.size());
        out_ += ':';
        out_ += value;
        out_ += '\n';
    }
    void integer(long long value) { text(std::to_string(value)); }
    void date(day value) { integer(value.time_since_epoch().count()); }
    void number(double value)
    {
        char buffer[32];
        auto result = std::to_chars(buffer, buffer + sizeof(buffer), value);
        text({buffer, result.ptr});
    }
    std::string take() { return std::move(out_); }

private:
    std::string out_;
};

class reader
{
public:
    explicit reader(std::string_view input) : rest_(input) {}
    std::string_view text()
    {
        std::size_t size   = 0;
        const auto* begin  = rest_.data();
        const auto  result = std::from_chars(begin, begin + rest_.size(), size);
        if (result.ec != std::errc{} || result.ptr == begin + rest_.size() || *result.ptr != ':')
        {
            fail();
        }
        rest_.remove_prefix(static_cast<std::size_t>(result.ptr - begin) + 1);
        if (size >= rest_.size() || rest_[size] != '\n')
        {
            fail();
        }
        const auto value = rest_.substr(0, size);
        rest_.remove_prefix(size + 1);
        return value;
    }
    long long integer()
    {
        const auto value  = text();
        long long  result = 0;
        const auto parsed = std::from_chars(value.data(), value.data() + value.size(), result);
        if (parsed.ec != std::errc{} || parsed.ptr != value.data() + value.size())
        {
            fail();
        }
        return result;
    }
    std::size_t count()
    {
        const auto result = integer();
        if (result < 0 || static_cast<std::size_t>(result) > kMaxItems ||
            static_cast<std::size_t>(result) > rest_.size())
        {
            fail();
        }
        return static_cast<std::size_t>(result);
    }
    day date()
    {
        const auto value = integer();
        if (value < -10'000'000 || value > 10'000'000)
        {
            fail();
        }
        return day(std::chrono::days(value));
    }
    // Fixings are stored as given, so infinities and NaN are allowed.
    double number()
    {
        const auto value  = text();
        double     result = 0;
        const auto parsed = std::from_chars(value.data(), value.data() + value.size(), result);
        if (parsed.ec != std::errc{} || parsed.ptr != value.data() + value.size())
        {
            fail();
        }
        return result;
    }
    bool                     done() const { return rest_.empty(); }
    [[noreturn]] static void fail() { throw diagnostic("malformed trade record"); }

private:
    std::string_view rest_;
};
}  // namespace

trade_record book(std::string booking_id,
    std::string               source,
    terms                     inputs,
    const reference_data*     calendars,
    std::string               file)
{
    trade_record record;
    record.booking_id_ = std::move(booking_id);
    record.source_     = std::move(source);
    record.file_       = std::move(file);
    record.terms_      = std::move(inputs);
    const auto code    = parse(record.source_, record.file_);
    if (calendars != nullptr)
    {
        static_cast<void>(
            xscript::bind(code, record.terms_, recorder(*calendars, record.calendars_)));
    }
    else
    {
        static_cast<void>(xscript::bind(code, record.terms_));
    }
    return record;
}

contract open(const trade_record& record)
{
    if (record.format_ != trade_record::kFormat)
    {
        throw diagnostic(
            "record: migrate version 1 with independently confirmed payments before use");
    }
    auto result = bound(record);
    if (!record.through_)
    {
        if (!record.emitted_.empty())
        {
            throw diagnostic("record: payments were emitted without a cutoff");
        }
        return result;
    }
    auto       step   = advance(result, *record.through_, record.history_);
    auto       made   = std::move(step.due_);
    auto       ledger = record.emitted_;
    const auto id     = [](const cash_flow& flow) { return flow.payment_.id_; };
    std::ranges::sort(made, {}, id);
    std::ranges::sort(ledger, {}, id);
    if (made != ledger)
    {
        throw diagnostic(
            "record: replay does not reproduce the emitted payments of " + record.booking_id_);
    }
    return step.remaining_;
}

std::vector<cash_flow> advance(trade_record& record, day through, const fixings& history)
{
    const auto current = open(record);
    auto       step    = advance_strict(current, through, history);

    auto updated     = record;
    updated.through_ = through;
    // The lifecycle has already filtered unrelated and unpublished history.
    // The payment IR alone would omit observations used solely by public state.
    updated.history_ = step.remaining_.data_->known_;
    updated.emitted_.insert(updated.emitted_.end(), step.due_.begin(), step.due_.end());
    static_cast<void>(open(updated));  // the stored form must replay
    record = std::move(updated);
    return std::move(step.due_);
}

trade_record migrate_v1(trade_record record, const std::vector<cash_flow>& confirmed)
{
    if (record.format_ != 1)
    {
        throw diagnostic("migration requires a version 1 record");
    }
    std::map<std::size_t, const cash_flow*> by_id;
    for (const auto& flow : confirmed)
    {
        if (!by_id.emplace(flow.payment_.id_, &flow).second)
        {
            throw diagnostic("duplicate historical payment confirmation");
        }
    }
    for (auto& old : record.emitted_)
    {
        auto it = by_id.find(old.payment_.id_);
        if (it == by_id.end() || it->second->amount_ != old.amount_ ||
            it->second->payment_.date_ != old.payment_.date_)
        {
            throw diagnostic("missing or inconsistent historical payment confirmation");
        }
        old = *it->second;
        by_id.erase(it);
    }
    if (!by_id.empty())
    {
        throw diagnostic("unexpected historical payment confirmation");
    }
    record.format_ = trade_record::kFormat;
    static_cast<void>(open(record));
    return record;
}

std::string save(const trade_record& record)
{
    if (record.format_ != trade_record::kFormat)
    {
        throw diagnostic("record: migrate version 1 before saving");
    }
    writer out;
    out.text("xscript-record");
    out.integer(trade_record::kFormat);
    out.text(record.booking_id_);
    out.text(record.source_);
    out.text(record.file_);
    out.integer(static_cast<long long>(record.terms_.size()));
    for (const auto& [name, value] : record.terms_)
    {
        out.text(name);
        out.text(value);
    }
    out.integer(static_cast<long long>(record.calendars_.size()));
    for (const auto& entry : record.calendars_)
    {
        out.text(std::string_view(&entry.query_, 1));
        out.text(entry.calendar_);
        out.date(entry.start_);
        out.date(entry.end_);
        out.text(entry.tenor_);
        out.integer(entry.count_);
        out.integer(static_cast<long long>(entry.dates_.size()));
        for (auto date : entry.dates_)
        {
            out.date(date);
        }
        if (entry.query_ == 'y')
        {
            out.number(entry.value_);
        }
    }
    out.integer(static_cast<long long>(record.history_.size()));
    for (const auto& [key, value] : record.history_)
    {
        out.text(key.index_);
        out.date(key.date_);
        out.number(value);
    }
    out.integer(record.through_ ? 1 : 0);
    if (record.through_)
    {
        out.date(*record.through_);
    }
    out.integer(static_cast<long long>(record.emitted_.size()));
    for (const auto& item : record.emitted_)
    {
        out.integer(static_cast<long long>(item.payment_.id_));
        out.date(item.payment_.date_);
        out.number(item.amount_);
        out.text(item.payment_.payer_);
        out.text(item.payment_.receiver_);
        out.text(item.payment_.currency_);
    }
    return out.take();
}

trade_record load(std::string_view text)
{
    if (text.size() > kMaxText)
    {
        throw diagnostic("trade record is too large");
    }
    reader in(text);
    if (in.text() != "xscript-record")
    {
        reader::fail();
    }
    const auto format = in.integer();
    if (format != 1 && format != trade_record::kFormat)
    {
        throw diagnostic("unsupported trade record format " + std::to_string(format));
    }
    trade_record record;
    record.format_     = static_cast<int>(format);
    record.booking_id_ = in.text();
    record.source_     = in.text();
    record.file_       = in.text();
    for (auto n = in.count(); n > 0; --n)
    {
        std::string name(in.text());
        if (!record.terms_.emplace(std::move(name), in.text()).second)
        {
            reader::fail();
        }
    }
    for (auto n = in.count(); n > 0; --n)
    {
        calendar_answer entry;
        const auto      query = in.text();
        if (query != "b" && query != "p" && query != "s" &&
            (format == 1 || (query != "a" && query != "y")))
        {
            reader::fail();
        }
        entry.query_    = query.front();
        entry.calendar_ = in.text();
        entry.start_    = in.date();
        entry.end_      = in.date();
        entry.tenor_    = in.text();
        entry.count_    = static_cast<int>(in.integer());
        for (auto m = in.count(); m > 0; --m)
        {
            entry.dates_.push_back(in.date());
        }
        if (entry.query_ == 'y')
        {
            entry.value_ = in.number();
            if (!std::isfinite(entry.value_))
            {
                reader::fail();
            }
        }
        record.calendars_.push_back(std::move(entry));
    }
    for (auto n = in.count(); n > 0; --n)
    {
        std::string index(in.text());
        const auto  date = in.date();
        if (!record.history_.emplace(fixing_key{std::move(index), date}, in.number()).second)
        {
            reader::fail();
        }
    }
    const auto has_cutoff = in.integer();
    if (has_cutoff != 0 && has_cutoff != 1)
    {
        reader::fail();
    }
    if (has_cutoff != 0)
    {
        record.through_ = in.date();
    }
    for (auto n = in.count(); n > 0; --n)
    {
        const auto id = in.integer();
        if (id <= 0)
        {
            reader::fail();
        }
        cash_flow flow{{static_cast<std::size_t>(id), in.date(), {}, {}, {}}, in.number()};
        if (!std::isfinite(flow.amount_))
        {
            reader::fail();
        }
        if (format == trade_record::kFormat)
        {
            flow.payment_.payer_    = in.text();
            flow.payment_.receiver_ = in.text();
            flow.payment_.currency_ = in.text();
            if (flow.payment_.payer_.empty() || flow.payment_.receiver_.empty() ||
                !detail::is_currency(flow.payment_.currency_))
            {
                reader::fail();
            }
        }
        record.emitted_.push_back(std::move(flow));
    }
    if (!in.done())
    {
        reader::fail();
    }
    return record;
}
}  // namespace xscript
