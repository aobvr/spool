#pragma once

// Test helpers for the units and key tests (T1.04): compare a value with a figure printed in the design,
// at the precision it is printed with, and compare doubles with a relative tolerance.

#include <algorithm>
#include <cmath>
#include <format>
#include <string>

namespace spool::test
{
    // value rounded to `decimals` places the way DESIGN's tables print it: "+7.1429", "-119.44", and
    // no sign on zero or when `withSign` is false ("0.933333").
    inline std::string decimalText(double value, int decimals, bool withSign = true)
    {
        std::string text = std::format("{:.{}f}", value, decimals);
        if (withSign && value > 0.0)
            text.insert(text.begin(), '+');
        return text;
    }

    // |a - b| <= tolerance * max(1, |b|): relative for large values, absolute below 1.
    inline bool closeTo(double a, double b, double tolerance = 1e-12)
    {
        return std::abs(a - b) <= tolerance * std::max(1.0, std::abs(b));
    }
}
