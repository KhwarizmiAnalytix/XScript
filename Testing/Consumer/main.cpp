#include <tradescript/tradescript.h>

int main()
{
    auto code = tradescript::parse(
        "language 1 trade T(a: Party,b: Party){pay a -> b on 2030-01-02 amount EUR 4}");
    auto trade = tradescript::bind(code, {{"a", "A"}, {"b", "B"}});
    auto flows = tradescript::evaluate(trade, {});
    return flows.size() == 1 && flows[0].amount_ == 4 ? 0 : 1;
}
