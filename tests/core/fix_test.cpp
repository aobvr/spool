// DESIGN 13.3 "Fix, ceilSnap, fromDouble": exact against big-integer references, partition-independent
// sums, and the clamp for tiny negative inputs (6.4.1). The literals were computed with exact
// rational arithmetic (Python fractions), not with this code.

#include "spool_core/Fix.h"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cmath>
#include <cstdint>
#include <format>
#include <limits>
#include <random>
#include <string>
#include <vector>

namespace Catch
{
    template <>
    struct StringMaker<spool::Fix>
    {
        static std::string convert(const spool::Fix& v)
        {
            return std::format("{{i={}, f={}}}", v.i, v.f);
        }
    };
}

namespace
{
    using spool::Fix;

    constexpr std::uint64_t kAllOnes = ~std::uint64_t{0};
    constexpr std::uint64_t kHalf = std::uint64_t{1} << 63;

    // A 256-bit two's-complement integer with just the arithmetic an exact reference needs.
    struct Big
    {
        std::array<std::uint64_t, 4> w{};  // little-endian 64-bit limbs

        static Big fromInt64(std::int64_t v)
        {
            const std::uint64_t ext = v < 0 ? kAllOnes : 0;
            Big b;
            b.w = {static_cast<std::uint64_t>(v), ext, ext, ext};
            return b;
        }

        bool negative() const
        {
            return (w[3] >> 63) != 0;
        }

        friend Big operator+(const Big& a, const Big& b)
        {
            Big r;
            std::uint64_t carry = 0;
            for (int k = 0; k < 4; ++k)
            {
                const std::uint64_t s = a.w[k] + b.w[k];
                const std::uint64_t c1 = s < a.w[k] ? 1 : 0;
                r.w[k] = s + carry;
                const std::uint64_t c2 = r.w[k] < s ? 1 : 0;
                carry = c1 | c2;
            }
            return r;
        }

        Big negated() const
        {
            Big r;
            for (int k = 0; k < 4; ++k)
                r.w[k] = ~w[k];
            return r + fromInt64(1);
        }

        friend Big operator-(const Big& a, const Big& b)
        {
            return a + b.negated();
        }

        Big shiftedLeft(int s) const
        {
            Big r;
            const int limbs = s / 64;
            const int bits = s % 64;
            for (int k = 3; k >= 0; --k)
            {
                const int src = k - limbs;
                if (src < 0)
                    continue;
                std::uint64_t v = w[static_cast<std::size_t>(src)] << bits;
                if (bits != 0 && src >= 1)
                    v |= w[static_cast<std::size_t>(src - 1)] >> (64 - bits);
                r.w[static_cast<std::size_t>(k)] = v;
            }
            return r;
        }

        // Arithmetic shift right: division by 2^s rounded toward minus infinity.
        Big shiftedRightFloor(int s) const
        {
            const std::uint64_t fill = negative() ? kAllOnes : 0;
            Big r;
            const int limbs = s / 64;
            const int bits = s % 64;
            for (int k = 0; k < 4; ++k)
            {
                const int src = k + limbs;
                const std::uint64_t lo = src < 4 ? w[static_cast<std::size_t>(src)] : fill;
                const std::uint64_t hi = src + 1 < 4 ? w[static_cast<std::size_t>(src + 1)] : fill;
                r.w[static_cast<std::size_t>(k)] = bits == 0 ? lo : (lo >> bits) | (hi << (64 - bits));
            }
            return r;
        }
    };

    // floor(x * 2^64) for a finite double, exactly. Built from frexp and ldexp, independently of the
    // code under test.
    Big referenceFixed(double x)
    {
        if (x == 0.0)
            return {};
        int e = 0;
        const double m = std::frexp(x, &e);                               // x = m * 2^e, 0.5 <= |m| < 1
        const auto mant = static_cast<std::int64_t>(std::ldexp(m, 53));  // exact, |mant| < 2^53
        const int shift = e + 11;                                         // x * 2^64 = mant * 2^(e - 53 + 64)
        const Big b = Big::fromInt64(mant);
        return shift >= 0 ? b.shiftedLeft(shift) : b.shiftedRightFloor(-shift);
    }

    // The Fix holding the same value as b; b must fit in 128 bits.
    Fix toFix(const Big& b)
    {
        const std::uint64_t ext = (b.w[1] >> 63) != 0 ? kAllOnes : 0;
        REQUIRE(b.w[2] == ext);
        REQUIRE(b.w[3] == ext);
        return Fix{static_cast<std::int64_t>(b.w[1]), b.w[0]};
    }

    // A random double with a random sign, a uniform 52-bit mantissa and an exponent in [lo, hi].
    double randomDouble(std::mt19937_64& rng, int lo, int hi)
    {
        std::uniform_int_distribution<int> exponent(lo, hi);
        const double mantissa = 1.0 + std::ldexp(static_cast<double>(rng() >> 12), -52);
        const double magnitude = std::ldexp(mantissa, exponent(rng));
        return (rng() & 1) != 0 ? -magnitude : magnitude;
    }
}

TEST_CASE("Fix: fromDouble gives the exact 64.64 value of hand-checked inputs", "[fix]")
{
    struct Case
    {
        double x;
        std::int64_t i;
        std::uint64_t f;
    };
    const Case cases[] = {
        {0.0, 0, 0},
        {1.0, 1, 0},
        {0.5, 0, kHalf},
        {1.5, 1, kHalf},
        {-0.5, -1, kHalf},
        {-1.0, -1, 0},
        {-1.5, -2, kHalf},
        {0.1, 0, 1844674407370955264ull},
        {14.0 / 15.0, 0, 17216961135462248448ull},
        {15.0 / 14.0, 1, 1317624576693538816ull},
        {1.12, 1, 2213609288845148160ull},
        {-1.0714285714285714, -2, 17129119497016012800ull},
        {30000000000.25, 30000000000, 4611686018427387904ull},
        {-123456.789, -123457, 3892262999473258496ull},
        // A negative input whose x - floor(x) is not a double: the exact truncation. Evaluating
        // (x - i) * 2^64 in double, as 6.4.1 writes it, would round up to ...596864.
        {-0.1, -1, 16602069666338596352ull},
    };
    for (const Case& c : cases)
    {
        CAPTURE(c.x);
        CHECK(spool::fromDouble(c.x) == Fix{c.i, c.f});
    }
}

TEST_CASE("Fix: fromDouble clamps a tiny negative input to the largest fraction below zero", "[fix]")
{
    // (x - floor(x)) * 2^64 rounds to 2^64 for these, whose conversion to uint64 is undefined [rev-dsp F21].
    const double tiny[] = {-1e-20, -1e-300, -std::numeric_limits<double>::denorm_min(), -0x1p-64, -0x1p-65};
    for (const double x : tiny)
    {
        CAPTURE(x);
        CHECK(spool::fromDouble(x) == Fix{-1, kAllOnes});
    }
    CHECK(spool::fromDouble(-0.0) == Fix{0, 0});
    // Just above the clamp range the fraction is exact again: -2^-60 is 16 units of 2^-64 below zero.
    CHECK(spool::fromDouble(-0x1p-60) == Fix{-1, kAllOnes - 15});
}

TEST_CASE("Fix: fromDouble is exact against a big-integer reference for random doubles", "[fix]")
{
    std::vector<double> inputs = {
        0x1p62, 0x1.fffffffffffffp62, -0x1p63, std::nextafter(0x1p63, 0.0), 1e-310, -1e-310, 3.0, -3.0,
        std::nextafter(3.0, 4.0), std::nextafter(3.0, 2.0), std::nextafter(-3.0, -4.0), std::nextafter(-3.0, 0.0),
        std::nextafter(0.0, 1.0), std::nextafter(0.0, -1.0), 0x1p-64, 0x1p-65, 0x1.8p-64, -0x1.8p-64};
    std::mt19937_64 rng(0x5B001F1Cu);
    for (int n = 0; n < 200000; ++n)
        inputs.push_back(randomDouble(rng, -90, 61));
    for (int n = 0; n < 20000; ++n)  // near whole samples, where the snap and the floor matter
        inputs.push_back(std::round(randomDouble(rng, 0, 40)) + randomDouble(rng, -70, -30));

    int mismatches = 0;
    for (const double x : inputs)
    {
        const Fix got = spool::fromDouble(x);
        const Fix want = toFix(referenceFixed(x));
        if (got != want && ++mismatches <= 5)
        {
            CAPTURE(x, got, want);
            CHECK(got == want);
        }
    }
    CHECK(mismatches == 0);
}

TEST_CASE("Fix: fromDouble saturates outside the int64 range and maps NaN to zero", "[fix]")
{
    constexpr double inf = std::numeric_limits<double>::infinity();
    const Fix top{std::numeric_limits<std::int64_t>::max(), kAllOnes};
    const Fix bottom{std::numeric_limits<std::int64_t>::min(), 0};

    CHECK(spool::fromDouble(0x1p63) == top);
    CHECK(spool::fromDouble(1e300) == top);
    CHECK(spool::fromDouble(inf) == top);
    CHECK(spool::fromDouble(-0x1p63) == bottom);  // representable: exact
    CHECK(spool::fromDouble(std::nextafter(-0x1p63, -inf)) == bottom);
    CHECK(spool::fromDouble(-1e300) == bottom);
    CHECK(spool::fromDouble(-inf) == bottom);
    CHECK(spool::fromDouble(std::numeric_limits<double>::quiet_NaN()) == Fix{0, 0});
    CHECK(spool::fromDouble(std::nextafter(0x1p63, 0.0)) == Fix{9223372036854774784, 0});  // 2^63 - 1024
}

TEST_CASE("Fix: add carries the fraction into the integer part", "[fix]")
{
    CHECK(spool::add(Fix{0, kHalf}, Fix{0, kHalf}) == Fix{1, 0});
    CHECK(spool::add(Fix{-1, kAllOnes}, Fix{0, 1}) == Fix{0, 0});
    CHECK(spool::add(Fix{2, 5}, Fix{-3, 7}) == Fix{-1, 12});
    CHECK(spool::add(Fix{7, kAllOnes}, Fix{7, kAllOnes}) == Fix{15, kAllOnes - 1});
    CHECK(spool::add(Fix{-2, kHalf}, Fix{1, kHalf}) == Fix{0, 0});
    CHECK(spool::add(spool::fromDouble(0.75), spool::fromDouble(-0.5)) == Fix{0, std::uint64_t{1} << 62});
}

TEST_CASE("Fix: sums equal big-integer references for random partitions", "[fix]")
{
    std::mt19937_64 rng(0xC0FFEEu);
    std::uniform_real_distribution<double> rate(0.25, 4.0);
    std::uniform_int_distribution<int> blockSize(1, 2048);

    for (const bool mixedSigns : {false, true})
    {
        std::vector<double> xs(100000);
        for (double& x : xs)
            x = mixedSigns ? randomDouble(rng, -40, 8) : rate(rng);

        Big reference;
        for (const double x : xs)
            reference = reference + referenceFixed(x);

        Fix perSample;  // as the time map runs: one add per sample
        for (const double x : xs)
            perSample = spool::add(perSample, spool::fromDouble(x));

        for (int trial = 0; trial < 3; ++trial)
        {
            Fix partitioned;  // block sums from zero, added together afterwards
            for (std::size_t start = 0; start < xs.size();)
            {
                const std::size_t end = std::min(xs.size(), start + static_cast<std::size_t>(blockSize(rng)));
                Fix block;
                for (std::size_t k = start; k < end; ++k)
                    block = spool::add(block, spool::fromDouble(xs[k]));
                partitioned = spool::add(partitioned, block);
                start = end;
            }
            CHECK(partitioned == perSample);
        }

        Fix reversed;
        for (auto it = xs.rbegin(); it != xs.rend(); ++it)
            reversed = spool::add(reversed, spool::fromDouble(*it));

        CAPTURE(mixedSigns);
        CHECK(perSample == toFix(reference));
        CHECK(reversed == perSample);
    }
}

TEST_CASE("Fix: sub undoes add and matches the reference difference", "[fix]")
{
    std::mt19937_64 rng(0xD1FFu);
    for (int n = 0; n < 20000; ++n)
    {
        const double x = randomDouble(rng, -30, 40);
        const double y = randomDouble(rng, -30, 40);
        const Fix a = spool::fromDouble(x);
        const Fix b = spool::fromDouble(y);
        const Fix difference = spool::sub(a, b);
        if (difference != toFix(referenceFixed(x) - referenceFixed(y)) || spool::sub(spool::add(a, b), b) != a)
        {
            CAPTURE(x, y, a, b, difference);
            FAIL("sub disagrees with the reference");
        }
    }
    CHECK(spool::sub(Fix{0, 0}, Fix{0, 1}) == Fix{-1, kAllOnes});
    CHECK(spool::sub(Fix{3, 0}, Fix{1, kHalf}) == Fix{1, kHalf});
}

TEST_CASE("Fix: ceilSnap counts a value within 2^-20 of a sample above an integer as that integer", "[fix]")
{
    constexpr std::uint64_t eps = std::uint64_t{1} << 44;
    CHECK(spool::ceilSnap(Fix{5, 0}) == 5);
    CHECK(spool::ceilSnap(Fix{5, 1}) == 5);
    CHECK(spool::ceilSnap(Fix{5, eps}) == 5);
    CHECK(spool::ceilSnap(Fix{5, eps + 1}) == 6);
    CHECK(spool::ceilSnap(Fix{5, kHalf}) == 6);
    CHECK(spool::ceilSnap(Fix{5, kAllOnes}) == 6);
    CHECK(spool::ceilSnap(Fix{-3, 0}) == -3);
    CHECK(spool::ceilSnap(Fix{-3, eps}) == -3);
    CHECK(spool::ceilSnap(Fix{-3, eps + 1}) == -2);
    CHECK(spool::ceilSnap(spool::fromDouble(-0.5)) == 0);
    CHECK(spool::ceilSnap(spool::fromDouble(-1e-20)) == 0);
}

TEST_CASE("Fix: ceilSnap lands the exact rational sample count of a per-sample map", "[fix]")
{
    // N samples at the double nearest num / den, where N * num / den is a whole number. "sum" is the
    // exact 64.64 total; where it lies a hair above the integer, a plain ceiling would be one too many.
    struct Case
    {
        double rho;
        std::int64_t samples;
        std::int64_t exact;
        Fix sum;
    };
    const Case cases[] = {
        {14.0 / 15.0, 4800, 4480, Fix{4480, 1310720}},        // a 16th note at 150 -> 140, 48 kHz (6.4.1)
        {28.0 / 25.0, 120000, 134400, Fix{134400, 235929600}},
        {14.0 / 15.0, 8640000, 8064000, Fix{8064000, 2359296000}},  // 3:00 at 48 kHz
        {160.0 / 147.0, 441000, 480000, Fix{480000, 798720000}},
        {15.0 / 14.0, 4480, 4800, Fix{4799, 18446744073706930176ull}},  // just below: lands either way
        {15.0 / 14.0, 8400000, 9000000, Fix{8999999, 18446744068794351616ull}},
        {147.0 / 160.0, 480000, 441000, Fix{440999, 18446744073316335616ull}},
        {1.2, 48000, 57600, Fix{57599, 18446744073670230016ull}},
        {0.25, 4000, 1000, Fix{1000, 0}},
        {4.0, 1000, 4000, Fix{4000, 0}},
    };
    for (const Case& c : cases)
    {
        const Fix step = spool::fromDouble(c.rho);
        Fix q;
        for (std::int64_t n = 0; n < c.samples; ++n)
            q = spool::add(q, step);
        CAPTURE(c.rho, c.samples);
        CHECK(q == c.sum);
        CHECK(spool::ceilSnap(q) == c.exact);
    }
}

TEST_CASE("Fix: toDouble returns the value of a Fix", "[fix]")
{
    CHECK(spool::toDouble(Fix{1, kHalf}) == 1.5);
    CHECK(spool::toDouble(Fix{-1, kHalf}) == -0.5);
    CHECK(spool::toDouble(Fix{-2, 0}) == -2.0);
    CHECK(spool::toDouble(Fix{0, 1}) == 0x1p-64);
    CHECK(spool::toDouble(Fix{0, std::uint64_t{1} << 62}) == 0.25);
    CHECK(spool::toDouble(spool::fromDouble(15.0 / 14.0)) == 15.0 / 14.0);
    CHECK(spool::toDouble(spool::fromDouble(-123456.789)) == -123456.789);
    CHECK(spool::toDouble(spool::sub(spool::fromDouble(1.2), spool::fromDouble(0.95))) == 1.2 - 0.95);
    CHECK(spool::toDouble(spool::fromInt(-7)) == -7.0);
}
