#include "spool_core/Fix.h"

#include <bit>
#include <cmath>
#include <limits>

namespace spool
{
    // DESIGN 6.4.1 writes fromDouble as i = floor(x), f = min((x - i) * 2^64, 2^64 - 1) truncated. That
    // is exact for x >= 0, which covers every rate the time map adds. For a negative x the subtraction
    // x - i can round in double (at x = -0.1 it rounds up by 512 units of 2^-64), so this takes the
    // exact truncation from the bits of x instead. It agrees with the design's clamp: a tiny negative x
    // gives { -1, 2^64 - 1 }.
    Fix fromDouble(double x) noexcept
    {
        constexpr double two63 = 9223372036854775808.0;  // 2^63
        if (std::isnan(x))
            return {};
        if (x >= two63)
            return {std::numeric_limits<std::int64_t>::max(), ~std::uint64_t{0}};
        if (x < -two63)
            return {std::numeric_limits<std::int64_t>::min(), 0};

        // |x| = mantissa * 2^exponent exactly (53-bit mantissa; 52 bits or fewer for subnormals).
        const auto bits = std::bit_cast<std::uint64_t>(x);
        const bool negative = (bits >> 63) != 0;
        const int biased = static_cast<int>((bits >> 52) & 0x7FF);
        std::uint64_t mantissa = bits & ((std::uint64_t{1} << 52) - 1);
        int exponent = -1074;
        if (biased != 0)
        {
            mantissa |= std::uint64_t{1} << 52;
            exponent = biased - 1075;
        }

        // |x| * 2^64 as a 128-bit integer hi:lo, truncated. `cut` says whether non-zero bits fell off.
        // shift <= 75, because |x| <= 2^63 here.
        const int shift = exponent + 64;
        std::uint64_t hi = 0;
        std::uint64_t lo = 0;
        bool cut = false;
        if (shift >= 64)
        {
            hi = mantissa << (shift - 64);
        }
        else if (shift > 0)
        {
            hi = mantissa >> (64 - shift);
            lo = mantissa << shift;
        }
        else if (shift == 0)
        {
            lo = mantissa;
        }
        else if (shift > -64)
        {
            lo = mantissa >> -shift;
            cut = (mantissa & ((std::uint64_t{1} << -shift) - 1)) != 0;
        }
        else
        {
            cut = mantissa != 0;
        }

        if (! negative)
            return {static_cast<std::int64_t>(hi), lo};

        // floor(-m) is minus the truncated m, and one less again when bits were cut: the two's
        // complement ~v + 1, without the + 1 when cut. A tiny negative x therefore gives
        // { -1, 2^64 - 1 }, the clamp of 6.4.1.
        std::uint64_t negLo = ~lo;
        std::uint64_t negHi = ~hi;
        if (! cut)
        {
            ++negLo;
            if (negLo == 0)
                ++negHi;
        }
        return {static_cast<std::int64_t>(negHi), negLo};
    }

    double toDouble(Fix a) noexcept
    {
        return static_cast<double>(a.i) + static_cast<double>(a.f) * 0x1p-64;
    }
}
