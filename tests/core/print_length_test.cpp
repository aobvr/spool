// Print lengths (T1.08; DESIGN 6.8.1, 13.3 "Print", 13.4 #13): ceil(N / rho) frames. 3:00 at 48 kHz gives
// 8,064,000 frames at 15/14 (140 -> 150 BPM) and 9,257,143 at 14/15 (150 -> 140), for the exact ratios and for
// the ratios the Deck makes from its speed in cents, which sit a few ulps away from them. The 3:00 prints are
// streamed into real files and the files' headers checked.

#include "print_test_support.h"

#include "spool_core/PrintWriter.h"
#include "spool_core/Units.h"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <vector>

using namespace spool;
using namespace spool::print;
using namespace spool::test::print;

namespace
{
    constexpr std::int64_t kThreeMinutes = 3 * 60 * 48000;  // 8,640,000 frames

    // The ratio the Deck prints for a BPM pair: its speed is stored in cents, and the ratio made from it.
    double ratioThroughCents(double from, double to)
    {
        return units::ratioFromCents(units::centsFromRatio(to / from));
    }

    // (m - 1) * rate < n <= m * rate + snap, checked with the exact product (fma gives its rounding error).
    bool isCeilOf(std::int64_t m, std::int64_t n, double rate)
    {
        auto below = [&](std::int64_t k, double limit) {
            const double a = static_cast<double>(k) * rate;
            const double e = std::fma(static_cast<double>(k), rate, -a);
            return a < limit || (a == limit && e < 0.0);
        };
        const bool previousInside = m == 0 || below(m - 1, static_cast<double>(n));
        const bool thisOutside = !below(m, static_cast<double>(n) - 0x1p-20 * rate);
        return previousInside && thisOutside;
    }
}

TEST_CASE("Print lengths: 3:00 at 48 kHz in both directions", "[print]")
{
    CHECK(outputFrames(kThreeMinutes, 15.0 / 14.0) == 8064000);
    CHECK(outputFrames(kThreeMinutes, 14.0 / 15.0) == 9257143);
    CHECK(outputFrames(kThreeMinutes, ratioThroughCents(140.0, 150.0)) == 8064000);
    CHECK(outputFrames(kThreeMinutes, ratioThroughCents(150.0, 140.0)) == 9257143);
    // 4.4's third case, 125 -> 140 BPM: 2:40.714.
    CHECK(outputFrames(kThreeMinutes, 140.0 / 125.0) == 7714286);
    CHECK(outputFrames(kThreeMinutes, ratioThroughCents(125.0, 140.0)) == 7714286);
}

TEST_CASE("Print lengths: exact for ratios of small integers, also through cents", "[print]")
{
    // ceil(N q / p) in integers, for rate p / q.
    const int pairs[][2] = {{15, 14}, {14, 15}, {6, 5}, {5, 6}, {28, 25}, {25, 28}, {2, 1}, {1, 2}, {1, 4},
                            {4, 1}, {150, 140}, {140, 125}, {128, 124}, {174, 170}, {3, 4}, {8, 9}};
    for (const auto& pq : pairs)
    {
        const std::int64_t p = pq[0];
        const std::int64_t q = pq[1];
        const double rate = static_cast<double>(p) / static_cast<double>(q);
        const double viaCents = units::ratioFromCents(units::centsFromRatio(rate));
        for (std::int64_t n : {std::int64_t{1}, std::int64_t{7}, std::int64_t{48000}, std::int64_t{44100 * 60},
                               std::int64_t{1234567}, kThreeMinutes, std::int64_t{96000} * 3600 * 3})
        {
            const std::int64_t exact = (n * q + p - 1) / p;
            CAPTURE(p, q, n, rate, viaCents);
            CHECK(outputFrames(n, rate) == exact);
            CHECK(outputFrames(n, viaCents) == exact);
        }
    }
}

TEST_CASE("Print lengths: the smallest m whose position reaches N, for any rate", "[print]")
{
    std::uint64_t state = 2026;
    auto uniform = [&state]() {
        state += 0x9E3779B97F4A7C15ull;
        std::uint64_t z = state;
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        z ^= z >> 31;
        return static_cast<double>(z >> 11) * 0x1p-53;
    };
    for (int trial = 0; trial < 20000; ++trial)
    {
        const double rate = 0.25 * std::pow(16.0, uniform());
        const auto n = static_cast<std::int64_t>(uniform() * 2.0e8);
        const std::int64_t m = outputFrames(n, rate);
        CAPTURE(rate, n, m);
        REQUIRE(isCeilOf(m, n, rate));
    }
}

TEST_CASE("Print lengths: nothing for no frames or no valid rate", "[print]")
{
    CHECK(outputFrames(0, 15.0 / 14.0) == 0);
    CHECK(outputFrames(-5, 15.0 / 14.0) == 0);
    CHECK(outputFrames(1000, 0.0) == 0);
    CHECK(outputFrames(1000, -1.0) == 0);
    CHECK(outputFrames(1000, std::numeric_limits<double>::quiet_NaN()) == 0);
    CHECK(outputFrames(1000, std::numeric_limits<double>::infinity()) == 0);
    CHECK(outputFrames(1, 4.0) == 1);
    CHECK(outputFrames(4, 4.0) == 1);
    CHECK(outputFrames(5, 4.0) == 2);
    CHECK(outputFrames(1, 0.25) == 4);
}

TEST_CASE("Print lengths: 3:00 streamed into files of 8,064,000 and 9,257,143 frames", "[print]")
{
    const auto dir = freshScratch("lengths");
    struct Case
    {
        double from;
        double to;
        std::int64_t frames;
        const char* stem;
    };
    const Case cases[] = {{140.0, 150.0, 8064000, "three minutes 140-150"}, {150.0, 140.0, 9257143, "three minutes 150-140"}};

    for (const Case& c : cases)
    {
        const double rate = ratioThroughCents(c.from, c.to);
        CAPTURE(c.stem, rate);
        Resampler resampler(rate, 2);
        PrintFile file;
        REQUIRE(file.open(dir, c.stem, {48000, 2, SampleFormat::Float32, 1.0}));

        // 3:00 of noise in 65,536-frame pieces, as a decoder hands it over.
        constexpr std::int64_t piece = 65536;
        std::int64_t pushed = 0;
        std::uint64_t seed = 1;
        while (pushed < kThreeMinutes)
        {
            const auto n = static_cast<int>(std::min(piece, kThreeMinutes - pushed));
            const auto left = floatNoise(static_cast<std::size_t>(n), 0.5, seed++);
            const auto right = floatNoise(static_cast<std::size_t>(n), 0.5, seed++);
            const float* ch[2] = {left.data(), right.data()};
            REQUIRE(resampler.push(ch, n, file));
            pushed += n;
        }
        REQUIRE(resampler.finish(file));
        REQUIRE(file.finish());

        CHECK(resampler.framesWritten() == c.frames);
        CHECK(file.framesWritten() == c.frames);
        CHECK(file.finalPath() == dir / (std::string(c.stem) + ".wav"));
        CHECK_FALSE(std::filesystem::exists(file.partialPath()));

        const Header h = readHeader(file.finalPath());
        CHECK(h.complete());
        CHECK(h.frames() == static_cast<std::uint64_t>(c.frames));
        CHECK(h.factFrames == static_cast<std::uint32_t>(c.frames));
        CHECK(h.fileBytes == headerBytes(SampleFormat::Float32) + static_cast<std::uint64_t>(c.frames) * 8u);
        CHECK(h.sampleRate == 48000);
        CHECK(h.channels == 2);

        std::filesystem::remove(file.finalPath());
    }
}
