// SPDX-FileCopyrightText: Copyright (c) 2026 XSigma

#pragma once

#include "xscript/xscript.h"

#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>

namespace xscript::testing
{
inline void require(bool ok, const std::string& reason)
{
    if (!ok)
    {
        throw std::runtime_error(reason);
    }
}

/// The action must throw a diagnostic whose message contains `expected`.
template <class Action> void rejects(Action action, std::string_view expected)
{
    try
    {
        action();
    }
    catch (const diagnostic& e)
    {
        require(std::string_view(e.what()).find(expected) != std::string_view::npos,
            "unexpected error: " + std::string(e.what()));
        return;
    }
    throw std::runtime_error("expected diagnostic: " + std::string(expected));
}

/// A template over parties a, b and index x, bound to A, B and X by booking_terms().
inline script snippet(const std::string& body)
{
    return parse("language 1 trade Test(a: Party,b: Party,x: Index){\n" + body + "}", "test.trade");
}

inline terms booking_terms()
{
    return {{"a", "A"}, {"b", "B"}, {"x", "X"}};
}

inline day on(std::string_view text)
{
    return parse_date(text);
}
}  // namespace xscript::testing
