// Ratio pipeline (T1.06; DESIGN 7.3 and 13.3 "Ratio pipeline"): block-rate control values as knots at their
// true block-start times, read D samples late through the straight line between them, a step at a
// discontinuity, the two-pole glide of 5 to 2000 ms, "settled" with bit-stable output, and the clamp.
//   - the sideband table of 7.3 within 3 dB on FL-like blocks, for the tempo ramp and the octave dive;
//   - a step reaches 99 % in 1.1 x Glide;
//   - the output is bit-stable once settled;
//   - a discontinuity makes a step;
//   - the output does not depend on the block partition for constant controls.
// The sidebands are measured on the rate trajectory with spool::testaudio::rateSidebands, the metric that
// produced the table (T1.02); audio cannot show lines at -165 dBc.

#include "ratio_test_support.h"

#include "spool_core/RatioPipeline.h"
#include "spool_core/Units.h"

#include "spool_testaudio/Blocks.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <string>
#include <utility>
#include <vector>

using namespace spool;
using namespace spool::test::ratio;
namespace ta = spool::testaudio;

namespace
{
    constexpr double kFs = 48000.0;

    struct Lines
    {
        double at1k = 0.0;
        double at5k = 0.0;
    };

    // The strongest sideband line per side on a 1 kHz and a 5 kHz partial, in dBc, as in 7.3's table.
    Lines lines(const Run& run)
    {
        return {review::sidebands(run.rate, 1000.0).lineDbc, review::sidebands(run.rate, 5000.0).lineDbc};
    }

    bool within3dB(double measured, double table)
    {
        return std::abs(measured - table) <= 3.0;
    }

    std::vector<std::size_t> flAtConstantTempo(std::size_t total, double bpm = 140.0)
    {
        return ta::flLikeBlocks(total, kFs, [bpm](std::size_t) { return bpm; }, 96, 512);
    }

    // A pipeline at fs with D = 512 and the Glide, its first knot at `start`, run until it has settled.
    RatioPipeline settledAt(double start, double glideMs, double fs = kFs)
    {
        RatioPipeline pipeline;
        pipeline.setGlideMs(glideMs);
        pipeline.prepare(fs, 512);
        pipeline.addKnot(start);
        for (int i = 0; i < 64; ++i)
            (void)pipeline.next();
        return pipeline;
    }
}

TEST_CASE("Ratio pipeline: the sideband table of 7.3 within 3 dB on FL-like blocks", "[ratio][sidebands]")
{
    // 7.3, v2 column ("knots + 20 ms glide"): blocks with edges on FL's 96 PPQ ticks, which follow the ramping
    // tempo, and on 512-sample buffer edges. D is the prepared maximum block size, the buffer's 512 samples;
    // the review's model read max(blocks) = 215 samples late, which only moves the trajectory in time.
    const auto blocks = review::flBlocks();

    SECTION("host tempo ramp 140 -> 150 BPM in 1 s in TEMPO lock: -165 / -151 dBc")
    {
        const Lines measured = lines(runFresh(kFs, 512, 20.0, blocks, review::tempoCents));
        CAPTURE(measured.at1k, measured.at5k);
        CHECK(within3dB(measured.at1k, -165.0));
        CHECK(within3dB(measured.at5k, -151.0));
    }
    SECTION("offset automated -1200 c in 1 s (an octave dive) in FIXED lock: -129 / -115 dBc")
    {
        const Lines measured = lines(runFresh(kFs, 512, 20.0, blocks, review::diveCents));
        CAPTURE(measured.at1k, measured.at5k);
        CHECK(within3dB(measured.at1k, -129.0));
        CHECK(within3dB(measured.at5k, -115.0));
    }
}

TEST_CASE("Ratio pipeline: the other rows of the v2 column of 7.3", "[ratio][sidebands]")
{
    SECTION("tempo ramp on fixed 214-sample blocks: -188 / -174 dBc")
    {
        const Lines measured =
            lines(runFresh(kFs, 512, 20.0, ta::fixedBlocks(review::kTotal, 214), review::tempoCents));
        CAPTURE(measured.at1k, measured.at5k);
        CHECK(within3dB(measured.at1k, -188.0));
        CHECK(within3dB(measured.at5k, -174.0));
    }
    SECTION("tempo ramp on fixed 512-sample blocks: -150 / -136 dBc")
    {
        const Lines measured =
            lines(runFresh(kFs, 512, 20.0, ta::fixedBlocks(review::kTotal, 512), review::tempoCents));
        CAPTURE(measured.at1k, measured.at5k);
        CHECK(within3dB(measured.at1k, -150.0));
        CHECK(within3dB(measured.at5k, -136.0));
    }
    SECTION("tempo ramp on FL-like blocks with 25 percent random extra splits: -153 / -139 dBc or better")
    {
        // The table's figure is one random draw of the review's numpy generator; ours draws differently, and
        // its draws spread over several dB below it. Each must be no worse than the table plus 3 dB.
        const auto fl = review::flBlocks();
        for (std::uint64_t seed = 1; seed <= 8; ++seed)
        {
            const auto blocks = ta::withRandomSplits(fl, 0.25, seed);
            const Lines measured = lines(runFresh(kFs, 512, 20.0, blocks, review::tempoCents));
            CAPTURE(seed, blocks.size(), measured.at1k, measured.at5k);
            CHECK(measured.at1k <= -153.0 + 3.0);
            CHECK(measured.at5k <= -139.0 + 3.0);
        }
    }
    SECTION("octave dive on FL-like blocks with random splits and on fixed 512: -129 / -115 dBc")
    {
        const auto fl = review::flBlocks();
        const std::vector<std::vector<std::size_t>> patterns = {
            ta::withRandomSplits(fl, 0.25, 1), ta::withRandomSplits(fl, 0.25, 2), ta::fixedBlocks(review::kTotal, 512)};
        for (const auto& blocks : patterns)
        {
            const Lines measured = lines(runFresh(kFs, 512, 20.0, blocks, review::diveCents));
            CAPTURE(blocks.size(), measured.at1k, measured.at5k);
            CHECK(within3dB(measured.at1k, -129.0));
            CHECK(within3dB(measured.at5k, -115.0));
        }
    }
    SECTION("octave dive on fixed 2048-sample blocks: -128 / -114 dBc")
    {
        const Lines measured =
            lines(runFresh(kFs, 2048, 20.0, ta::fixedBlocks(review::kTotal, 2048), review::diveCents));
        CAPTURE(measured.at1k, measured.at5k);
        CHECK(within3dB(measured.at1k, -128.0));
        CHECK(within3dB(measured.at5k, -114.0));
    }
}

TEST_CASE("Ratio pipeline: follows the DSP review's knot model sample for sample", "[ratio]")
{
    // The model behind 7.3's table knows every knot in advance and interpolates them all at n - D. The pipeline
    // knows only the knots so far; with D at least the longest block the two must agree exactly.
    const auto fl = review::flBlocks();
    const std::vector<std::vector<std::size_t>> patterns = {
        fl, ta::withRandomSplits(fl, 0.25, 3), ta::fixedBlocks(review::kTotal, 214),
        ta::randomBlocks(review::kTotal, 1, 512, 11)};
    for (const auto& blocks : patterns)
    {
        const auto longest = static_cast<std::int64_t>(*std::max_element(blocks.begin(), blocks.end()));
        for (const std::int64_t delay : {longest, std::int64_t{512}})
        {
            for (const bool ramp : {true, false})
            {
                const ValueAt valueAt = ramp ? ValueAt(review::tempoCents) : ValueAt(review::diveCents);
                const Run run = runFresh(kFs, static_cast<int>(delay), 20.0, blocks, valueAt);
                const auto model = reviewKnotModel(blocks, valueAt, delay, 20.0, kFs);
                CAPTURE(blocks.size(), delay, ramp);
                CHECK(maxAbsDifference(run.cents, model) == 0.0);
            }
        }
    }
}

TEST_CASE("Ratio pipeline: a step reaches 99 percent in 1.1 x Glide", "[ratio]")
{
    // 7.3: the smoother reaches 99 % of a step in about 1.1 times the Glide (1.106 for two stages with
    // a = 1 - exp(-6 / (Glide fs))), at every sample rate and over the whole Glide range.
    for (const double fs : {44100.0, 48000.0, 96000.0})
    {
        for (const double glideMs : {5.0, 20.0, 80.0, 500.0, 2000.0})
        {
            RatioPipeline pipeline = settledAt(0.0, glideMs, fs);
            pipeline.stepTo(100.0);
            std::int64_t samples = 0;
            do
            {
                (void)pipeline.next();
                ++samples;
            } while (pipeline.cents() < 99.0 && samples < 10'000'000);
            const double inGlides = static_cast<double>(samples) / (glideMs / 1000.0 * fs);
            CAPTURE(fs, glideMs, samples, inGlides);
            CHECK(inGlides >= 1.10);
            CHECK(inGlides <= 1.11);
        }
    }
}

TEST_CASE("Ratio pipeline: the output is bit-stable once settled", "[ratio]")
{
    // 7.3: c = y2, snapped to x when both stages are within 1e-9 c (or, for the 2000 ms Glide here, where
    // double precision stalls the stages, within 3e-8 c: see TwoPoleGlide). From then on c is x itself and the
    // rate is the same double on every sample, block after block, however the blocks are cut.
    for (const double glideMs : {5.0, 80.0, 2000.0})
    {
        for (const double target : {119.44, -386.3137138648348, 0.0, 2400.0, -2400.0})
        {
            RatioPipeline pipeline = settledAt(-700.0, glideMs);
            pipeline.stepTo(target);
            const double expectedRate = units::ratioFromCents(target);
            const auto blocks = flAtConstantTempo(static_cast<std::size_t>(6.5 * glideMs / 1000.0 * kFs) + 48000);
            std::int64_t settledFrom = -1;
            std::int64_t n = 0;
            double previousCents = pipeline.cents();
            bool stable = true;
            bool snappedFromNear = true;
            for (const std::size_t size : blocks)
            {
                if (n > 0)
                    pipeline.addKnot(target);
                for (std::size_t j = 0; j < size; ++j, ++n)
                {
                    const double rate = pipeline.next();
                    if (settledFrom < 0 && pipeline.settled())
                    {
                        // 1e-9 c, or where double precision stalled a slow glide (TwoPoleGlide).
                        settledFrom = n;
                        const double near = glideMs <= 80.0 ? TwoPoleGlide::kSettleCents
                                                            : TwoPoleGlide::kStallBoundCents;
                        snappedFromNear = std::abs(previousCents - target) < near;
                    }
                    if (settledFrom >= 0)
                        stable = stable && pipeline.settled() && pipeline.cents() == target
                                 && pipeline.target() == target && rate == pipeline.rate() && rate == expectedRate;
                    previousCents = pipeline.cents();
                }
            }
            CAPTURE(glideMs, target, settledFrom);
            REQUIRE(settledFrom > 0);
            CHECK(static_cast<double>(settledFrom) <= 6.0 * glideMs / 1000.0 * kFs); // a 3100 c step: 5.5 Glides
            CHECK(snappedFromNear);
            CHECK(stable);
        }
    }

    SECTION("unity settles on exactly 1.0, the reader's copy path")
    {
        RatioPipeline pipeline = settledAt(35.0, 20.0);
        pipeline.addKnot(0.0);
        double rate = 0.0;
        for (int i = 0; i < 48000; ++i)
            rate = pipeline.next();
        CHECK(pipeline.settled());
        CHECK(rate == 1.0);
    }
    SECTION("a moving control is never settled")
    {
        RatioPipeline pipeline = settledAt(0.0, 20.0);
        bool anySettled = false;
        for (int block = 1; block <= 200; ++block)
        {
            pipeline.addKnot(0.5 * block);
            for (int j = 0; j < 256; ++j)
            {
                (void)pipeline.next();
                anySettled = anySettled || (pipeline.now() > 64 + 512 && pipeline.settled());
            }
        }
        CHECK_FALSE(anySettled);
    }
}

TEST_CASE("Ratio pipeline: a discontinuity makes a step", "[ratio]")
{
    // 7.3: at a host PPQ jump or a transport start the earlier knots are dropped and the new value is a step: x
    // takes it on the very sample, and c is the glide's step response from there. The same values delivered
    // without the discontinuity make the straight line between the knots, read D samples late.
    constexpr std::size_t edge = 48000;
    constexpr std::int64_t delay = 512;
    const auto valueAt = [](std::size_t n) { return n < edge ? 0.0 : 200.0; };
    const auto atEdge = [](std::size_t n) { return n == edge; };
    const auto blocks = joined(ta::fixedBlocks(edge, 300), ta::fixedBlocks(48000, 300));

    const Run stepped = runFresh(kFs, static_cast<int>(delay), 20.0, blocks, valueAt, atEdge);
    CHECK(stepped.target[edge - 1] == 0.0);
    CHECK(stepped.target[edge] == 200.0);
    CHECK(std::all_of(stepped.target.begin() + static_cast<std::ptrdiff_t>(edge), stepped.target.end(),
                      [](double x) { return x == 200.0; }));

    TwoPoleGlide reference;
    reference.setCoefficient(TwoPoleGlide::coefficientFor(20.0, kFs));
    reference.reset(0.0);
    bool isStepResponse = true;
    for (std::size_t n = edge; n < stepped.cents.size(); ++n)
        isStepResponse = isStepResponse && stepped.cents[n] == reference.next(200.0);
    CHECK(isStepResponse);
    CHECK(stepped.cents[edge] > 0.0);

    SECTION("the step does not depend on how the blocks around it are cut")
    {
        const auto other = joined(ta::randomBlocks(edge, 1, 512, 5), flAtConstantTempo(48000));
        const Run again = runFresh(kFs, static_cast<int>(delay), 20.0, other, valueAt, atEdge);
        CHECK(again.rate == stepped.rate);
    }
    SECTION("without the discontinuity the same knots make a line, D samples late")
    {
        const Run lined = runFresh(kFs, static_cast<int>(delay), 20.0, blocks, valueAt);
        // The knot at the edge is read from sample edge + D on; the line from the knot 300 samples earlier
        // reaches it then.
        CHECK(lined.target[edge] == 0.0);
        CHECK(lined.target[edge + delay - 300] == 0.0);
        CHECK(std::abs(lined.target[edge + delay - 150] - 100.0) < 1e-9);
        CHECK(lined.target[edge + delay] == 200.0);
        CHECK(lined.cents[edge] == 0.0);
    }
}

TEST_CASE("Ratio pipeline: output independent of the block partition for constant controls", "[ratio]")
{
    // 6.4.3 and 6.6.5: for constant controls the output is the same whatever the block partition. Here two
    // cases: a constant value from the start, and a constant value with one discontinuity (a transport start)
    // at a sample that every partition has a block edge on, so the glide is moving across many blocks.
    constexpr std::size_t total = 96000;
    constexpr std::size_t edge = 30000;
    auto partitions = [&]() {
        return std::vector<std::vector<std::size_t>>{
            joined(ta::fixedBlocks(edge, 1), ta::fixedBlocks(total - edge, 1)),
            joined(ta::fixedBlocks(edge, 7), ta::fixedBlocks(total - edge, 7)),
            joined(ta::fixedBlocks(edge, 512), ta::fixedBlocks(total - edge, 512)),
            joined(flAtConstantTempo(edge), flAtConstantTempo(total - edge)),
            joined(ta::randomBlocks(edge, 1, 512, 21), ta::randomBlocks(total - edge, 1, 512, 22)),
            joined(ta::withRandomSplits(flAtConstantTempo(edge), 0.25, 23),
                   ta::withRandomSplits(flAtConstantTempo(total - edge, 125.0), 0.25, 24)),
        };
    };

    for (const double glideMs : {20.0, 80.0})
    {
        SECTION("a constant speed from the start, Glide " + std::to_string(static_cast<int>(glideMs)) + " ms")
        {
            const auto valueAt = [](std::size_t) { return 119.44; };
            const auto all = partitions();
            const Run first = runFresh(kFs, 512, glideMs, all.front(), valueAt);
            CHECK(std::all_of(first.rate.begin(), first.rate.end(),
                              [](double r) { return r == units::ratioFromCents(119.44); }));
            for (std::size_t i = 1; i < all.size(); ++i)
            {
                CAPTURE(i, all[i].size());
                CHECK(runFresh(kFs, 512, glideMs, all[i], valueAt).rate == first.rate);
            }
        }
        SECTION("a constant speed then a discontinuity to another, Glide " + std::to_string(static_cast<int>(glideMs))
                + " ms")
        {
            const auto valueAt = [](std::size_t n) { return n < edge ? 0.0 : -386.3137138648348; };
            const auto atEdge = [](std::size_t n) { return n == edge; };
            const auto all = partitions();
            const Run first = runFresh(kFs, 512, glideMs, all.front(), valueAt, atEdge);
            CHECK(first.rate[edge] < 1.0);
            CHECK(first.rate[edge + 4000] != first.rate[edge + 4001]); // still gliding, many blocks later
            for (std::size_t i = 1; i < all.size(); ++i)
            {
                CAPTURE(i, all[i].size());
                CHECK(runFresh(kFs, 512, glideMs, all[i], valueAt, atEdge).rate == first.rate);
            }
        }
    }
}

TEST_CASE("Ratio pipeline: a ramped control is read D samples late through the line between knots", "[ratio]")
{
    // A host ramp arrives as knots at block starts. Knots on a line make the line itself, so x(t) = v(t - D)
    // for every partition whose blocks are no longer than D, and before the first knot is reached x is the
    // first knot's value.
    constexpr std::int64_t delay = 512;
    constexpr std::size_t total = 96000;
    const auto v = [](std::size_t n) { return -600.0 + 0.01 * static_cast<double>(n); };
    const std::vector<std::vector<std::size_t>> patterns = {
        ta::fixedBlocks(total, 1), ta::fixedBlocks(total, 512), flAtConstantTempo(total),
        ta::randomBlocks(total, 1, 512, 31)};
    for (const auto& blocks : patterns)
    {
        const Run run = runFresh(kFs, static_cast<int>(delay), 20.0, blocks, v);
        double worst = 0.0;
        bool heldBefore = true;
        for (std::size_t n = 0; n < total; ++n)
        {
            const auto asked = static_cast<std::int64_t>(n) - delay;
            if (asked < 0)
                heldBefore = heldBefore && run.target[n] == v(0);
            else
                worst = std::max(worst, std::abs(run.target[n] - v(static_cast<std::size_t>(asked))));
        }
        CAPTURE(blocks.size(), worst);
        CHECK(heldBefore);
        CHECK(worst <= 1e-9);
    }
}

TEST_CASE("Ratio pipeline: pitch lags a moving control by D plus a third of the Glide", "[ratio]")
{
    // 7.3: D plus about a third of the Glide, 17 ms at 512-sample blocks, 48 kHz and the default 20 ms. On a
    // steady ramp each glide stage lags (1 - a) / a samples, so c is D + 2 (1 - a) / a samples behind.
    constexpr double slope = 0.005; // cents per sample: 240 c per second
    for (const double glideMs : {5.0, 20.0, 80.0})
    {
        const auto v = [](std::size_t n) { return slope * static_cast<double>(n); };
        const Run run = runFresh(kFs, 512, glideMs, flAtConstantTempo(96000), v);
        const double a = TwoPoleGlide::coefficientFor(glideMs, kFs);
        const double expected = 512.0 + 2.0 * (1.0 - a) / a;
        const std::size_t n = 90000;
        const double lag = (v(n) - run.cents[n]) / slope;
        CAPTURE(glideMs, lag, expected);
        CHECK(std::abs(lag - expected) < 0.01);
        CHECK(std::abs(lag - (512.0 + glideMs / 1000.0 * kFs / 3.0)) < 1.5); // 2 (1 - a) / a = Glide fs / 3 - 1
        if (glideMs == 20.0)
            CHECK(std::abs(lag / kFs * 1000.0 - 17.3) < 0.1);
    }
}

TEST_CASE("Ratio pipeline: the rate is clamped to the range with exact ends", "[ratio]")
{
    SECTION("the ends and the octaves land on exact ratios")
    {
        for (const auto& [cents, ratio] : {std::pair{2400.0, 4.0}, std::pair{1200.0, 2.0}, std::pair{0.0, 1.0},
                                           std::pair{-1200.0, 0.5}, std::pair{-2400.0, 0.25}})
        {
            RatioPipeline pipeline = settledAt(cents, 20.0);
            CAPTURE(cents);
            CHECK(pipeline.next() == ratio);
        }
    }
    SECTION("the Host's floor: a request below it reads as the floor, and the glide never passes it")
    {
        RatioPipeline pipeline;
        pipeline.setRange(0.5, 4.0);
        pipeline.prepare(kFs, 512);
        pipeline.addKnot(0.0);
        (void)pipeline.next();
        pipeline.stepTo(-1800.0);
        double lowest = 1.0;
        double lowestCents = 0.0;
        for (int i = 0; i < 48000; ++i)
        {
            lowest = std::min(lowest, pipeline.next());
            lowestCents = std::min(lowestCents, pipeline.cents());
        }
        CHECK(pipeline.target() == -1200.0);
        CHECK(lowestCents >= -1200.0);
        CHECK(lowest == 0.5);
        CHECK(pipeline.settled());
    }
    SECTION("the Deck's range: +2400 c reads as +1200 c, a rate of exactly 2")
    {
        RatioPipeline pipeline;
        pipeline.setRange(0.25, 2.0);
        pipeline.prepare(kFs, 512);
        pipeline.addKnot(2400.0);
        CHECK(pipeline.next() == 2.0);
        CHECK(pipeline.target() == 1200.0);
    }
    SECTION("a request far beyond the range comes back from the limit at once")
    {
        RatioPipeline pipeline = settledAt(9000.0, 20.0);
        CHECK(pipeline.cents() == 2400.0);
        pipeline.stepTo(0.0);
        (void)pipeline.next();
        CHECK(pipeline.cents() < 2400.0);
    }
    SECTION("a narrower range applies at the next sample, and the glide carries on from the new limit")
    {
        RatioPipeline pipeline = settledAt(2400.0, 20.0);
        CHECK(pipeline.rate() == 4.0);
        pipeline.setRange(0.25, 2.0);
        CHECK(pipeline.minRatio() == 0.25);
        CHECK(pipeline.maxRatio() == 2.0);
        CHECK(pipeline.next() == 2.0);
        CHECK(pipeline.cents() == 1200.0);
        pipeline.addKnot(0.0);
        for (int i = 0; i < 1024; ++i)
            (void)pipeline.next();
        CHECK(pipeline.cents() < 1200.0);
        CHECK(pipeline.rate() < 2.0);
    }
    SECTION("an invalid range is ignored")
    {
        RatioPipeline pipeline;
        pipeline.setRange(0.5, 4.0);
        const double nan = std::numeric_limits<double>::quiet_NaN();
        const double inf = std::numeric_limits<double>::infinity();
        pipeline.setRange(0.0, 2.0);
        pipeline.setRange(2.0, 1.0);
        pipeline.setRange(nan, 2.0);
        pipeline.setRange(0.5, inf);
        pipeline.setRange(-1.0, 2.0);
        CHECK(pipeline.minRatio() == 0.5);
        CHECK(pipeline.maxRatio() == 4.0);
    }
    SECTION("a NaN knot repeats the newest knot, and infinities read as the limits")
    {
        RatioPipeline pipeline = settledAt(100.0, 20.0);
        pipeline.addKnot(std::numeric_limits<double>::quiet_NaN());
        CHECK(pipeline.knots().back().v == 100.0);
        CHECK(pipeline.next() == units::ratioFromCents(100.0));
        pipeline.stepTo(std::numeric_limits<double>::infinity());
        (void)pipeline.next();
        CHECK(pipeline.target() == 2400.0);
        CHECK(std::isfinite(pipeline.cents()));
        pipeline.stepTo(-std::numeric_limits<double>::infinity());
        (void)pipeline.next();
        CHECK(pipeline.target() == -2400.0);
    }
}

TEST_CASE("Ratio pipeline: the Glide is 5 to 2000 ms", "[ratio]")
{
    // 7.3: 5 to 2000 ms. The minimum bounds how fast the Host's rate can fall, so it is enforced here.
    RatioPipeline pipeline;
    CHECK(pipeline.glideMs() == RatioPipeline::kDefaultGlideMs);
    pipeline.setGlideMs(2.0);
    CHECK(pipeline.glideMs() == 5.0);
    pipeline.setGlideMs(5000.0);
    CHECK(pipeline.glideMs() == 2000.0);
    pipeline.setGlideMs(std::numeric_limits<double>::quiet_NaN());
    CHECK(pipeline.glideMs() == 2000.0);
    pipeline.setGlideMs(80.0);
    CHECK(pipeline.glideMs() == 80.0);

    // A request below the minimum glides exactly like the minimum, also when changed after prepare.
    auto stepResponse = [](double requestedMs, bool beforePrepare) {
        RatioPipeline p;
        if (beforePrepare)
            p.setGlideMs(requestedMs);
        p.prepare(kFs, 512);
        if (!beforePrepare)
            p.setGlideMs(requestedMs);
        p.addKnot(0.0);
        (void)p.next();
        p.stepTo(-2400.0);
        std::vector<double> out(2000);
        for (double& r : out)
            r = p.next();
        return out;
    };
    CHECK(stepResponse(1.0, true) == stepResponse(5.0, true));
    CHECK(stepResponse(1.0, false) == stepResponse(5.0, true));
    CHECK(stepResponse(20.0, false) == stepResponse(20.0, true));
    CHECK(stepResponse(20.0, true) != stepResponse(5.0, true));
}

TEST_CASE("Ratio pipeline: before the first knot the rate is 1 and the first knot starts settled", "[ratio]")
{
    RatioPipeline pipeline;
    pipeline.setGlideMs(80.0);
    pipeline.prepare(kFs, 256);
    CHECK(pipeline.delay() == 256);
    CHECK(pipeline.knots().capacity() == 258);
    CHECK(pipeline.next() == 1.0);
    CHECK(pipeline.now() == 1);

    // A Deck loaded with a stored speed plays at it from the first sample, with nothing gliding in from 0.
    pipeline.addKnot(-119.44);
    CHECK(pipeline.next() == units::ratioFromCents(-119.44));
    CHECK(pipeline.settled());
    CHECK(pipeline.cents() == -119.44);

    SECTION("restart is as after prepare")
    {
        pipeline.restart();
        CHECK(pipeline.now() == 0);
        CHECK(pipeline.knots().empty());
        CHECK(pipeline.next() == 1.0);
        pipeline.stepTo(300.0);
        CHECK(pipeline.next() == units::ratioFromCents(300.0));
        CHECK(pipeline.settled());
    }
    SECTION("prepare again sets the new delay and restarts")
    {
        pipeline.prepare(96000.0, 1024);
        CHECK(pipeline.delay() == 1024);
        CHECK(pipeline.sampleRate() == 96000.0);
        CHECK(pipeline.glideMs() == 80.0);
        CHECK(pipeline.now() == 0);
        CHECK(pipeline.next() == 1.0);
    }
    SECTION("a maximum block below 1 counts as 1, and a nonsensical one is capped")
    {
        pipeline.prepare(kFs, 0);
        CHECK(pipeline.delay() == 1);
        pipeline.prepare(kFs, std::numeric_limits<int>::max());
        CHECK(pipeline.delay() == RatioPipeline::kMaxDelay);
        CHECK(pipeline.knots().capacity() == static_cast<std::size_t>(RatioPipeline::kMaxDelay) + 2);
    }
    SECTION("two knots at the first sample: the later one starts settled")
    {
        // An empty block's knot, then its successor's at the same sample.
        pipeline.restart();
        pipeline.addKnot(300.0);
        pipeline.addKnot(-50.0);
        CHECK(pipeline.next() == units::ratioFromCents(-50.0));
        CHECK(pipeline.settled());
        // Once a sample has been taken, a knot no longer restarts the glide.
        pipeline.addKnot(400.0);
        for (int i = 0; i < 256 + 10; ++i)
            (void)pipeline.next();
        CHECK(pipeline.target() > -50.0);
        CHECK(pipeline.cents() < pipeline.target());
    }
}

TEST_CASE("Ratio pipeline: slow glides settle where double precision stalls them", "[ratio]")
{
    // With the 1e-9 c test alone, a slow glide to a large value never settles: the increment a (x - y) rounds
    // away a few nanocents short. The glide also snaps at that fixed point, within kStallBoundCents of x and
    // about as soon as the 1e-9 c test would have passed.
    struct Step
    {
        double from;
        double to;
    };
    for (const double fs : {44100.0, 48000.0, 96000.0, 192000.0})
    {
        for (const double glideMs : {275.0, 500.0, 2000.0})
        {
            for (const Step step : {Step{-700.0, 2400.0}, Step{0.0, 1200.0}, Step{2400.0, -2400.0}, Step{0.0, 119.44}})
            {
                TwoPoleGlide glide;
                glide.setCoefficient(TwoPoleGlide::coefficientFor(glideMs, fs));
                glide.reset(step.from);
                const auto limit = static_cast<std::int64_t>(6.0 * glideMs / 1000.0 * fs);
                std::int64_t n = 0;
                double previous = step.from;
                while (n < limit)
                {
                    const double c = glide.next(step.to);
                    ++n;
                    if (glide.settled())
                        break;
                    previous = c;
                }
                CAPTURE(fs, glideMs, step.from, step.to, n, previous - step.to);
                CHECK(glide.settled());
                CHECK(glide.value() == step.to);
                CHECK(std::abs(previous - step.to) < TwoPoleGlide::kStallBoundCents);
                CHECK(static_cast<double>(n) >= 4.5 * glideMs / 1000.0 * fs);
            }
        }
    }

    SECTION("the 1e-9 c test alone stalls at 2000 ms and 48 kHz short of +2400 c")
    {
        const double a = TwoPoleGlide::coefficientFor(2000.0, 48000.0);
        double y1 = -700.0;
        double y2 = -700.0;
        bool settled = false;
        for (int n = 0; n < 2'000'000 && !settled; ++n)
        {
            if (std::abs(2400.0 - y1) < 1e-9 && std::abs(2400.0 - y2) < 1e-9)
                settled = true;
            y1 += a * (2400.0 - y1);
            y2 += a * (y1 - y2);
        }
        CHECK_FALSE(settled);
        CHECK(2400.0 - y2 > 1e-9);
        CHECK(2400.0 - y2 < TwoPoleGlide::kStallBoundCents);
    }
}

TEST_CASE("Ratio pipeline: the glide snaps to its input when both stages are within 1e-9 c", "[ratio]")
{
    TwoPoleGlide glide;
    glide.setCoefficient(TwoPoleGlide::coefficientFor(20.0, 48000.0));
    CHECK(glide.coefficient() == 1.0 - std::exp(-6.0 / 960.0));
    glide.reset(0.0);
    CHECK(glide.settled());
    CHECK(glide.next(5e-10) == 5e-10); // within 1e-9 of both stages: snapped
    CHECK(glide.settled());
    const double moved = glide.next(2e-9); // 1.5e-9 away: filtered
    CHECK_FALSE(glide.settled());
    CHECK(moved > 5e-10);
    CHECK(moved < 2e-9);
}

TEST_CASE("Ratio test support: maxAbsDifference fails on a NaN or a length mismatch", "[ratio]")
{
    // The helper guards exact comparisons such as the model equivalence above, and may be a test's only guard (T2.01
    // reuses it). A plain std::max skips a NaN, because every comparison with NaN is false, and comparing only the
    // overlap passes a truncated run. Both must read as a failure, +infinity, never as a small difference.
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();
    const std::vector<double> run = {1.0, 2.0, 3.0};
    const std::vector<double> none;

    SECTION("finite spans of the same length: the largest difference")
    {
        CHECK(maxAbsDifference(run, run) == 0.0);
        CHECK(maxAbsDifference(run, std::vector<double>{1.0, 2.5, 2.75}) == 0.5);
        CHECK(maxAbsDifference(none, none) == 0.0);
    }
    SECTION("a NaN anywhere, on either side or both")
    {
        for (std::size_t at = 0; at < run.size(); ++at)
        {
            std::vector<double> withNan = run;
            withNan[at] = nan;
            CAPTURE(at);
            CHECK(maxAbsDifference(run, withNan) == inf);
            CHECK(maxAbsDifference(withNan, run) == inf);
            CHECK(maxAbsDifference(withNan, withNan) == inf);
        }
        CHECK(maxAbsDifference(std::vector<double>{1.0, 9.0, nan}, run) == inf); // after a larger finite difference
    }
    SECTION("an infinity anywhere, even the same one on both sides")
    {
        CHECK(maxAbsDifference(std::vector<double>{1.0, inf, 3.0}, run) == inf);
        CHECK(maxAbsDifference(std::vector<double>{inf, 2.0, 3.0}, std::vector<double>{inf, 2.0, 3.0}) == inf);
    }
    SECTION("spans of different lengths, even where they agree on the overlap")
    {
        CHECK(maxAbsDifference(run, std::vector<double>{1.0, 2.0}) == inf);
        CHECK(maxAbsDifference(std::vector<double>{1.0, 2.0}, run) == inf);
        CHECK(maxAbsDifference(run, none) == inf);
        CHECK(maxAbsDifference(none, run) == inf);
    }
}
