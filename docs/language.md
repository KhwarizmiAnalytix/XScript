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

## Native constructor

[FiveYearOIS](../Examples/FiveYearOIS.trade) shows the required field order.
A standalone swap takes two party parameters, a quoted convention key, a start
date, a positive month or year tenor, one positive money literal per leg, one
signed numeric quote per leg and the two party references. The first party pays
the first leg. The convention determines the other directions. Instruments
owns calendars, day counts, index rules, schedule resolution and pricing.
A swap must be the entire trade body. Conditional and bundled native swaps
are outside version 1.
