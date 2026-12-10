// The fake host's BlockPlan: fixed, FL-like, random and single-sample plans, splits and flush calls.

#include "fakehost/BlockPlan.h"

#include "spool_testaudio/Blocks.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdint>
#include <numeric>
#include <vector>

using namespace spool::fakehost;
namespace ta = spool::testaudio;

namespace
{
    double reviewTempo(std::size_t n)
    {
        if (n <= 24000)
            return 140.0;
        if (n >= 72000)
            return 150.0;
        return 140.0 + 10.0 * static_cast<double>(n - 24000) / 48000.0;
    }

    // 4800 times the review's tempo: a whole number at every sample.
    std::int64_t tempoTimes4800(std::int64_t n)
    {
        if (n <= 24000)
            return 672000;
        if (n >= 72000)
            return 720000;
        return 672000 + (n - 24000);
    }

    // The block edges (the start of every block but the first).
    std::vector<std::int64_t> edges(const std::vector<std::size_t>& sizes)
    {
        std::vector<std::int64_t> out;
        std::int64_t at = 0;
        for (std::size_t i = 0; i + 1 < sizes.size(); ++i)
        {
            at += static_cast<std::int64_t>(sizes[i]);
            out.push_back(at);
        }
        return out;
    }

    std::int64_t sum(const std::vector<std::size_t>& sizes)
    {
        return static_cast<std::int64_t>(std::accumulate(sizes.begin(), sizes.end(), std::size_t{0}));
    }
}

TEST_CASE("selftest.blockplan.FL-like blocks follow the exact ticks of the review's ramp", "[fakehost-self]")
{
    // The DSP review's tempo ramp (DESIGN 7.3) through the Transport. The tick edges are checked with
    // whole numbers: 4800 * tempo(n) is an integer at every sample, and a 96-PPQ tick is 144,000,000
    // of its running sum.
    const auto transport = Transport(48000.0).tempo(140.0).tempoRamp(24000, 72000, 150.0).play();
    const auto plan = BlockPlan::flLike(transport, 124800);
    const auto planEdges = edges(plan.audioBlockSizes());

    std::vector<std::int64_t> exact;
    std::int64_t running = 0;
    std::int64_t previousTick = 0;
    for (std::int64_t m = 1; m < 124800; ++m)
    {
        running += tempoTimes4800(m - 1);
        const std::int64_t tick = running / 144000000;
        if (tick > previousTick || m % 512 == 0)
            exact.push_back(m);
        previousTick = tick;
    }
    CHECK(planEdges == exact);
    CHECK(plan.size() == 851);
    CHECK(plan.audioSamples() == 124800);
    CHECK(plan.maxSamples() == 215);

    // spool_testaudio's flLikeBlocks(), the review's own floating-point model, has the same 851 blocks.
    // Where a tick falls exactly on a sample (every 7th tick at 140 BPM, 13 times here) its rounding puts
    // the edge one sample later.
    const auto reference = edges(ta::flLikeBlocks(124800, 48000.0, reviewTempo, 96, 512));
    REQUIRE(reference.size() == planEdges.size());
    std::size_t ties = 0;
    for (std::size_t i = 0; i < reference.size(); ++i)
    {
        if (reference[i] == planEdges[i])
            continue;
        ++ties;
        CHECK(reference[i] == planEdges[i] + 1);
    }
    CHECK(ties == 13);
}

TEST_CASE("selftest.blockplan.FL-like blocks follow the ticks of the playing transport only", "[fakehost-self]")
{
    // Stopped: buffer edges only. Playing at 140 BPM: 214 or 215 samples a tick.
    const auto stopped = Transport(48000.0).tempo(140.0);
    CHECK(BlockPlan::flLike(stopped, 4096).audioBlockSizes() == std::vector<std::size_t>(8, 512));

    const auto playing = Transport(48000.0).tempo(140.0).play();
    const auto ticks = BlockPlan::flLike(playing, 48000, 96, 0).audioBlockSizes();
    for (std::size_t i = 0; i + 1 < ticks.size(); ++i)
        REQUIRE((ticks[i] == 214 || ticks[i] == 215));
}

TEST_CASE("selftest.blockplan.FL-like blocks split at jumps unless asked not to", "[fakehost-self]")
{
    // A 2-beat loop at 120 BPM wraps at sample 48000; the seek to beat 1 at 50500 makes the next wrap
    // fall at 74500, on no buffer edge (the buffer is 1000 samples and there are no ticks).
    const auto transport = Transport(48000.0).tempo(120.0).loop(0.0, 2.0).seek(50500, 1.0).play();
    const auto split = BlockPlan::flLike(transport, 100000, 0, 1000);
    std::vector<std::int64_t> starts{0};
    for (std::size_t size : split.audioBlockSizes())
        starts.push_back(starts.back() + static_cast<std::int64_t>(size));
    CHECK(std::find(starts.begin(), starts.end(), 50500) != starts.end());  // the seek
    const auto wrap = transport.jumps(1, 100000).back();
    CHECK(wrap.kind == Jump::Wrap);
    CHECK(std::find(starts.begin(), starts.end(), wrap.sample) != starts.end());

    const auto unsplit = BlockPlan::flLike(transport, 100000, 0, 1000, false);
    CHECK(unsplit.audioBlockSizes() == std::vector<std::size_t>(100, 1000));
}

TEST_CASE("selftest.blockplan.plans keep their totals", "[fakehost-self]")
{
    CHECK(BlockPlan::fixed(1000, 300).audioBlockSizes() == std::vector<std::size_t>{300, 300, 300, 100});
    CHECK(BlockPlan::singleSamples(5).audioBlockSizes() == std::vector<std::size_t>(5, 1));
    const auto random = BlockPlan::random(100000, 1, 2048, 42);
    CHECK(random.audioSamples() == 100000);
    CHECK(random.maxSamples() <= 2048);
    CHECK(BlockPlan::random(100000, 1, 2048, 42).audioBlockSizes() == random.audioBlockSizes());

    auto split = BlockPlan::fixed(512000, 512);
    split.withRandomSplits(0.25, 7);
    CHECK(sum(split.audioBlockSizes()) == 512000);
    CHECK(split.size() > 1000);
    CHECK(split.audioBlockSizes() == ta::withRandomSplits(ta::fixedBlocks(512000, 512), 0.25, 7));

    auto at = BlockPlan::fixed(1000, 500);
    const std::vector<std::int64_t> positions{100, 500, 700};
    at.splitAt(positions);
    CHECK(at.audioBlockSizes() == std::vector<std::size_t>{100, 400, 200, 300});
}

TEST_CASE("selftest.blockplan.flush calls", "[fakehost-self]")
{
    auto plan = BlockPlan::fixed(1024, 256);
    plan.flushEvery(2);
    REQUIRE(plan.size() == 6);
    CHECK(plan.calls()[2].kind == CallKind::Flush);
    CHECK(plan.calls()[5].kind == CallKind::Flush);
    CHECK(plan.audioSamples() == 1024);
    CHECK(plan.audioBlocks() == 4);

    plan.insert(0, {CallKind::NoBuses, 128}).insert(1, {CallKind::EmptyWithBuses, 99});
    CHECK(plan.calls()[0].kind == CallKind::NoBuses);
    CHECK(plan.calls()[0].samples == 128);
    CHECK(plan.calls()[1].samples == 0);  // an empty call has no samples whatever it is given
    CHECK(plan.audioSamples() == 1024);

    // Random splits leave the flush calls where they are.
    plan.withRandomSplits(1.0, 3);
    CHECK(plan.audioSamples() == 1024);
    CHECK(plan.calls()[0].kind == CallKind::NoBuses);
    CHECK(std::count_if(plan.calls().begin(), plan.calls().end(),
                        [](const PlannedCall& c) { return c.kind == CallKind::Flush; }) == 2);

    CHECK_THROWS(BlockPlan::fixed(100, 10).flushEvery(0));
    CHECK_THROWS(BlockPlan::fixed(100, 10).flushEvery(1, CallKind::NoBuses));
    CHECK(BlockPlan::fixed(1024, 256).repeat(3).audioSamples() == 3072);
}
