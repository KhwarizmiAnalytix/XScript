// SPDX-FileCopyrightText: Copyright (c) 2026 XSigma

#include <iostream>
#include <xscript/ir.h>
#include <xscript/xscript.h>

int main()
try
{
    auto code = xscript::parse(
        "language 1 trade T(a: Party,b: Party){pay a -> b on 2030-01-02 amount EUR 4}");
    auto trade = xscript::bind(code, {{"a", "A"}, {"b", "B"}});
    auto flows = xscript::evaluate(trade, {});
    auto ir    = xscript::ir::inspect(trade);
    xscript::ir::validate(ir);
    if (ir.payments_.size() != 1)
    {
        return 1;
    }
    return flows.size() == 1 && flows[0].amount_ == 4 ? 0 : 1;
}
catch (const std::exception& e)
{
    std::cerr << e.what() << '\n';
    return 1;
}
