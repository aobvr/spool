// The Deck engine and the host's transport (T1.07; DESIGN 6.6.1, 6.6.2, 6.6.5, 13.3 "Corridor", 13.4 #9 and #15):
//   - the resting lag d0: L_D + LA playing in real time; offline L_D, or L_D + LA while the lookahead is reported
//     (T3.03, FL 26.2 M5); L_D stopped unless the lookahead is reported; a lookahead change waits for a stop;
//   - a lookahead bank lasts LA / (r - 1) minus the sag, within one sample, from the first note after the start's
//     silence (T3.03, 6.6.2);
//   - seeks: max(10 ms, 2.5 ticks), persisting into the next block; tick-quantised PPQ at 60 BPM fakes none; a
//     one-block glitch is none; the host's loop wrap is none; a seek resyncs, and after the fade nothing older than
//     wD - d0 is heard; a host reset is a seek at once;
//   - a stop fades out over 10 ms and flushes to rest; play then starts from rest.

#include "deck_harness.h"

#include "spool_core/CorridorEngine.h"
#include "spool_core/Units.h"

#include "spool_testaudio/Blocks.h"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstddef>
#include <cstdint>

using namespace spool;
using namespace spool::test::deck;

namespace
{
    const double kSlow = units::centsFromRatio(14.0 / 15.0);
    const double kFast = units::centsFromRatio(15.0 / 14.0);

    std::size_t seconds(double s)
    {
        return static_cast<std::size_t>(std::llround(s * kFs));
    }

    CorridorEngine& lengths()
    {
        static CorridorEngine engine;
        static const bool prepared = (engine.prepare(kFs, 512), true);
        (void)prepared;
        return engine;
    }
}

TEST_CASE("Corridor: the resting lag follows the offline and stopped rules", "[corridor][transport]")
{
    // 6.6.1: d0 = L_D + LA * fs playing in real time; in an offline render L_D while the lookahead is not reported and
    // L_D + LA while it is, because FL trims exactly the reported latency from the export's head [FL 26.2 M5]; L_D while
    // stopped unless the lookahead is reported, then L_D + LA.
    Session s;
    s.frames = seconds(2.0);
    s.playing0 = false;
    s.transport = {{seconds(1.0), true}};
    s.lookahead0 = 0.5;
    s.probes = {seconds(0.5), seconds(1.5)};
    const Stereo in = noise(s.frames, 21);
    const auto blocks = spool::testaudio::fixedBlocks(s.frames, 512);
    const std::int64_t la = seconds(0.5);

    SECTION("real time, lookahead not reported")
    {
        const Result r = run(s, in, blocks);
        CHECK(r.at(seconds(0.5)).restLag == CorridorEngine::kLatency);
        CHECK(r.at(seconds(1.5)).restLag == CorridorEngine::kLatency + la);
    }
    SECTION("real time, lookahead reported")
    {
        s.report = true;
        const Result r = run(s, in, blocks);
        CHECK(r.at(seconds(0.5)).restLag == CorridorEngine::kLatency + la);
        CHECK(r.at(seconds(1.5)).restLag == CorridorEngine::kLatency + la);
    }
    SECTION("offline, lookahead not reported")
    {
        s.offline = true;
        const Result r = run(s, in, blocks);
        CHECK(r.at(seconds(1.5)).restLag == CorridorEngine::kLatency);
    }
    SECTION("offline, lookahead reported")
    {
        s.offline = true;
        s.report = true;
        const Result r = run(s, in, blocks);
        CHECK(r.at(seconds(1.5)).restLag == CorridorEngine::kLatency + la);
    }
}

TEST_CASE("Corridor: a lookahead change while playing waits for the transport to stop", "[corridor][transport]")
{
    // 6.6.2: "A change is applied only while the transport is stopped; otherwise the window shows it as PENDING."
    Session s;
    s.frames = seconds(4.0);
    s.lookaheads = {{seconds(1.0), 0.25}};
    s.transport = {{seconds(2.0), false}, {seconds(3.0), true}};
    s.probes = {seconds(1.5), seconds(2.5), seconds(3.5)};
    const Stereo in = noise(s.frames, 22);
    const Result r = run(s, in, spool::testaudio::fixedBlocks(s.frames, 512));

    CHECK(r.at(seconds(1.5)).lookaheadPending);
    CHECK(r.at(seconds(1.5)).restLag == CorridorEngine::kLatency);
    CHECK_FALSE(r.at(seconds(2.5)).lookaheadPending);
    CHECK(r.at(seconds(2.5)).restLag == CorridorEngine::kLatency); // stopped, not reported
    CHECK(r.at(seconds(3.5)).restLag == CorridorEngine::kLatency + static_cast<std::int64_t>(seconds(0.25)));
}

TEST_CASE("Corridor: a lookahead bank lasts LA over r minus 1 minus the sag within one sample", "[corridor][transport]")
{
    // 13.3 "Corridor" and 4.1: at 140 -> 150 a bank of 0.5 s lasts 7.0 s. After the start the output is silent for
    // L_D + LA while the bank fills (6.6.2, T3.03); from the first note the speed-up runs at r while the bank lasts, and
    // the sag takes the last (r - 1) T / 2 of it, so the sag starts LA / (r - 1) - T / 2 after the first note.
    Session s;
    s.frames = seconds(8.0);
    s.playing0 = false;
    s.transport = {{4800, true}};
    s.lookahead0 = 0.5;
    s.speed0 = kFast;
    const Stereo in = noise(s.frames, 23);

    SECTION("real time")
    {
        const Result r = run(s, in, spool::testaudio::fixedBlocks(s.frames, 512));
        const double rate = units::ratioFromCents(kFast);
        const std::int64_t firstNote = 4800 + CorridorEngine::kLatency + 24000;
        const double expected = 24000.0 / (rate - 1.0) - static_cast<double>(lengths().sagLength()) / 2.0;
        const CorridorStatus& st = r.last();
        REQUIRE(st.sags == 1);
        INFO("sag after " << (st.sagStartedAt - firstNote) << " samples from the first note, expected " << expected);
        CHECK(std::abs(static_cast<double>(st.sagStartedAt - firstNote) - expected) <= 1.0);
        CHECK(st.state == CorridorState::Starved);
        CHECK(st.bank == 0.0);
        CHECK(st.restLag == CorridorEngine::kLatency + 24000);
        CHECK(st.wallViolations == 0);
    }

    SECTION("offline: no lookahead, so nothing is banked")
    {
        s.offline = true;
        const Result r = run(s, in, spool::testaudio::fixedBlocks(s.frames, 512));
        CHECK(r.last().sags == 0);
        CHECK(r.last().sagStartedAt == -1);
        CHECK(r.last().state == CorridorState::Starved);
        CHECK(r.last().restLag == CorridorEngine::kLatency);
        CHECK(firstDifference(r.out, delayed(in, CorridorEngine::kLatency), 4800) == kNone);
    }
}

TEST_CASE("Corridor: tick-quantised PPQ does not fake a seek", "[corridor][transport][seek]")
{
    // 6.6.5 [rev-dsp F18]: one 96-PPQ tick is 10.4 ms at 60 BPM, so a 10 ms threshold alone would see seeks
    // everywhere if the host reports PPQ on its tick grid. The threshold is max(10 ms, 2.5 ticks).
    for (const double bpm : {60.0, 140.0, 200.0})
    {
        INFO(bpm << " BPM");
        Session s;
        s.frames = seconds(30.0);
        s.bpm = bpm;
        s.quantisePpq = true;
        s.speed0 = kSlow;
        const Stereo in = noise(s.frames, 24);
        const auto blocks = spool::testaudio::flLikeBlocks(s.frames, kFs, [bpm](std::size_t) { return bpm; }, 96, 512);
        const Result r = run(s, in, blocks);
        CHECK(r.last().seeks == 0);
        CHECK(r.last().state == CorridorState::Behind);
        CHECK(std::abs(r.last().lag - static_cast<double>(s.frames) / 15.0) < 1.0);
    }
}

TEST_CASE("Corridor: a seek resyncs to rest and nothing older than wD minus d0 is heard after the fade", "[corridor][transport][seek]")
{
    // 13.4 #9 at core level. Half speed builds a backlog; at S the host jumps 8 beats; the jump persists into the
    // next block, so the head resyncs there behind the fast-attack crossfade, with wD = S. The input is silent
    // from S - d0 on, so once the fade is over every sample read is silence: the output is exactly zero.
    const std::size_t S = seconds(2.0);
    Session s;
    s.frames = seconds(4.0);
    s.speed0 = -1200.0;
    s.seeks = {{S, 50.0}};
    s.probes = {S + 1024, seconds(3.5)};
    Stereo in = noise(s.frames, 25);
    for (std::size_t n = S - CorridorEngine::kLatency; n < s.frames; ++n)
    {
        in.left[n] = 0.0f;
        in.right[n] = 0.0f;
    }
    const auto blocks = spool::testaudio::fixedBlocks(s.frames, 512);
    const Result r = run(s, in, blocks);

    // The block after S's (S = 96,000 is mid-block in the 512 grid, so its block ends at 96,256) confirms it.
    const std::size_t confirmed = 96256;
    CHECK(r.at(S + 1024).seeks == 1);
    CHECK(r.at(S + 1024).lastDiscontinuity == static_cast<std::int64_t>(S));
    CHECK(powerDb(r.out, S - 9600, S) > -20.0);           // the backlog was playing
    const auto fadeEnd = confirmed + static_cast<std::size_t>(lengths().resyncOutLength());
    std::size_t nonZero = 0;
    for (std::size_t n = fadeEnd; n < s.frames; ++n)
        if (r.out.left[n] != 0.0f || r.out.right[n] != 0.0f)
            ++nonZero;
    CHECK(nonZero == 0);
    CHECK(r.at(seconds(3.5)).state == CorridorState::Behind);
    CHECK(std::abs(r.at(seconds(3.5)).lag - 0.5 * static_cast<double>(seconds(3.5) - confirmed)) < 1.0);
    CHECK(r.last().wallViolations == 0);
}

TEST_CASE("Corridor: a start reads back to wD minus d0 and no further", "[corridor][transport]")
{
    // 6.6.1 and 6.6.5 [rev-dsp F18]: at a transport start the head sits at d0 and may read the d0 samples before wD
    // (the delayed input THRU plays too), never older ones. At half speed the kernel reaches 35 samples behind the
    // head, so without the rule the first outputs would carry the tails of the audio before wD - d0. That audio is
    // noise and everything from wD - d0 on is silence, so the output from the start on must be exactly zero.
    const std::size_t S = seconds(1.0);
    Session s;
    s.frames = seconds(1.5);
    s.playing0 = false;
    s.transport = {{S, true}};
    s.speed0 = -1200.0;
    s.probes = {S + 512};
    Stereo in = noise(s.frames, 30);
    for (std::size_t n = S - CorridorEngine::kLatency; n < s.frames; ++n)
    {
        in.left[n] = 0.0f;
        in.right[n] = 0.0f;
    }
    const Result r = run(s, in, spool::testaudio::fixedBlocks(s.frames, 512));

    CHECK(firstDifference(r.out, delayed(in, CorridorEngine::kLatency), 0, S) == kNone); // stopped: 1.00x
    std::size_t nonZero = 0;
    for (std::size_t n = S; n < s.frames; ++n)
        if (r.out.left[n] != 0.0f || r.out.right[n] != 0.0f)
            ++nonZero;
    CHECK(nonZero == 0);
    CHECK(r.at(S + 512).lastDiscontinuity == static_cast<std::int64_t>(S));
    CHECK(r.at(S + 512).floorReads > 0);
    CHECK(r.at(S + 512).state == CorridorState::Behind);
}

TEST_CASE("Corridor: a one-block PPQ glitch is not a seek", "[corridor][transport][seek]")
{
    // The mismatch must persist into the next block: a host that reports one wrong position and then carries on
    // from the old one has not seeked.
    Session s;
    s.frames = seconds(3.0);
    s.speed0 = kSlow;
    s.glitches = {{seconds(1.0), 512, 8.0}, {seconds(2.0), 512, -3.0}};
    const Stereo in = noise(s.frames, 26);
    const Result r = run(s, in, spool::testaudio::fixedBlocks(s.frames, 512));
    CHECK(r.last().seeks == 0);
    CHECK(std::abs(r.last().lag - static_cast<double>(s.frames) / 15.0) < 1.0);
}

TEST_CASE("Corridor: a one-block PPQ glitch just before the host's loop wrap is not a seek", "[corridor][transport][seek]")
{
    // 6.6.5: the glitch block (+3 beats) is held; the next block is the host's wrap, which the tag table measures from
    // the glitched position, so it is no loop wrap there. Folded through the host's loop points the old trajectory still
    // meets it, as in MS1: the glitch stays a glitch, and the slow-down keeps its lag. 4 bars at 140 BPM, fixed
    // 512-sample blocks: the wrap at 329,142.857 falls inside the block that starts at 328,704, the glitch block.
    Session s;
    s.frames = seconds(12.0);
    s.loop = true;
    s.loopStart = 0.0;
    s.loopEnd = 16.0;
    s.speed0 = kSlow;
    const std::size_t glitchAt = (std::size_t{329143} / 512) * 512;
    s.glitches = {{glitchAt, 512, 3.0}};
    const Stereo in = noise(s.frames, 32);
    const Result r = run(s, in, spool::testaudio::fixedBlocks(s.frames, 512));
    CHECK(r.last().seeks == 0);
    CHECK(std::abs(r.last().lag - static_cast<double>(s.frames) / 15.0) < 1.0);
}

TEST_CASE("Corridor: the host's loop wrap is not a seek", "[corridor][transport][seek]")
{
    // 6.6.5: a PPQ jump that is the known loop wrap is not a seek. In MS1 the loop is known from the host's loop
    // points (the observed wraps of 6.6.4 come with the loop tracker in MS3).
    Session s;
    s.frames = seconds(20.0);
    s.loop = true;
    s.loopStart = 0.0;
    s.loopEnd = 16.0; // 4 bars at 140 BPM: 6.857 s
    s.speed0 = kSlow;
    const Stereo in = noise(s.frames, 27);
    const auto blocks = spool::testaudio::flLikeBlocks(s.frames, kFs, [](std::size_t) { return 140.0; }, 96, 512);
    const Result r = run(s, in, blocks);
    CHECK(r.last().seeks == 0);
    CHECK(std::abs(r.last().lag - static_cast<double>(s.frames) / 15.0) < 1.0);
}

TEST_CASE("Corridor: a host reset is a seek at once", "[corridor][transport][seek]")
{
    // 6.6.5: "A reset from the host, or a gap in process calls: treated as a seek."
    Session s;
    s.frames = seconds(2.0);
    s.speed0 = kSlow;
    s.resets = {seconds(1.0)};
    s.probes = {seconds(1.0) + 64};
    const Stereo in = noise(s.frames, 28);
    const Result r = run(s, in, spool::testaudio::fixedBlocks(s.frames, 64));
    const CorridorStatus& st = r.at(seconds(1.0) + 64);
    CHECK(st.seeks == 1);
    CHECK(st.lastDiscontinuity == static_cast<std::int64_t>(seconds(1.0)));
    CHECK(st.crossfading);
    CHECK(st.lag < 64.0 / 15.0 + 1.0);
}

TEST_CASE("Corridor: a stop fades out over 10 ms and flushes to rest", "[corridor][transport]")
{
    // 6.6.5: "Transport stop: 10 ms fade, flush, STOPPED." While stopped the Deck plays the input at 1.00x, so
    // after the fade the output is the 66-sample delay again; wD moves to the stop. Play then starts from rest.
    const std::size_t stop = seconds(1.5);
    const std::size_t start = seconds(2.0);
    Session s;
    s.frames = seconds(3.0);
    s.speed0 = -1200.0;
    s.transport = {{stop, false}, {start, true}};
    s.probes = {stop + 4800, start + 2400};
    const Stereo in = noise(s.frames, 29);
    const Result r = run(s, in, spool::testaudio::fixedBlocks(s.frames, 512));

    const auto fade = static_cast<std::size_t>(lengths().stopFadeLength());
    CHECK(fade == 480);
    const CorridorStatus& stopped = r.at(stop + 4800);
    CHECK(stopped.state == CorridorState::Stopped);
    CHECK(stopped.lag == 0.0);
    CHECK(stopped.playedRate == 1.0);
    CHECK(stopped.lastDiscontinuity == static_cast<std::int64_t>(stop));
    CHECK(stopped.stops == 1);
    CHECK(firstDifference(r.out, delayed(in, CorridorEngine::kLatency), stop + fade, start) == kNone);

    const CorridorStatus& again = r.at(start + 2400);
    CHECK(again.state == CorridorState::Behind);
    CHECK(again.starts == 2);
    CHECK(again.lastDiscontinuity == static_cast<std::int64_t>(start));
    CHECK(std::abs(again.lag - 1200.0) < 1.0); // 2,400 samples at half speed from rest
    CHECK(r.last().wallViolations == 0);
}
