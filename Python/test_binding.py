"""Smoke test of the generated module against the reference values."""

import importlib
import pathlib

# Built from this directory by XBind, so it is not a project dependency.
xs = importlib.import_module("xscript_python")

ROOT = pathlib.Path(__file__).resolve().parents[1]
TERMS = {"issuer": "A", "holder": "B", "index": "X", "initial": "100"}

record = xs.book("T-1", (ROOT / "Examples/TwoDateNote.trade").read_text(), TERMS)
record, paid = xs.advance(record, "2028-01-07", {"X@2028-01-05": 105.0})
assert paid == [("2028-01-07", "EUR", "A", "B", 1080.0)], paid
assert xs.advance(record, "2028-01-07", {"X@2028-01-05": 105.0})[1] == []

call = (
    "language 2 trade Call(seller: Party, buyer: Party, underlying: Equity<EUR>) {"
    " pay seller -> buyer on 2028-01-05"
    " amount max(observe(underlying, 2028-01-05) - EUR 100, EUR 0) }"
)
PARTIES = {"seller": "A", "buyer": "B", "underlying": "SX5E"}
MARKET = ("SX5E", "EUR", "2027-01-05", 100.0, 0.02, 0.01, 0.2)
value = xs.price_black_scholes(call, PARTIES, *MARKET)
assert abs(value["EUR"] - 8.34940577) < 1e-8, value

# A stored booking is priced for what it still owes.
open_call = xs.book("T-3", call, PARTIES)
values, errors, how = xs.price_record_black_scholes(open_call, *MARKET, "B")
assert abs(values["EUR"] - value["EUR"]) < 1e-12, values
assert how["method"] == "closed_form" and how["valuation_date"] == "2027-01-05", how
assert how["perspective"] == "B" and how["model"], how

try:
    xs.book("T-2", "not a contract", {})
except RuntimeError:
    pass
else:
    raise AssertionError("a diagnostic must reach Python")

print("Python binding checks passed")
