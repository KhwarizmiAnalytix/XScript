// SPDX-FileCopyrightText: Copyright (c) 2026 XSigma

#pragma once

#include "xscript/xscript.h"

/// A durable, replayable booking. It stores what is needed to rebuild the
/// contract exactly: source, terms, calendar answers and accepted history. It
/// records what was emitted, not what was settled.
namespace xscript
{
/// One answer a calendar gave at booking, so that a later change to the
/// calendar does not move the dates of the trade.
struct calendar_answer
{
    char             query_ = 'b';  ///< b business days, p periodic, s shift
    std::string      calendar_;
    day              start_{};
    day              end_{};
    std::string      tenor_;
    int              count_ = 0;
    std::vector<day> dates_;
    bool             operator==(const calendar_answer&) const = default;
};

struct emitted_payment
{
    std::size_t id_;
    day         date_;
    double      amount_;
    bool        operator==(const emitted_payment&) const = default;
};

struct trade_record
{
    static constexpr int kFormat = 1;

    std::string                  booking_id_;
    std::string                  source_;
    std::string                  file_;  ///< name used in diagnostics
    terms                        terms_;
    std::vector<calendar_answer> calendars_;
    fixings                      history_;  ///< accepted values; never overwritten
    std::optional<day>           through_;
    std::vector<emitted_payment> emitted_;
    bool                         operator==(const trade_record&) const = default;
};

/// Bind once and keep what the calendars answered. calendars may be null.
trade_record book(std::string booking_id,
    std::string               source,
    terms                     inputs,
    const reference_data*     calendars = nullptr,
    std::string               file      = "<input>");

/// The residual contract of the record, rebuilt by replay. Throws if the replay
/// does not reproduce the payments the record says were emitted.
contract open(const trade_record& record);

/// advance_strict() on the record: returns only payments not emitted before and
/// updates history, cutoff and ledger. The record is unchanged if it throws.
std::vector<cash_flow> advance(trade_record& record, day through, const fixings& history);

/// Canonical text, the same for equal records.
std::string save(const trade_record& record);
/// Throws diagnostic for malformed text or an unknown format version.
trade_record load(std::string_view text);
}  // namespace xscript
