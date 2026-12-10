#pragma once

#include <compare>
#include <cstdint>

namespace spool
{
    // 64.64 fixed point for the time map and every position (DESIGN 6.4.1, 7.5): value = i + f / 2^64.
    //
    // Sums are exact 128-bit integer sums, so a map that adds fromDouble(rho) once per sample reaches
    // the same position whatever the block partition, and its results never depend on rounding
    // history. Everything here is allocation-free and safe on the audio thread.
    struct Fix
    {
        std::int64_t i = 0;   // the integer part, floor(value)
        std::uint64_t f = 0;  // the fraction, in units of 2^-64

        // Members compare in order, i (signed) then f (unsigned), which is the order of the values.
        friend constexpr bool operator==(const Fix&, const Fix&) = default;
        friend constexpr std::strong_ordering operator<=>(const Fix&, const Fix&) = default;
    };

    // ceilSnap's tolerance: 2^44 units of 2^-64, which is 2^-20 of a sample (about a millionth).
    inline constexpr std::uint64_t kCeilSnapEps = std::uint64_t{1} << 44;

    // The value floor(x * 2^64) / 2^64, exactly: i = floor(x), and the fraction truncated to 64 bits.
    // A tiny negative x gives { -1, 2^64 - 1 }, the clamp of 6.4.1, and never an undefined conversion.
    // Outside [-2^63, 2^63) the result saturates to { INT64_MIN, 0 } or { INT64_MAX, 2^64 - 1 };
    // NaN gives { 0, 0 }.
    [[nodiscard]] Fix fromDouble(double x) noexcept;

    // The nearest double to a, within one rounding of each part. For rates and differences (the
    // reader's rate between two map entries); positions are never accumulated in double.
    [[nodiscard]] double toDouble(Fix a) noexcept;

    [[nodiscard]] constexpr Fix fromInt(std::int64_t n) noexcept
    {
        return {n, 0};
    }

    // a + b: a 128-bit add with carry. It wraps modulo 2^128 like two's complement, which no real
    // position comes near (2^63 samples is six million years at 48 kHz).
    [[nodiscard]] constexpr Fix add(Fix a, Fix b) noexcept
    {
        const std::uint64_t f = a.f + b.f;
        const std::uint64_t carry = f < a.f ? 1u : 0u;
        // Unsigned arithmetic, so an overflow wraps instead of being undefined; the conversion back
        // to int64 is modular in C++20.
        const std::uint64_t i = static_cast<std::uint64_t>(a.i) + static_cast<std::uint64_t>(b.i) + carry;
        return {static_cast<std::int64_t>(i), f};
    }

    // a - b: a 128-bit subtract with borrow, wrapping like add.
    [[nodiscard]] constexpr Fix sub(Fix a, Fix b) noexcept
    {
        const std::uint64_t f = a.f - b.f;
        const std::uint64_t borrow = a.f < b.f ? 1u : 0u;
        const std::uint64_t i = static_cast<std::uint64_t>(a.i) - static_cast<std::uint64_t>(b.i) - borrow;
        return {static_cast<std::int64_t>(i), f};
    }

    // The next whole sample at or above a, except that a value at most kCeilSnapEps above an
    // integer counts as that integer: a.i + (a.f > EPS ? 1 : 0) (6.4.1). Without the snap, a map
    // that lands exactly on an integer in exact arithmetic would fall on either side of it by
    // rounding luck.
    [[nodiscard]] constexpr std::int64_t ceilSnap(Fix a) noexcept
    {
        const std::uint64_t up = a.f > kCeilSnapEps ? 1u : 0u;
        return static_cast<std::int64_t>(static_cast<std::uint64_t>(a.i) + up);
    }
}
