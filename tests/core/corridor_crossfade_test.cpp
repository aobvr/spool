// The Deck's relocation crossfades (T1.07; DESIGN 7.4 [rev-dsp F11]):
//   - seek, resync, RING FULL and Return use a fast attack (sine in over 1.5 ms, cosine out over 12 ms) with both
//     gains divided by sqrt(in^2 + out^2), so the power stays flat for uncorrelated audio; v1's unnormalised pair
//     bumped it by +2.93 dB;
//   - the stop cut is a 10 ms raised cosine out;
//   - through the engine, Returns on white noise keep the output power within 0.1 dB of flat.

#include "deck_harness.h"

#include "spool_core/CorridorEngine.h"
#include "spool_core/Units.h"

#include "spool_testaudio/Blocks.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <vector>

using namespace spool;
using namespace spool::test::deck;

TEST_CASE("Corridor: the fast-attack crossfade is normalised", "[corridor][crossfade]")
{
    CorridorEngine engine;
    engine.prepare(kFs, 512);
    const std::int64_t in = engine.resyncInLength();
    const std::int64_t out = engine.resyncOutLength();
    CHECK(in == 72);
    CHECK(out == 576);

    double worstPower = 0.0;
    double rawPeak = 0.0;
    std::size_t notMonotonic = 0;
    CorridorEngine::Gains previous = CorridorEngine::resyncGains(0, in, out);
    CHECK(previous.in == 0.0);
    CHECK(previous.out == 1.0);
    for (std::int64_t k = 0; k <= out + 16; ++k)
    {
        const CorridorEngine::Gains g = CorridorEngine::resyncGains(k, in, out);
        worstPower = std::max(worstPower, std::abs(g.in * g.in + g.out * g.out - 1.0));
        if (g.in < previous.in || g.out > previous.out)
            ++notMonotonic;
        previous = g;
        // v1's law before the normalisation.
        const double kd = static_cast<double>(k);
        const double rawIn = std::sin(0.5 * std::numbers::pi * std::min(1.0, kd / static_cast<double>(in)));
        const double rawOut = std::cos(0.5 * std::numbers::pi * std::min(1.0, kd / static_cast<double>(out)));
        rawPeak = std::max(rawPeak, rawIn * rawIn + rawOut * rawOut);
    }
    CHECK(worstPower < 1e-12);
    CHECK(notMonotonic == 0);
    CHECK(std::abs(10.0 * std::log10(rawPeak) - 2.93) < 0.01);
    // A fast attack: past 1.5 ms the new voice already carries more than half the power.
    CHECK(CorridorEngine::resyncGains(in, in, out).in > std::sqrt(0.5));
    const CorridorEngine::Gains end = CorridorEngine::resyncGains(out, in, out);
    CHECK(end.in == 1.0);
    CHECK(end.out == 0.0);
}

TEST_CASE("Corridor: the stop cut is a raised cosine out", "[corridor][crossfade]")
{
    const std::int64_t length = 480;
    for (std::int64_t k = 0; k <= length + 4; ++k)
    {
        const double kd = static_cast<double>(std::min(k, length));
        const double out = 0.5 + 0.5 * std::cos(std::numbers::pi * kd / static_cast<double>(length));
        const CorridorEngine::Gains g = CorridorEngine::stopGains(k, length);
        CHECK(std::abs(g.out - out) < 1e-15);
        CHECK(std::abs(g.in - (1.0 - out)) < 1e-15);
    }
}

TEST_CASE("Corridor: resync crossfades keep the power within 0.1 dB of flat on uncorrelated noise", "[corridor][crossfade]")
{
    // At r = 0.95 the head falls 240 samples behind in 100 ms, so a Return every 100 ms crossfades the head at rest
    // with one that reads unrelated noise. The output power is averaged over 1000 crossfades in six windows of
    // 96 samples each, and compared with the power between crossfades.
    constexpr std::size_t kEvery = 4800;
    constexpr std::size_t kFirst = 9600;
    constexpr std::size_t kCount = 1000;
    constexpr std::size_t kWindow = 96;
    Session s;
    s.frames = kFirst + kCount * kEvery;
    s.speed0 = units::centsFromRatio(0.95);
    for (std::size_t j = 0; j < kCount; ++j)
        s.returns.push_back(kFirst + j * kEvery);
    const Stereo in = noise(s.frames, 31);
    const Result r = run(s, in, spool::testaudio::fixedBlocks(s.frames, 512));
    REQUIRE(r.last().returns == kCount);

    CorridorEngine probe;
    probe.prepare(kFs, 512);
    const auto fade = static_cast<std::size_t>(probe.resyncOutLength());
    REQUIRE(fade % kWindow == 0);
    std::vector<double> windows(fade / kWindow, 0.0);
    double steady = 0.0;
    std::size_t steadyCount = 0;
    for (std::size_t j = 0; j < kCount; ++j)
    {
        const std::size_t at = kFirst + j * kEvery;
        for (std::size_t k = 0; k < kEvery; ++k)
        {
            const double l = r.out.left[at + k];
            const double rr = r.out.right[at + k];
            const double e = l * l + rr * rr;
            if (k < fade)
                windows[k / kWindow] += e;
            else if (k >= 1200)
            {
                steady += e;
                ++steadyCount;
            }
        }
    }
    const double steadyMean = steady / static_cast<double>(steadyCount);
    for (std::size_t w = 0; w < windows.size(); ++w)
    {
        const double mean = windows[w] / static_cast<double>(kCount * kWindow);
        const double db = 10.0 * std::log10(mean / steadyMean);
        INFO("window " << w << ": " << db << " dB");
        CHECK(std::abs(db) < 0.1);
    }
}
