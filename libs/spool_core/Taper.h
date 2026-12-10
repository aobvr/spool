#pragma once

#include <cmath>

// The speed taper of the `amount` parameter (DESIGN 6.14, rev-pu PU11). Plain values stay in cents over
// the fixed range -2400 .. +2400 that hosts need; the normalised value x in [0, 1] maps through
//
//     cents = 2400 * sinh(k * (2x - 1)) / sinh(k),   k = 5.3
//
// so +/-6, 8, 10 and 16 % fill 41, 46, 51 and 59 % of an automation lane, a 7-bit controller step near
// the centre is 2.0 c, and the ends still reach +/-2400 c. The window's own fader stays linear in percent.
//
// Pure arithmetic: allocation-free, noexcept, safe on the audio thread.

namespace spool::taper
{
    inline constexpr double kK = 5.3;
    inline constexpr double kRangeCents = 2400.0;

    // Plain cents from the normalised value. x is clamped to [0, 1]; NaN gives the centre, 0 c.
    [[nodiscard]] inline double centsFromNormalised(double x) noexcept
    {
        if (std::isnan(x))
            return 0.0;
        if (x <= 0.0)
            return -kRangeCents;
        if (x >= 1.0)
            return kRangeCents;
        return kRangeCents * (std::sinh(kK * (2.0 * x - 1.0)) / std::sinh(kK));
    }

    // The inverse: x = (asinh(cents * sinh(k) / 2400) / k + 1) / 2. cents is clamped to -2400 .. +2400;
    // NaN gives the centre, 0.5.
    [[nodiscard]] inline double normalisedFromCents(double cents) noexcept
    {
        if (std::isnan(cents))
            return 0.5;
        if (cents <= -kRangeCents)
            return 0.0;
        if (cents >= kRangeCents)
            return 1.0;
        const double x = (std::asinh(cents / kRangeCents * std::sinh(kK)) / kK + 1.0) * 0.5;
        return x < 0.0 ? 0.0 : (x > 1.0 ? 1.0 : x);
    }
}
