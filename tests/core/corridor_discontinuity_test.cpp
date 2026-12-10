// The ratio pipeline's discontinuity rule in the Deck engine (DESIGN 7.3 and 6.6.5; a follow-up of T1.07). 7.3: at a
// discontinuity "earlier knots are dropped; the new value is a step". The Deck's discontinuities are a transport start,
// a seek (confirmed by the block after the jump, 6.6.5) and a host reset or a gap in calls (DeckControls::discontinuity).
// A speed change that arrives with one of them acts from that sample on; through the knots' line it would wait until
// the knot before the change is read, D samples late (D = the prepared maximum block): 1,985 samples, 41 ms, here. A
// speed change without a discontinuity still glides through the knots exactly as before.
//   - Per sample (one-sample blocks), the requested rate is exactly what a RatioPipeline set up as the engine sets up its
//     own gives with stepTo at the discontinuity and addKnot everywhere else, and the lag is its integral.
//   - Over the five partitions of 13.4 #2 the output is the same bit for bit, the requested rate keeps its old value
//     on the sample before the discontinuity and has left it on the discontinuity's own sample, and process()
//     allocates nothing.
// A seek's step comes at the first sample of the block that confirms it; Session::seekBlock makes that the same sample
// in every partition.

#include "deck_harness.h"

#include "spool_core/CorridorEngine.h"
#include "spool_core/RatioPipeline.h"
#include "spool_core/Units.h"

#include "spool_testaudio/Blocks.h"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <set>
#include <span>
#include <vector>

using namespace spool;
using namespace spool::test::deck;

namespace
{
    const double kSlow = units::centsFromRatio(14.0 / 15.0); // 150 -> 140 BPM
    constexpr double kHalf = -1200.0;                         // half speed
    constexpr std::size_t kDelay = 2048;                       // D: Session::maxBlock

    std::size_t seconds(double s)
    {
        return static_cast<std::size_t>(std::llround(s * kFs));
    }

    // The speed the session asks for at sample n: speed0, then each change from its sample on (in order).
    double speedAt(const Session& s, std::size_t n)
    {
        double speed = s.speed0;
        for (const auto& e : s.speeds)
            if (e.sample <= n)
                speed = e.value;
        return speed;
    }

    // One rate per sample from a RatioPipeline set up as CorridorEngine::prepare sets up its own (the Deck's range
    // 0.25 .. 2, the session's Glide, D = the session's maximum block), given the session's speed at each block's first
    // sample: by stepTo at the samples in `steps`, by addKnot everywhere else.
    std::vector<double> pipelineRates(const Session& s, std::span<const std::size_t> blocks,
                                      const std::set<std::size_t>& steps)
    {
        RatioPipeline pipeline;
        pipeline.setRange(CorridorEngine::kMinRatio, CorridorEngine::kMaxRatio);
        pipeline.setGlideMs(s.glideMs);
        pipeline.prepare(s.fs, s.maxBlock);
        std::vector<double> rates;
        rates.reserve(s.frames);
        std::size_t start = 0;
        for (const std::size_t frames : blocks)
        {
            if (steps.contains(start))
                pipeline.stepTo(speedAt(s, start));
            else
                pipeline.addKnot(speedAt(s, start));
            for (std::size_t k = 0; k < frames; ++k)
                rates.push_back(pipeline.next());
            start += frames;
        }
        return rates;
    }

    // What the head does at the rates from `rest` on, where it sits at rest: the lag is the integral of 1 - r.
    double lagFrom(const std::vector<double>& rates, std::size_t rest)
    {
        double lag = 0.0;
        for (std::size_t n = rest; n < rates.size(); ++n)
            lag += 1.0 - rates[n];
        return lag;
    }

    struct PerSample
    {
        std::vector<double> expected;  // the reference's rate per sample
        std::size_t wrong = 0;         // samples whose requested rate is not the reference's
        std::size_t firstWrong = kNone;
        std::size_t firstMove = kNone; // the first sample from `from` on whose requested rate is not `before`
        double lag = 0.0;              // the engine's lag after the last sample
    };

    // The session over one-sample blocks (runPerSample), against pipelineRates with stepTo at `steps`. Each trace
    // entry is one block; its requestedRate is that of the block's last sample.
    PerSample perSample(const Session& s, const Stereo& in, const std::set<std::size_t>& steps, std::size_t from,
                        double before)
    {
        const Result r = runPerSample(s, in);
        const std::vector<std::size_t> blocks = aligned(s, spool::testaudio::fixedBlocks(s.frames, 1));
        PerSample out;
        out.expected = pipelineRates(s, blocks, steps);
        for (const Trace& t : r.trace)
        {
            const std::size_t n = t.end - 1;
            if (t.requestedRate != out.expected[n] && out.wrong++ == 0)
                out.firstWrong = n;
            if (n >= from && out.firstMove == kNone && t.requestedRate != before)
                out.firstMove = n;
        }
        out.lag = r.last().lag;
        return out;
    }

    // The five partitions of 13.4 #2: the same output bit for bit, the requested rate `before` on the sample before
    // `at` and below it on `at` itself (the session records at `at` and has a probe at at + 1), no allocation.
    // Returns the first partition's run.
    Result checkPartitions(const Session& s, const Stereo& in, std::size_t at, double before)
    {
        std::vector<Result> results;
        for (const auto& blocks : fivePartitions(s))
            results.push_back(run(s, in, blocks));
        const Result& first = results.front();
        for (std::size_t i = 0; i < results.size(); ++i)
        {
            INFO(partitionName(i));
            const Result& r = results[i];
            CHECK(r.at(at).requestedRate == before);    // sample at - 1
            CHECK(r.at(at + 1).requestedRate < before); // sample at
            CHECK(r.allocations == 0);
            CHECK(r.last().wallViolations == 0);
            CHECK(firstDifference(r.out, first.out) == kNone);
            CHECK(r.finalPosition == first.finalPosition);
            CHECK(r.last().lag == first.last().lag);
        }
        return results.front();
    }
}

TEST_CASE("Corridor: a speed change with a transport start is a step at the start", "[corridor][discontinuity]")
{
    // Stopped at speed 0, half speed arrives with the start (a typed speed, or the host's automation at the start
    // position). The knots before the start are dropped, so the head leaves rest along the glide's step response from
    // the start sample on. Through the knots' line the rate would stay 1.0 until S - 64 + D + 1.
    const std::size_t S = seconds(0.5);
    Session s;
    s.frames = seconds(1.5);
    s.ringSeconds = 10.0;
    s.playing0 = false;
    s.transport = {{S, true}};
    s.speeds = {{S, kHalf}};
    s.probes = {S + 1};
    const Stereo in = noise(s.frames, 41);

    const PerSample p = perSample(s, in, {S}, S, 1.0);
    INFO("the requested rate first leaves 1.0 at sample " << p.firstMove << " (the start is at " << S << ")");
    INFO("first sample off the stepped pipeline: " << p.firstWrong);
    CHECK(p.firstMove == S);
    CHECK(p.wrong == 0);
    CHECK(std::abs(p.lag - lagFrom(p.expected, S)) < 1e-6);

    checkPartitions(s, in, S, 1.0);
}

TEST_CASE("Corridor: a speed change with a host reset is a step at the reset", "[corridor][discontinuity]")
{
    // A host reset or a gap in calls (DeckControls::discontinuity) is a seek at once (6.6.5), and a discontinuity for
    // the knots: playing at speed 0, half speed arriving with it acts from the reset's sample.
    const std::size_t R = seconds(0.5);
    Session s;
    s.frames = seconds(1.5);
    s.ringSeconds = 10.0;
    s.resets = {R};
    s.speeds = {{R, kHalf}};
    s.probes = {R + 1};
    const Stereo in = noise(s.frames, 42);

    const PerSample p = perSample(s, in, {R}, R, 1.0);
    INFO("the requested rate first leaves 1.0 at sample " << p.firstMove << " (the reset is at " << R << ")");
    INFO("first sample off the stepped pipeline: " << p.firstWrong);
    CHECK(p.firstMove == R);
    CHECK(p.wrong == 0);
    CHECK(std::abs(p.lag - lagFrom(p.expected, R)) < 1e-6);

    checkPartitions(s, in, R, 1.0);
}

TEST_CASE("Corridor: a speed change with a confirmed seek is a step where the seek is confirmed", "[corridor][discontinuity][seek]")
{
    // The host jumps 64 beats at J and delivers the speed of the new position with the jump. The jump is a seek once
    // the next block carries on from it (6.6.5); that block, here 256 samples later in every partition, is where the
    // engine learns it, resyncs, drops the knots and steps the speed. Before it the knot at J sits in the line like any
    // other, D samples away, so the jump block still plays the old rate.
    const std::size_t J = seconds(0.5);
    const std::size_t confirmed = J + 256;
    Session s;
    s.frames = seconds(1.5);
    s.ringSeconds = 10.0;
    s.seeks = {{J, 64.0}};
    s.seekBlock = 256;
    s.speeds = {{J, kHalf}};
    s.probes = {confirmed + 1};

    SECTION("from rest at speed 0")
    {
        const Stereo in = noise(s.frames, 43);
        const PerSample p = perSample(s, in, {confirmed}, J, 1.0);
        INFO("the requested rate first leaves 1.0 at sample " << p.firstMove << " (the seek is confirmed at "
                                                              << confirmed << ")");
        INFO("first sample off the stepped pipeline: " << p.firstWrong);
        CHECK(p.firstMove == confirmed);
        CHECK(p.wrong == 0);
        CHECK(std::abs(p.lag - lagFrom(p.expected, confirmed)) < 1e-6);

        const Result r = checkPartitions(s, in, confirmed, 1.0);
        CHECK(r.at(confirmed).seeks == 0);
        CHECK(r.at(confirmed + 1).seeks == 1);
        CHECK(r.at(confirmed + 1).lastDiscontinuity == static_cast<std::int64_t>(J));
    }

    SECTION("with a backlog: the resync and the step together")
    {
        // Behind at 14/15 for 0.5 s; the seek resyncs the head to rest behind the crossfade, and the head leaves rest
        // at the stepped rate.
        s.speed0 = kSlow;
        const double slow = units::ratioFromCents(kSlow);
        const Stereo in = noise(s.frames, 44);
        const PerSample p = perSample(s, in, {confirmed}, J, slow);
        INFO("the requested rate first leaves 14/15 at sample " << p.firstMove << " (the seek is confirmed at "
                                                                << confirmed << ")");
        INFO("first sample off the stepped pipeline: " << p.firstWrong);
        CHECK(p.firstMove == confirmed);
        CHECK(p.wrong == 0);
        CHECK(std::abs(p.lag - lagFrom(p.expected, confirmed)) < 1e-6);

        const Result r = checkPartitions(s, in, confirmed, slow);
        CHECK(r.at(confirmed).state == CorridorState::Behind);
        CHECK(r.at(confirmed + 1).seeks == 1);
        CHECK(r.at(confirmed + 1).crossfading);
    }
}

TEST_CASE("Corridor: a stop is not a discontinuity; the start after it is", "[corridor][discontinuity]")
{
    // A stop is not a discontinuity (CorridorEngine.h): half speed arriving with a stop at E goes into the knots' line
    // like any other change, D samples late, and the head plays 1.00x while stopped. The transport starts again at
    // E + 1000, before that knot is read (E - 64 + D + 1), and the start is the discontinuity: the knots are dropped
    // there and the speed steps, so the requested rate stays 1.0 through the stop and leaves it at the start sample.
    // Were the stop a step too, the rate would leave 1.0 at E and the restarted head would already be gliding.
    const std::size_t E = seconds(0.5);
    const std::size_t restart = E + 1000;
    Session s;
    s.frames = seconds(1.5);
    s.ringSeconds = 10.0;
    s.transport = {{E, false}, {restart, true}};
    s.speeds = {{E, kHalf}};
    s.probes = {restart + 1};
    const Stereo in = noise(s.frames, 46);
    REQUIRE(restart < E - kSpeedGuard + kDelay + 1);

    const PerSample p = perSample(s, in, {restart}, E, 1.0);
    INFO("the requested rate first leaves 1.0 at sample " << p.firstMove << " (stopped at " << E
                                                          << ", started again at " << restart << ")");
    INFO("first sample off the pipeline stepped at the start only: " << p.firstWrong);
    CHECK(p.firstMove == restart);
    CHECK(p.wrong == 0);
    CHECK(std::abs(p.lag - lagFrom(p.expected, restart)) < 1e-6);

    checkPartitions(s, in, restart, 1.0);
}

TEST_CASE("Corridor: a speed change without a discontinuity still glides through the knots", "[corridor][discontinuity]")
{
    // 7.3: a block's speed is a knot at its first sample, read D samples late through the straight line between knots.
    // Playing at speed 0, half speed from S: the harness's common block puts the knot before the change at S - 64, so
    // the requested rate is 1.0 up to S - 64 + D and leaves it on the next sample, in every partition, and follows the
    // knots (addKnot only) sample for sample.
    const std::size_t S = seconds(0.5);
    const std::size_t leaves = S - kSpeedGuard + kDelay + 1;
    Session s;
    s.frames = seconds(1.5);
    s.ringSeconds = 10.0;
    s.speeds = {{S, kHalf}};
    s.probes = {leaves, leaves + 1};
    const Stereo in = noise(s.frames, 45);
    REQUIRE(static_cast<std::size_t>(s.maxBlock) == kDelay);

    const PerSample p = perSample(s, in, {}, S, 1.0);
    INFO("the requested rate first leaves 1.0 at sample " << p.firstMove);
    INFO("first sample off the knots' line: " << p.firstWrong);
    CHECK(p.firstMove == leaves);
    CHECK(p.firstMove - S == 1985);
    CHECK(p.wrong == 0);
    CHECK(std::abs(p.lag - lagFrom(p.expected, 0)) < 1e-6);

    checkPartitions(s, in, leaves, 1.0);
}
