// SPDX-FileCopyrightText: Copyright (c) 2026 XSigma

#pragma once

#include "xgraph_builder.h"
#include "xgraph_call.h"
#include "xscript/pricing.h"

#include <memory>
#include <string>
#include <utility>
#include <vector>

/// Contracts as nodes of an XGraph application graph, at the granularity of a
/// whole valuation. XGraph decides what to recompute; the contract stays in
/// XScript and no expression of it becomes a graph node.
///
/// XGraph requires node results to be safe to read from several threads, so a
/// model, a planner and its providers must be immutable while a session runs.
namespace xscript::graph
{
/// What a model node must return: exactly this type, so build it with
/// std::static_pointer_cast or an explicit return type.
using model_ptr = std::shared_ptr<const pricing::model>;

/// The residual contract of `trade` after the history an input node supplies, as
/// `fixings`. A conflicting fixing fails the node. Returns a `contract`.
inline xgraph::node_id add_residual(xgraph::xgraph_builder& builder,
    const std::string&                                      name,
    const contract&                                         trade,
    xgraph::node_id                                         history,
    day                                                     through)
{
    const auto node = builder.add_node(name,
        xgraph::call([trade = trade, through](const fixings& values)
            { return advance_strict(trade, through, values).remaining_; }));
    builder.depends_on(node, history);
    return node;
}

/// Values the `contract` of one node under the `model_ptr` of another. Returns a
/// `pricing::pricing_result`. A planner whose provider uses a kernel cache keeps
/// its compiled code when only the model changes.
inline xgraph::node_id add_price(xgraph::xgraph_builder& builder,
    const std::string&                                   name,
    std::shared_ptr<const pricing::planner>              planner,
    xgraph::node_id                                      trade,
    xgraph::node_id                                      model,
    const pricing::pricing_options&                      options = {})
{
    const auto node = builder.add_node(name,
        xgraph::call(
            [planner = std::move(planner), options = options](
                const contract& current, const model_ptr& market)
            {
                if (!market)
                {
                    throw diagnostic("the model node gave no model");
                }
                return planner->price(current, *market, options);
            }));
    builder.depends_on(node, trade).depends_on(node, model);
    return node;
}

/// An input node holding one contract; set it with set_input().
inline xgraph::node_id add_trade(xgraph::xgraph_builder& builder, const std::string& name)
{
    return builder.add_input(name);
}

/// The sum of the values in one currency of several price nodes. Returns double.
inline xgraph::node_id add_total(xgraph::xgraph_builder& builder,
    const std::string&                                   name,
    const std::string&                                   currency,
    const std::vector<xgraph::node_id>&                  prices)
{
    const auto node = builder.add_node(name,
        [currency = currency](const xgraph::node_inputs& inputs) -> std::any
        {
            double total = 0;
            for (std::size_t i = 0; i < inputs.size(); ++i)
            {
                const auto& values = inputs.get<pricing::pricing_result>(i).values_;
                if (const auto found = values.find(currency); found != values.end())
                {
                    total += found->second;
                }
            }
            return total;
        });
    for (const auto price : prices)
    {
        builder.depends_on(node, price);
    }
    return node;
}
}  // namespace xscript::graph
