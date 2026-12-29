"""The Python binding prices the same call as the C++ runner."""

import importlib

xbench = importlib.import_module("xbench")
xs = importlib.import_module("xscript_python")

CALL = (
    "language 2 trade Call(seller: Party, buyer: Party, underlying: Equity<EUR>) {"
    " pay seller -> buyer on 2028-01-05"
    " amount max(observe(underlying, 2028-01-05) - EUR 100, EUR 0) }"
)
PARTIES = {"seller": "A", "buyer": "B", "underlying": "SX5E"}
MARKET = ("SX5E", "EUR", "2027-01-05", 100.0, 0.02, 0.01, 0.2)

bench = xbench.Runner("xscript")
bench.run("call_price", lambda: xs.price_black_scholes(CALL, PARTIES, *MARKET)["EUR"])
bench.write()
