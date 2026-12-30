# Plan: business day conventions and day counts in XScript

Design proposal, 2026-12-30. Based on reading the source; nothing was built or
run for it. It was approved, and phases 1 to 3 were then implemented; see the
[language guide](language.md) for what was built. Phase 4, calendars on the
command line, is not done.

## Conclusion

It can be done without any change to pricing or execution. All dates are already
resolved by `bind`, so a year fraction can become an ordinary constant there.
DateTime already has the conventions and day counts; XScript only needs to ask
for them.

## Present state

| Capability | Today |
|---|---|
| Calendars | Yes, through `reference_data`; `datetime_reference_data` uses DateTime |
| Business day lags | `lag(date, n, calendar)` |
| Schedules | `periodic`, `business_days`, `dates` |
| Business day convention | Fixed: `periodic` is always modified following, written by hand in `datetime.h` |
| Adjusting a single date | Only `lag(date, 0, calendar)`, which is "following" |
| Day count | None. Scripts write the fraction by hand, such as `0.25` in `RangeAccrual.trade` |
| Command line | No calendars |

## Proposed language

```text
schedule quarterly = periodic(start, maturity, 3M, "MODFOLLOWING,GBLO+USNY")

on quarterly {
    let accrual = year_fraction(period_start, event_date, "ACT/360")
    pay issuer -> holder on adjust(event_date, "2BD,GBLO&FOLLOWING,USNY")
        amount notional * coupon * accrual
}
```

| Addition | Meaning |
|---|---|
| Fourth argument of `periodic` | Either a convention with its calendar, or a calendar alone, which means modified following as now |
| `adjust(date, convention)` | One adjusted date |
| `year_fraction(start, end, day_count)` | A number, fixed at booking |
| `period_start` | The previous date of the event's schedule, or the start of `periodic` for the first. An error where there is none, such as the first of `dates(...)` |
| `DayCount`, `BusinessDayConvention`, `Calendar` parameters | Let a trade supply the same strings as terms |

## Strings

Calendar, business day convention and day count are strings everywhere: quoted
in a script, plain text in terms. The adapter converts each with DateTime and
XScript keeps no enum or list of names, so a name DateTime learns works without
changing XScript.

| String | Converted by | Examples |
|---|---|---|
| Calendar | `datetime::calendar::from_string` | `"GBLO"`, `"GBLO+USNY"`, `"GBLO~USNY"` |
| Business day convention | `datetime::business_day_convention::from_string` | `"FOLLOWING"`, `"MODFOLLOWING"`, `"NONE"` |
| Day count | `datetime::day_count_fraction::from_string` | `"ACT/360"`, `"30/360"`, `"BUS/252,BRBD"` |

- A convention is one string with its calendar, such as `"MODFOLLOWING,EUTA"`,
  passed to DateTime unchanged.
- A business day lag is a convention string too: `"2BD,EUTA"` or `"-2BD,EUTA"`,
  and `&` chains it with an adjustment. So `adjust` covers lags, and new scripts
  need no calendar on its own except for `business_days`. `lag(date, n,
  calendar)` stays for existing scripts.
- A leading `+`, as in `"+2BD,EUTA"`, is rejected by DateTime's parser today.
  Accepting it would be a change in DateTime, not a rewrite in XScript.
- `"0BD,EUTA"` leaves the date where it is, whereas `lag(date, 0, calendar)`
  moves a holiday to the next business day.
- A bare calendar name, as scripts write today, stays valid. A quoted string is
  needed for combinations such as `"GBLO+USNY"`.
- Calendar and day count names are case sensitive; convention names are not.
- An unknown name is a diagnostic at `bind`, with the script position.
  `xscript check` without terms cannot validate names, because the core has no
  DateTime.

## Design

1. **Core stays free of DateTime.** Add `adjust` and `year_fraction` to
   `reference_data`, and a convention argument to `periodic`. New methods throw
   a diagnostic by default, so existing implementations still compile when a
   script does not use them.
2. **Adapter.** `datetime_reference_data` converts the strings as above and
   replaces its hand-written modified following.
3. **Binding.** `year_fraction` folds to a constant. The IR, kernels and pricing
   providers see nothing new.
4. **Trade records.** `book` stores every answer, so `open` needs no calendar.
   `calendar_answer` today holds only dates; it must also hold a number and a
   convention. Record format 2 is not committed yet, so do this **before**
   release and avoid a format 3.
5. **Command line.** With `XSCRIPT_WITH_DATETIME`, accept
   `--calendar NAME=holidays.txt`. This also lets `explain` and `compare` handle
   `WorstOfNote`.

## Phases

| Phase | Work | Done when |
|---|---|---|
| 1 | Convention on `periodic`, `adjust`, adapter | Each supported convention agrees with DateTime across month ends and holidays; existing scripts have unchanged fingerprints |
| 2 | `year_fraction`, `period_start` | Values agree with DateTime for each supported day count, including leap years; the first and later periods are right |
| 3 | Records | A booked trade reopens without calendars with identical payments; version 1 migration still passes |
| 4 | Command line calendars | `explain` and `compare` run on `WorstOfNote`, including a holiday that moves a settlement date |

Every phase covers CMake and Bazel, `language.md`, the Python record path and
installed consumers.

## Left out

- `ACT/ACT ICMA`, which needs the nominal coupon periods. DateTime parses it and
  then refuses it without them.
- IMM and day-of-month rolls, which take no calendar and need their own tests.
- Stubs, end-of-month rolls on schedules, and accrual on unadjusted dates with
  adjusted payment. In phase 2 both dates of a period are adjusted ones. Bonds
  on 30/360 often need unadjusted accrual, so this is the likely next step.
- Native swaps: Instruments already owns their conventions.
- The pricing models' own time measure, used for discounting and diffusion.

## Decisions needed

1. Approve the additions to the language and to `reference_data`.
2. Should record format 2 take this before it is committed? Recommended.
3. Is accrual on adjusted dates enough at first, or is unadjusted accrual needed
   for your products?
4. For the command line, holiday files, or calendars registered some other way?
