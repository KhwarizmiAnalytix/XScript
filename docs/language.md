# XScript language version 1

A file contains one template. Names are case-sensitive. Spaces and line breaks
separate tokens, and `#` starts a comment through the end of the line.
The first line declares the language version.

```text
language 1
trade Coupon(issuer: Party, holder: Party, benchmark: Index, threshold: Number) {
    let fixing = observe(benchmark, 2028-01-05, 2028-01-06)
    if fixing >= threshold then
        pay issuer -> holder on 2028-01-07 amount EUR 50
    end
    pay issuer -> holder on 2028-01-07 amount EUR 1000
}
```

With a threshold of 0.02 and a published fixing of 0.025, both payments
are due. With no fixing by January 7, the principal is due and the coupon
remains blocked. Each payment retains its own source-order ID.

## Grammar

Braces in quotes are literal. Square brackets around grammar elements
mean optional. A star means zero or more repetitions.

```text
file       = "language" "1" "trade" name "(" [parameter ("," parameter)*] ")"
             "{" (binding* bundle | swap) "}"
parameter  = name ":" ("Party" | "Index" | "Number" | "PositiveNumber")
binding    = "let" name "=" expression
bundle     = "empty" | clause clause*
clause     = payment | choice
payment    = "pay" party "->" party "on" date "amount" expression
choice     = "if" expression "then" bundle
             ("else" "if" expression "then" bundle)* ["else" bundle] "end"
expression = sum [("==" | "!=" | "<" | "<=" | ">" | ">=") sum]
sum        = product (("+" | "-") product)*
product    = primary (("*" | "/") primary)*
primary    = decimal | currency decimal | "true" | "false" | name
           | "-" primary | "(" expression ")"
           | "observe" "(" index "," date ["," date] ")"
```

- A name begins with an ASCII letter or underscore and can also contain
  digits. Reserve keywords and three uppercase letters for language use.
  Bindings are immutable, appear before payments and only refer to earlier names.
- A party or index refers to a parameter of the corresponding type. Supply all
  parameters once. Parties and indices bind to nonempty identifiers. The payer
  and receiver must differ. A positive number must be strictly greater than zero.
- Dates are valid Gregorian calendar days in `YYYY-MM-DD` form. A decimal
  contains digits and an optional fractional part. Write rates as decimals.
  A currency is a three-letter uppercase code without registry lookup.
- Add, subtract and compare numbers with numbers or like currencies with each
  other. Scale money by a number or divide money by money of the same currency
  for a ratio. Conditions require booleans. Payments require money. Signed
  amounts are from the receiver's perspective. The engine uses finite C++
  doubles and exact comparisons. Apply any required rounding outside this version.
- Payment clauses combine without netting. A choice selects the first true
  branch. Omitting the final else is equivalent to an empty branch.

## Observation and time rules

`observe(index, fixing, publication)` reads a numeric value by index and fixing
date. Publication defaults to the fixing date. Every observation that determines
an amount or chooses its branch must be available by payment day. Publication
precedes payment on the same day. The core uses explicit calendar dates.
It has no intraday ordering or automatic holiday adjustment.

1. `parse` checks syntax, types and time dependencies, including inactive branches.
2. `bind` supplies parameters and resolves choices determined by those parameters.
3. `requirements` lists each possible remaining payment with its conditions,
   unknown observations and any unconditional amount already determined.
4. `advance` takes an inclusive day and history. It stores supplied published
   values, eliminates impossible branches and emits due payments in date order.
   It retains missing obligations and reports the currently needed missing keys.
   Inactive branches do not require data. History beyond the cutoff is ignored.
5. Call `advance` on the returned `remaining_` contract for the next cutoff.
   An unchanged cutoff is allowed, so late fixings can be supplied. The first
   stored value for each key stays fixed. To correct a value, replay the original
   booking against corrected history. Reconcile previously emitted payments
   separately. Use `advance_strict` to reject a conflicting value instead of
   ignoring it, or `find_conflicts` to list them. The application owns booking
   IDs, storage and settlement.
6. `evaluate` resolves the whole remaining path with supplied scenario values.
   It fails if an active payment needs an unavailable input.

## Language 2: types and observables

`language 2` adds the following. Version 1 files are unchanged, and the new
words stay ordinary names there. [HybridCoupon](../Examples/HybridCoupon.trade)
uses most of them. The standalone swap constructor is not accepted.

### Parameters

| Type | Bound as | Value in expressions |
|---|---|---|
| `Number`, `PositiveNumber`, `Rate`, `Integer` | decimal | number |
| `Boolean` | `true` or `false` | boolean |
| `Money<ccy>` | `EUR 1000` | money |
| `FxRate<base, quote>` | positive decimal | FX rate, quote per unit of base |
| `Date` | `2028-01-05` | a date in `observe` and `pay ... on` |
| `Currency` | `EUR` | a unit in types and literals (`ccy 100`) |
| `Tenor` | `6M`, `10Y` | a tenor in rate types |
| `Equity<ccy>` | identifier | observes money |
| `FxPair<base, quote>` | identifier | observes an FX rate |
| `RateIndex<ccy, tenor>`, `CmsRate<ccy, tenor>` | identifier | observes a number |
| `External<category>` | identifier | observes a number |
| `Index`, `Party` | identifier | as in version 1 |

Observable identifiers use letters, digits, `.`, `_` and `-`. A currency or
tenor in a type is a literal or the name of a parameter.

### Expressions

`or` binds most loosely, then `and`, `not` and the comparisons.

| Function | Operands | Result |
|---|---|---|
| `min`, `max` | two or more of one unit | that unit |
| `abs`, `clamp(x, low, high)` | one unit | that unit |
| `exp`, `log`, `sqrt`, `pow(x, y)` | numbers | number |
| `convert(amount, quote)` | money in the base currency, FX rate | money in the quote currency |
| `inverse(quote)` | FX rate | FX rate with the pair reversed |

Money times money, money times an FX rate and arithmetic across currencies are
rejected. Money divided by money of one currency, or an FX rate divided by the
same pair, is a number.

### Fixing keys

`fixing_key::index_` is the canonical key of the observable. An `Index` keeps its
bound name.

```text
equity:EUR:SX5E        fx:EUR/USD:WMR        rate:EUR:6M:EURIBOR
cms:EUR:10Y:EURCMS     external:commodity:BRENT
```

On the command line, `equity:EUR:SX5E@2028-01-05=120` supplies a fixing, and
quote a money parameter, as in `"strike=EUR 100"`.

### Dates

With a `Date` parameter, the publication and payment order can only be checked
once dates are known, so `bind` reports those errors.

## Language 2: schedules, state and events

[WorstOfNote](../Examples/WorstOfNote.trade), [FxTarf](../Examples/FxTarf.trade),
[RangeAccrual](../Examples/RangeAccrual.trade) and
[HybridAutocallable](../Examples/HybridAutocallable.trade) show complete
products.

```text
state memory: Integer = 0
schedule quarterly = periodic(start, maturity, 3M, observation)

on quarterly {
    let level = observe(index) / initial
    memory = memory + 1
    if level >= 0.8 then
        pay issuer -> holder on lag(event_date, 2, settlement) amount coupon * memory
        memory = 0
    end
}
```

A trade lists `let`, `state` and `schedule` declarations, then optional payments
that need no state, then `on` blocks.

### State and statements

A state is `Number`, `Integer`, `Boolean` or `Money<ccy>` and has an initial
value. It can only be read inside an `on` block. A block holds `let` bindings,
assignments, payments, `if ... then ... [else ...] end`, `empty` and
`terminate`. `terminate` is the last statement of its block. A `Calendar`
parameter, or a calendar name, names the calendar.

### Schedules and dates

| Form | Dates |
|---|---|
| `dates(d1, d2, ...)` | the listed dates, increasing |
| `business_days(start, end, calendar)` | every business day, both ends included |
| `periodic(start, end, tenor, rule)` | adjusted period ends after `start`; a rule that is only a calendar means modified following |

`on` takes a schedule or a single date. `event_date` is the date of the current
event, and `observe(x)` in a block fixes on it. `lag(date, n, calendar)` moves a
date by `n` business days. Dates can be compared, which `bind` settles.
`if c then a else b` chooses a value.

### Business day conventions and day counts

```text
schedule quarterly = periodic(start, maturity, 3M, "MODFOLLOWING,EUTA")
on quarterly {
    let accrual = year_fraction(period_start, event_date, "ACT/360")
    pay issuer -> holder on adjust(event_date, "2BD,EUTA")
        amount notional * coupon * accrual
}
```

| Form | Meaning |
|---|---|
| `adjust(date, rule)` | the date moved by a business day convention or lag |
| `year_fraction(start, end, day_count)` | a number, fixed at booking |
| `period_start` | the previous date of the event's schedule, or the start of `periodic` for the first |

Each string can instead be a `BusinessDayConvention`, `DayCount` or `Calendar`
parameter. XScript passes it to the `reference_data`; with DateTime it is read by
`business_day_convention::from_string`, `day_count_fraction::from_string` and
`calendar::from_string`, for example `"FOLLOWING,GBLO+USNY"`, `"NONE"`,
`"-2BD,EUTA"`, `"2BD,EUTA&FOLLOWING,USNY"`, `"30/360"` or `"BUS/252,BRBD"`. A
wrong name is reported by `bind`, not by `parse`.

- A lag is written without `+`: `"2BD,EUTA"`. `"0BD,EUTA"` leaves a holiday
  where it is, unlike `lag(date, 0, calendar)`, which moves to the next business
  day.
- For the first period, `period_start` is `start` adjusted by the schedule's
  convention, or `start` as given if the rule is only a calendar. It is an error
  for the first date of `dates` or `business_days`, and for a single date.
- Periods run between adjusted dates. Accrual on unadjusted dates, stubs and
  `ACT/ACT ICMA` are not supported.
- A schedule keeps the dates whose unadjusted value is at or before `end`. Where
  `end` can be a holiday, compare with and act on `adjust(end, rule)`, as
  [AutocallNote](../Examples/AutocallNote.trade) does.
- `adjust`, `year_fraction` and `period_start` are reserved words.

### Calendars

XScript holds no calendars. Pass a `reference_data` to `bind`, such as
`datetime_reference_data` from
[`xscript/datetime.h`](../include/xscript/datetime.h)
(`-DXSCRIPT_WITH_DATETIME=ON`, target `XScript::DateTime`). Only `dates(...)`
schedules work without one. The command line tool loads them
with `--calendar NAME=FILE` in a DateTime build, one rule per line as read by
DateTime's `calendar_generator`.

## Language 2: exercise rights

```text
on dates(2028-04-05, 2028-07-05) {
    if exercise(holder) then
        pay issuer -> holder on event_date amount notional
        terminate
    end
}
```

`exercise(party)` is a Boolean that is true if `party` uses its right at that
event. It is only allowed inside `on`. It is an observation of kind `exercise`,
keyed `exercise:<party>`, so a past decision is stored like a fixing, as 0 or 1.
The script says who may decide and when, never how to decide optimally: that
belongs to a pricing provider.

## Inspecting a contract

[`xscript/ir.h`](../include/xscript/ir.h) gives a read-only view of what the
unpaid obligations can still reach: typed nodes with source spans, observation
slots, and payments with their conditions. An `observation_provider` answers
typed requests, and `supply` turns its answers into the history that `advance`
and `evaluate` accept. `xscript inspect` prints the canonical dump.


[FiveYearOIS](../Examples/FiveYearOIS.trade) shows the required field order.
A standalone swap takes two party parameters, a quoted convention key, a start
date, a positive month or year tenor, one positive money literal per leg, one
signed numeric quote per leg and the two party references. The first party pays
the first leg. The convention determines the other directions. Instruments
owns calendars, day counts, index rules, schedule resolution and pricing.
A swap must be the entire trade body. Conditional and bundled native swaps
are outside version 1.
