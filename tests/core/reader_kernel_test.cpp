// Reader tests, part 1 (T1.05): the coefficient tables and the geometry of the reader of DESIGN 7.1. The
// two tables (512 points per zero crossing for the live kernel, 4000 for the print kernel), the cutoff
// scale, the half width and the taps used, the samples one read may touch, the reads through either table
// against the table formula, the bit-exact unity path, the stereo channels, and the two inner loops meeting
// without a step.

#include "decimal_text.h"
#include "reader_test_support.h"

#include "spool_core/Fix.h"
#include "spool_core/SincReader.h"
#include "spool_core/SincTable.h"
#include "spool_testaudio/Filters.h"
#include "spool_testaudio/Signals.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numbers>
#include <stdexcept>
#include <vector>

using namespace spool;
using namespace spool::test::reader;

namespace
{
    // g(u) = sinc(u) kaiser(u / Z) with beta = 0.1102 (A - 8.7), from spool_testaudio's Bessel function:
    // an implementation independent of the table's own.
    double referencePrototype(double u, int zeroCrossings, double attenuationDb)
    {
        const double beta = 0.1102 * (attenuationDb - 8.7);
        const double v = u / zeroCrossings;
        if (v >= 1.0)
            return 0.0;
        const double sinc = u == 0.0 ? 1.0 : std::sin(std::numbers::pi * u) / (std::numbers::pi * u);
        return sinc * testaudio::besselI0(beta * std::sqrt(1.0 - v * v)) / testaudio::besselI0(beta);
    }

    std::uint32_t bitsOf(float x)
    {
        return std::bit_cast<std::uint32_t>(x);
    }

    // Uniform random floats in [-1, 1) from spool_testaudio's generator.
    std::vector<float> randomFloats(std::size_t count, std::uint64_t seed)
    {
        std::vector<float> x(count);
        std::uint64_t state = seed;
        for (auto& v : x)
            v = static_cast<float>(2.0 * testaudio::nextUniform(state) - 1.0);
        return x;
    }

    constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
}

TEST_CASE("SincTable: the live and print kernels of 7.1", "[reader][table]")
{
    const SincTable& live = SincTable::live();
    const SincTable& print = SincTable::print();

    CHECK(live.zeroCrossings() == 32);
    CHECK(live.taps() == 64);
    CHECK(live.attenuationDb() == 100.0);
    CHECK(std::abs(live.beta() - 0.1102 * (100.0 - 8.7)) < 1e-12);
    CHECK(test::decimalText(live.beta(), 2, false) == "10.06");

    CHECK(print.zeroCrossings() == 64);
    CHECK(print.taps() == 128);
    CHECK(print.attenuationDb() == 120.0);
    CHECK(std::abs(print.beta() - 0.1102 * (120.0 - 8.7)) < 1e-12);
    CHECK(test::decimalText(print.beta(), 2, false) == "12.27");

    // The live kernel at 512 points per zero crossing, the print kernel at 4000 (its own, finer table).
    CHECK(live.pointsPerZeroCrossing() == SincTable::kLivePointsPerZeroCrossing);
    CHECK(print.pointsPerZeroCrossing() == SincTable::kPrintPointsPerZeroCrossing);

    // Built once and shared.
    CHECK(&SincTable::live() == &live);
    CHECK(&SincTable::print() == &print);
}

TEST_CASE("SincTable: the live table has 512 points per zero crossing and the print table 4000", "[reader][table]")
{
    CHECK(SincTable::kLivePointsPerZeroCrossing == 512);
    CHECK(SincTable::kPrintPointsPerZeroCrossing == 4000);
    // Z * P entries for u in [0, Z), then g(Z) = 0 and one guard zero for the last interpolation: 16,384 floats
    // (64 KiB) for the live kernel, 256,000 (about 1 MB) for the print kernel.
    CHECK(SincTable::live().size() == 32 * 512 + 2);
    CHECK(SincTable::print().size() == 64 * 4000 + 2);
    CHECK(SincTable::live().size() * sizeof(float) == 65544);
    CHECK(SincTable::print().size() * sizeof(float) == 1024008);
}

TEST_CASE("SincTable: a table has one of the two resolutions the reader has loops for", "[reader][table]")
{
    // Any kernel width at either resolution; nothing else, because the reader's inner loops exist only for these.
    CHECK(SincTable(32, 100.0, 4000).size() == 32 * 4000 + 2);
    CHECK(SincTable(64, 120.0, 512).size() == 64 * 512 + 2);
    CHECK(SincTable(8, 60.0).pointsPerZeroCrossing() == 512);
    for (const int points : {0, -512, 256, 1024, 2048, 3999, 4096, 8192})
    {
        CAPTURE(points);
        CHECK_THROWS_AS(SincTable(32, 100.0, points), std::invalid_argument);
    }
    CHECK_THROWS_AS(SincTable(0, 100.0, 4000), std::invalid_argument);
    CHECK_THROWS_AS(SincTable(65, 120.0, 4000), std::invalid_argument);
    CHECK_THROWS_AS(SincTable(64, 0.0, 4000), std::invalid_argument);
}

TEST_CASE("SincTable: every entry is the Kaiser-windowed sinc to float precision", "[reader][table]")
{
    for (const SincTable* table : {&SincTable::live(), &SincTable::print()})
    {
        const int zeroCrossings = table->zeroCrossings();
        const int points = table->pointsPerZeroCrossing();
        const float* g = table->data();
        CAPTURE(zeroCrossings, points);

        // The kernel is exactly 1 at the centre and exactly 0 at every other whole u, so a whole position at
        // the native cutoff is a unit impulse.
        CHECK(g[0] == 1.0f);
        int nonZeroCrossings = 0;
        for (int m = 1; m <= zeroCrossings; ++m)
            nonZeroCrossings += g[m * points] == 0.0f ? 0 : 1;
        CHECK(nonZeroCrossings == 0);
        CHECK(g[zeroCrossings * points + 1] == 0.0f);

        int wrong = 0;
        double worstRelative = 0.0;
        for (int j = 0; j <= zeroCrossings * points; ++j)
        {
            const double reference = referencePrototype(static_cast<double>(j) / points, zeroCrossings,
                                                        table->attenuationDb());
            const double error = std::abs(static_cast<double>(g[j]) - reference);
            // Float rounding is at most 2^-24 of the value.
            if (error > 6.0e-8 * std::abs(reference) + 1e-15)
                ++wrong;
            if (std::abs(reference) > 1e-12)
                worstRelative = std::max(worstRelative, error / std::abs(reference));
        }
        CAPTURE(worstRelative);
        CHECK(wrong == 0);
    }
}

TEST_CASE("SincReader: the slow-down cutoff scale of 7.1", "[reader]")
{
    // s = 1 for rate >= 0.9; linear from 1 down to 0.95 between 0.9 and 0.8; 0.95 below 0.8.
    CHECK(SincReader::cutoffScale(4.0) == 1.0);
    CHECK(SincReader::cutoffScale(1.0) == 1.0);
    CHECK(SincReader::cutoffScale(0.9) == 1.0);
    CHECK(test::closeTo(SincReader::cutoffScale(0.875), 0.9875, 1e-15));
    CHECK(test::closeTo(SincReader::cutoffScale(0.85), 0.975, 1e-15));
    CHECK(test::closeTo(SincReader::cutoffScale(0.825), 0.9625, 1e-15));
    CHECK(SincReader::cutoffScale(0.8) == 0.95);
    CHECK(SincReader::cutoffScale(0.5) == 0.95);
    CHECK(SincReader::cutoffScale(0.0) == 0.95);

    // Continuous at both corners.
    CHECK(std::abs(SincReader::cutoffScale(std::nextafter(0.9, 0.0)) - 1.0) < 1e-15);
    CHECK(std::abs(SincReader::cutoffScale(std::nextafter(0.8, 1.0)) - 0.95) < 1e-15);

    // fc = min(1, 1 / rate) * s.
    CHECK(SincReader::cutoff(1.0) == 1.0);
    CHECK(SincReader::cutoff(0.95) == 1.0);
    CHECK(test::closeTo(SincReader::cutoff(150.0 / 140.0), 140.0 / 150.0, 1e-15));
    CHECK(test::closeTo(SincReader::cutoff(1.12), 1.0 / 1.12, 1e-15));
    CHECK(test::closeTo(SincReader::cutoff(2.0), 0.5, 1e-15));
    CHECK(test::closeTo(SincReader::cutoff(0.85), 0.975, 1e-15));
    CHECK(SincReader::cutoff(0.5) == 0.95);
}

TEST_CASE("SincReader: taps used are 64 at unity 67 below 0.8 69 at 150/140 72 at 1.12 128 at 2x and 256 at 4x", "[reader]")
{
    const SincReader live(SincTable::live());
    const SincReader print(SincTable::print());

    // 2W = 2Z max(1, rate) / s (7.1, "Taps actually used").
    CHECK(live.halfWidth(1.0) == 32.0);
    CHECK(std::lround(live.taps(1.0)) == 64);
    CHECK(std::lround(live.taps(0.75)) == 67);
    CHECK(std::lround(live.taps(150.0 / 140.0)) == 69);
    CHECK(std::lround(live.taps(1.12)) == 72);
    CHECK(live.taps(2.0) == 128.0);
    CHECK(live.taps(4.0) == 256.0);
    CHECK(test::closeTo(live.halfWidth(0.75), 32.0 / 0.95, 1e-15));
    CHECK(test::closeTo(live.halfWidth(0.85), 32.0 / 0.975, 1e-15));
    CHECK(live.halfWidth(1.12) == 32.0 * 1.12);

    // Print: twice that.
    for (const double rate : {0.0, 0.5, 0.75, 0.85, 0.9, 1.0, 150.0 / 140.0, 1.12, 2.0, 4.0})
    {
        CAPTURE(rate);
        CHECK(print.taps(rate) == 2.0 * live.taps(rate));
    }
    CHECK(print.halfWidth(1.0) == 64.0);
}

TEST_CASE("SincReader: the stretch stops at 4x and negative or NaN rates are read by their magnitude", "[reader]")
{
    const SincReader live(SincTable::live());
    CHECK(live.halfWidth(6.0) == live.halfWidth(4.0));
    CHECK(live.halfWidth(std::numeric_limits<double>::infinity()) == 128.0);
    CHECK(live.maxHalfWidth() == 128.0);
    CHECK(SincReader(SincTable::print()).maxHalfWidth() == 256.0);
    CHECK(live.halfWidth(-1.3) == live.halfWidth(1.3));
    CHECK(live.halfWidth(-0.5) == live.halfWidth(0.5));
    CHECK(live.halfWidth(kNaN) == live.halfWidth(1.0));

    // The rate only sets the cutoff; the position says where to read. So a backward rate reads the same
    // samples with the kernel of its magnitude, and NaN reads as 1.
    const auto noise = randomFloats(2048, 17);
    const StereoSpan span{noise.data(), noise.data(), static_cast<std::int64_t>(noise.size())};
    int different = 0;
    for (int n = 0; n < 200; ++n)
    {
        const Fix p = fromDouble(700.0 + 3.37 * n);
        for (const double rate : {0.5, 0.85, 0.95, 1.12, 2.0, 3.9})
        {
            different += bitsOf(live.read(span, p, -rate).left) == bitsOf(live.read(span, p, rate).left) ? 0 : 1;
        }
        different += bitsOf(live.read(span, p, kNaN).left) == bitsOf(live.read(span, p, 1.0).left) ? 0 : 1;
        different += bitsOf(live.read(span, p, 9.0).left) == bitsOf(live.read(span, p, 4.0).left) ? 0 : 1;
    }
    CHECK(different == 0);
}

TEST_CASE("SincReader: the Host's 35 and the Deck's 65 cover the kernel's reach W + 1", "[reader]")
{
    const SincReader live(SincTable::live());
    // 6.4.4: L_H = ceil((H + 35) / rho_floor), 35 being W + 1 for the slowest cutoff scale (32 / 0.95 + 1).
    double widestAtOrBelowUnity = 0.0;
    for (int k = 0; k <= 4096; ++k)
        widestAtOrBelowUnity = std::max(widestAtOrBelowUnity, live.halfWidth(k / 4096.0) + 1.0);
    CHECK(test::closeTo(widestAtOrBelowUnity, 32.0 / 0.95 + 1.0, 1e-15));
    CHECK(widestAtOrBelowUnity <= 35.0);

    // 6.6.1: the Deck's near wall is 66, and the kernel's own need W + 1 is at most 65 for rates 0 to 2.
    double widestInDeckRange = 0.0;
    for (int k = 0; k <= 8192; ++k)
        widestInDeckRange = std::max(widestInDeckRange, live.halfWidth(k / 4096.0) + 1.0);
    CHECK(widestInDeckRange == 65.0);
}

TEST_CASE("SincReader: a read touches only the samples within halfWidth of its position", "[reader]")
{
    // Every sample outside [p - W, p + W] is NaN. One read of one of them, even with a zero coefficient,
    // makes the output NaN. Inside, the samples are constant, so the read returns that constant.
    std::vector<std::uint64_t> fractions = {0u, 1u, 0x8000000000000000u, 0xFFFFFFFFFFFFFFFFu,
                                            0x0123456789ABCDEFu, 0x7FFFFFFFFFFFFFFFu, 0x0040000000000000u};
    std::uint64_t state = 99;
    for (int k = 0; k < 40; ++k)
        fractions.push_back(static_cast<std::uint64_t>(testaudio::nextUniform(state) * 0x1p64));

    const std::array<double, 24> rates = {0.0,   0.3,   0.75,  0.8,   0.8000001, 0.85,      0.8999999, 0.9,
                                          0.93,  0.95,  0.999, 1.0,   1.0000001, 150.0 / 140.0, 1.12, 1.5,
                                          2.0,   2.5,   3.3,   4.0,   7.0,       -1.12,     -0.5,      -2.0};
    int failures = 0;
    for (const SincTable* table : {&SincTable::live(), &SincTable::print()})
    {
        const SincReader reader(*table);
        const int pad = static_cast<int>(reader.maxHalfWidth()) + 8;
        std::vector<float> left(static_cast<std::size_t>(2 * pad + 1));
        std::vector<float> right(left.size());
        for (const double rate : rates)
            for (const std::uint64_t fraction : fractions)
            {
                const double f = static_cast<double>(fraction) * 0x1p-64;
                const double w = reader.halfWidth(rate);
                const auto lo = static_cast<int>(std::ceil(f - w));
                const auto hi = static_cast<int>(std::floor(f + w));
                for (int k = -pad; k <= pad; ++k)
                {
                    const bool inside = k >= lo && k <= hi;
                    left[static_cast<std::size_t>(k + pad)] = inside ? 0.25f : std::numeric_limits<float>::quiet_NaN();
                    right[static_cast<std::size_t>(k + pad)] = inside ? -0.5f : std::numeric_limits<float>::quiet_NaN();
                }
                const StereoFrame out = reader.read(left.data() + pad, right.data() + pad, fraction, rate);
                const bool ok = std::abs(out.left - 0.25f) <= 1e-6f && std::abs(out.right + 0.5f) <= 2e-6f;
                if (! ok)
                {
                    ++failures;
                    UNSCOPED_INFO("taps " << table->taps() << " rate " << rate << " fraction " << fraction
                                          << " -> " << out.left << ", " << out.right);
                }
            }
    }
    CHECK(failures == 0);
}

TEST_CASE("SincReader: a read through either table is the interpolated table formula", "[reader]")
{
    // The reference takes each tap's coefficient from the table directly: u = |k - f| fc, the entry floor(u P) and
    // the one after it, linearly interpolated in double; then y = sum x h / sum h. The reader's inner loops (the
    // polyphase and the stretched form, one pair per table resolution) must agree with it to float rounding.
    const auto noise = randomFloats(4096, 29);
    for (const SincTable* table : {&SincTable::live(), &SincTable::print()})
    {
        const SincReader reader(*table);
        const int points = table->pointsPerZeroCrossing();
        const auto lastEntry = static_cast<std::size_t>(table->zeroCrossings()) * static_cast<std::size_t>(points);
        const float* g = table->data();
        std::uint64_t state = 77;
        double worst = 0.0;
        int polyphase = 0;
        for (int n = 0; n < 2000; ++n)
        {
            // Rates over the whole range, a quarter of them in the polyphase loop's 0.9 to 1.
            const double rate = n % 4 == 0 ? 0.9 + 0.1 * testaudio::nextUniform(state) : 4.0 * testaudio::nextUniform(state);
            polyphase += rate >= 0.9 && rate <= 1.0 ? 1 : 0;
            const Fix p = fromDouble(1000.0 + 2000.0 * testaudio::nextUniform(state));
            const double f = static_cast<double>(p.f) * 0x1p-64;
            const double fc = SincReader::cutoff(rate);
            const double w = reader.halfWidth(rate);
            double sx = 0.0;
            double sh = 0.0;
            for (auto k = static_cast<int>(std::ceil(f - w)); k <= static_cast<int>(std::floor(f + w)); ++k)
            {
                const double at = std::abs(static_cast<double>(k) - f) * fc * points;
                const std::size_t j = std::min(static_cast<std::size_t>(at), lastEntry);
                const double weight = at - static_cast<double>(j);
                const double h = static_cast<double>(g[j]) + weight * (static_cast<double>(g[j + 1]) - static_cast<double>(g[j]));
                sx += h * static_cast<double>(noise[static_cast<std::size_t>(p.i + k)]);
                sh += h;
            }
            const auto at = static_cast<std::size_t>(p.i);
            const double got = reader.read(noise.data() + at, noise.data() + at, p.f, rate).left;
            worst = std::max(worst, std::abs(got - sx / sh));
        }
        CAPTURE(points, worst, polyphase);
        CHECK(polyphase >= 500);
        CHECK(worst <= 2e-7);
    }
}

TEST_CASE("SincReader: a StereoSpan read pads the source with zeros on both sides", "[reader]")
{
    const auto a = randomFloats(100, 5);
    const auto b = randomFloats(100, 6);
    const StereoSpan span{a.data(), b.data(), 100};

    // The same source inside a long run of zeros, read through the pointer interface.
    constexpr int pad = 700;
    std::vector<float> paddedA(100 + 2 * pad, 0.0f);
    std::vector<float> paddedB(paddedA.size(), 0.0f);
    std::copy(a.begin(), a.end(), paddedA.begin() + pad);
    std::copy(b.begin(), b.end(), paddedB.begin() + pad);

    int different = 0;
    for (const SincTable* table : {&SincTable::live(), &SincTable::print()})
    {
        const SincReader reader(*table);
        for (const double rate : {0.5, 0.85, 0.95, 1.0, 1.12, 2.0, 4.0})
            for (double x = -300.0; x <= 400.0; x += 0.731)
            {
                const Fix p = fromDouble(x);
                const StereoFrame got = reader.read(span, p, rate);
                const std::size_t at = static_cast<std::size_t>(p.i + pad);
                const StereoFrame want = reader.read(paddedA.data() + at, paddedB.data() + at, p.f, rate);
                different += bitsOf(got.left) == bitsOf(want.left) && bitsOf(got.right) == bitsOf(want.right) ? 0 : 1;
            }
    }
    CHECK(different == 0);

    // Far outside the source there is nothing to read.
    const SincReader live(SincTable::live());
    CHECK(live.read(span, fromDouble(-1000.5), 1.12).left == 0.0f);
    CHECK(live.read(span, fromDouble(5000.25), 0.5).right == 0.0f);
}

TEST_CASE("SincReader: at rate 1 a whole position copies the sample bit for bit", "[reader]")
{
    std::vector<float> left = randomFloats(4000, 41);
    std::vector<float> right = randomFloats(4000, 42);
    const float special[] = {0.0f,
                             -0.0f,
                             std::numeric_limits<float>::denorm_min(),
                             -std::numeric_limits<float>::denorm_min(),
                             std::numeric_limits<float>::min(),
                             std::numeric_limits<float>::max(),
                             -std::numeric_limits<float>::max(),
                             std::numeric_limits<float>::infinity(),
                             -std::numeric_limits<float>::infinity(),
                             std::numeric_limits<float>::quiet_NaN(),
                             1.0f,
                             -1.0f,
                             3.0e-30f};
    for (std::size_t k = 0; k < std::size(special); ++k)
    {
        left[1000 + 7 * k] = special[k];
        right[2000 + 5 * k] = special[k];
    }
    const StereoSpan span{left.data(), right.data(), static_cast<std::int64_t>(left.size())};

    int different = 0;
    for (const SincTable* table : {&SincTable::live(), &SincTable::print()})
    {
        const SincReader reader(*table);
        for (std::int64_t n = 0; n < static_cast<std::int64_t>(left.size()); ++n)
        {
            const auto at = static_cast<std::size_t>(n);
            const StereoFrame viaPointer = reader.read(left.data() + at, right.data() + at, 0u, 1.0);
            const StereoFrame viaSpan = reader.read(span, fromInt(n), 1.0);
            different += bitsOf(viaPointer.left) == bitsOf(left[at]) ? 0 : 1;
            different += bitsOf(viaPointer.right) == bitsOf(right[at]) ? 0 : 1;
            different += bitsOf(viaSpan.left) == bitsOf(left[at]) ? 0 : 1;
            different += bitsOf(viaSpan.right) == bitsOf(right[at]) ? 0 : 1;
        }
    }
    CHECK(different == 0);

    // A whole sequence at unity is the input, delayed by the whole start position.
    const SincReader live(SincTable::live());
    const auto positions = constantRatePositions(fromInt(37), 1.0, 3000);
    int sequenceDifferent = 0;
    for (std::size_t n = 0; n < positions.size(); ++n)
        sequenceDifferent += bitsOf(live.read(span, positions[n], 1.0).left) == bitsOf(left[37 + n]) ? 0 : 1;
    CHECK(sequenceDifferent == 0);

    // The kernel depends on the rate's magnitude only, and at every rate from 0.9 to 1 (cutoff 1, no
    // stretch) a whole position meets the kernel's zero crossings: those reads are copies too.
    int otherRatesDifferent = 0;
    for (const double rate : {-1.0, 0.9, 0.93, 0.999, -0.95, std::numeric_limits<double>::quiet_NaN()})
        for (std::size_t n = 500; n < 3500; ++n)
            otherRatesDifferent += bitsOf(live.read(span, fromInt(static_cast<std::int64_t>(n)), rate).left)
                                           == bitsOf(left[n]) ? 0 : 1;
    CHECK(otherRatesDifferent == 0);
}

TEST_CASE("SincReader: left and right are read with one kernel and independently", "[reader]")
{
    const auto a = randomFloats(3000, 7);
    const auto b = randomFloats(3000, 8);
    const SincReader live(SincTable::live());
    int different = 0;
    std::uint64_t state = 3;
    for (int n = 0; n < 500; ++n)
    {
        const double x = 400.0 + 2000.0 * testaudio::nextUniform(state);
        const double rate = 4.0 * testaudio::nextUniform(state);
        const Fix p = fromDouble(x);
        const auto at = static_cast<std::size_t>(p.i);
        const StereoFrame both = live.read(a.data() + at, b.data() + at, p.f, rate);
        const StereoFrame onlyA = live.read(a.data() + at, a.data() + at, p.f, rate);
        const StereoFrame onlyB = live.read(b.data() + at, b.data() + at, p.f, rate);
        different += bitsOf(both.left) == bitsOf(onlyA.left) ? 0 : 1;
        different += bitsOf(both.right) == bitsOf(onlyB.right) ? 0 : 1;
        different += bitsOf(onlyA.left) == bitsOf(onlyA.right) ? 0 : 1;
    }
    CHECK(different == 0);
}

TEST_CASE("SincReader: the polyphase loop and the stretched loop meet without a step", "[reader]")
{
    // At rates 0.9 to 1 the kernel is not stretched and every tap shares one interpolation weight (the
    // polyphase loop); just outside, each tap does its own lookup. The two must agree where they meet.
    const auto noise = randomFloats(4096, 23);
    for (const SincTable* table : {&SincTable::live(), &SincTable::print()})
    {
        const SincReader reader(*table);
        const StereoSpan span{noise.data(), noise.data(), static_cast<std::int64_t>(noise.size())};
        double worst = 0.0;
        for (int n = 0; n < 400; ++n)
        {
            const Fix p = fromDouble(900.0 + 5.0137 * n);
            const double atOne = reader.read(span, p, 1.0).left;
            const double aboveOne = reader.read(span, p, std::nextafter(1.0, 2.0)).left;
            const double atCorner = reader.read(span, p, 0.9).left;
            const double belowCorner = reader.read(span, p, std::nextafter(0.9, 0.0)).left;
            worst = std::max({worst, std::abs(atOne - aboveOne), std::abs(atCorner - belowCorner)});
        }
        CAPTURE(table->taps(), worst);
        CHECK(worst <= 1e-6);
    }
}
