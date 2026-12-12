// Gestures in the Deck engine (T3.04; DESIGN 6.7, 6.6.3 GESTURE and RETURNING, 7.4, 13.3 "Gesture planner", 13.4 #7
// and #8 at core level):
//   - stop, hold and start with a bank of at least r T / 2 lands exactly: from the landing on the output is what it would
//     have been without the gesture, bit for bit (at unity: the input d0 late);
//   - with nothing banked the start ends r T / 2 late (HOLDING), and Return takes over on the next bar as heard;
//   - offline, moves are planned from the offline d0: L_D unless the lookahead is reported (M5);
//   - the dip returns exactly after (1 - x) of its length, with nothing dropped, never reading unwritten input;
//   - Return waits for the next beat or bar as heard, or for the loop's wrap before it; OFF acts at once;
//   - a 1-sample trigger pulse (a press and release between two blocks) is not lost;
//   - bend, relocations ending a move, the outgoing voice's gain, block-partition independence, no allocation.

#include "deck_harness.h"

#include "spool_core/CorridorEngine.h"
#include "spool_core/GesturePlan.h"
#include "spool_core/Units.h"

#include "spool_testaudio/Blocks.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>

using namespace spool;
using namespace spool::test::deck;

namespace
{
    const double kSlow = units::centsFromRatio(14.0 / 15.0);
    const double kFast = units::centsFromRatio(15.0 / 14.0);
    constexpr double kBpm = 140.0;              // the harness's host
    constexpr double kPerSample = kBpm / 60.0 / kFs;
    constexpr std::size_t kRamp = 24000;        // 500 ms, the default stop and start times
    constexpr std::int64_t kResyncOut = 576;    // the fast-attack crossfade's 12 ms

    std::size_t seconds(double s)
    {
        return static_cast<std::size_t>(std::llround(s * kFs));
    }

    // The first sample whose PPQ (from 0 at sample 0, at 140 BPM) reaches `beats`, as the tag table finds it.
    std::int64_t sampleOfBeat(double beats)
    {
        auto s = static_cast<std::int64_t>(std::floor(beats / kPerSample));
        while (static_cast<double>(s) * kPerSample < beats - GesturePlan::kGridTolerance)
            ++s;
        while (s > 0 && static_cast<double>(s - 1) * kPerSample >= beats - GesturePlan::kGridTolerance)
            --s;
        return s;
    }

    double ppqOf(std::int64_t sample)
    {
        return static_cast<double>(sample) * kPerSample;
    }

    // The same session with every gesture taken out: steady playback.
    Session withoutGestures(Session s)
    {
        s.stopLevels.clear();
        s.stopPulses.clear();
        s.dipPresses.clear();
        s.returnPresses.clear();
        s.bends.clear();
        return s;
    }

    std::size_t at(std::int64_t n)
    {
        return static_cast<std::size_t>(n);
    }
}

TEST_CASE("Gestures: state and move names", "[gesture][t304]")
{
    CHECK(std::string(toString(CorridorState::Gesture)) == "GESTURE");
    CHECK(std::string(toString(CorridorState::Returning)) == "RETURNING");
    CHECK(std::string(toString(GestureKind::None)).empty());
    CHECK(std::string(toString(GestureKind::Stop)) == "STOP");
    CHECK(std::string(toString(GestureKind::Stopped)) == "STOPPED");
    CHECK(std::string(toString(GestureKind::Start)) == "START");
    CHECK(std::string(toString(GestureKind::Dip)) == "DIP");
    CHECK(std::string(toString(GestureKind::CatchUp)) == "CATCH-UP");
}

TEST_CASE("Gestures: stop and hold and start with a bank of r T over 2 lands exactly", "[gesture][t304]")
{
    // 13.3 "Gesture planner": stop, hold and start with a bank of at least r * T / 2 lands exactly. From the landing on,
    // the output is bit for bit the output of the same session without the gesture.
    struct Case
    {
        const char* name;
        double speed;
        double lookahead;
        std::size_t stop;
        std::size_t release;
    };
    for (const Case c : {Case{"unity, 0.3 s lookahead", 0.0, 0.3, seconds(1.0), seconds(2.5)},
                         Case{"140 -> 150 spending a 1 s lookahead (BANK)", kFast, 1.0, seconds(2.0), seconds(3.5)},
                         Case{"150 -> 140, the lag built so far", kSlow, 0.0, seconds(4.0), seconds(5.0)}})
    {
        INFO(c.name);
        Session s;
        s.frames = c.release + kRamp + seconds(1.5);
        s.speed0 = c.speed;
        s.lookahead0 = c.lookahead;
        s.stopLevels = {{c.stop, true}, {c.release, false}};
        s.probes = {c.stop + kRamp + 4800, c.release + 4800};
        const Stereo in = noise(s.frames, 304);
        const auto blocks = spool::testaudio::fixedBlocks(s.frames, 512);
        const Result r = run(s, in, blocks);
        const Result steady = run(withoutGestures(s), in, blocks);

        const std::size_t landed = c.release + kRamp;
        CHECK(firstDifference(r.out, steady.out, 0, c.stop) == kNone);
        CHECK(firstDifference(r.out, steady.out, c.stop, landed) != kNone);
        CHECK(firstDifference(r.out, steady.out, landed) == kNone);

        const CorridorStatus& stopped = r.at(c.stop + kRamp + 4800);
        CHECK(stopped.state == CorridorState::Gesture);
        CHECK(stopped.gesture == GestureKind::Stopped);
        CHECK(stopped.gestureFactor == 0.0);
        // Stopped is silent.
        CHECK(powerDb(r.out, c.stop + kRamp, c.release) == -400.0);
        const CorridorStatus& starting = r.at(c.release + 4800);
        CHECK(starting.state == CorridorState::Gesture);
        CHECK(starting.gesture == GestureKind::Start);

        const CorridorStatus& last = r.last();
        CHECK(last.gesture == GestureKind::None);
        CHECK(last.gestureStops == 1);
        CHECK(last.gestureStarts == 1);
        CHECK(last.lateStarts == 0);
        CHECK(last.lastLate == 0.0);
        CHECK(last.lastLandingAt == static_cast<std::int64_t>(landed) - 1);
        CHECK(last.returns == 0);
        CHECK(last.wallViolations == 0);
        CHECK(last.state == steady.last().state);
        CHECK(r.finalPosition == steady.finalPosition);
        CHECK(r.allocations == 0);
    }
}

TEST_CASE("Gestures: the start's placement is silent and every heard step is at most 2x", "[gesture][t304]")
{
    // 6.7: "Off: the head is placed and the rate ramps from 0". The jump to the placed head is made while the head is
    // stopped, so it is never a step of the head that is heard: sample by sample, the head moves between 0 and 2x, and
    // at the release it moves at the start's first rate, r / (2 T).
    Session s;
    s.frames = seconds(1.6);
    s.lookahead0 = 0.3;
    const std::size_t stop = seconds(0.4);
    const std::size_t release = seconds(0.9);
    s.stopLevels = {{stop, true}, {release, false}};
    const Stereo in = noise(s.frames, 316);
    const Result r = runPerSample(s, in);
    for (const Trace& t : r.trace)
    {
        CHECK(t.playedRate >= 0.0);
        CHECK(t.playedRate <= 2.0);
    }
    const Trace& first = r.trace[release]; // the block (one sample) that starts at the release
    REQUIRE(first.end == release + 1);
    CHECK(first.state == CorridorState::Gesture);
    CHECK(first.playedRate == Catch::Approx(0.5 / static_cast<double>(kRamp)).margin(1e-12));
    const std::size_t d0 = CorridorEngine::kLatency + seconds(0.3);
    CHECK(firstDifference(r.out, delayed(in, d0), release + kRamp) == kNone);
}

TEST_CASE("Gestures: with nothing banked a start ends r T over 2 late and returns on the next bar as heard", "[gesture][t304]")
{
    // 6.7 and 13.4 #7: "With none: ends r * T / 2 late, then returns on the next bar as heard." At unity with d0 = L_D the
    // head can be placed no nearer than the wall: it lands T / 2 = 12,000 samples late and holds that lag (HOLDING, the
    // input 12,066 late) until the audio under the head reaches the next bar line; there the resync to rest begins.
    Session s;
    s.frames = seconds(4.5);
    s.stopLevels = {{seconds(1.0), true}, {seconds(2.0), false}};
    const std::size_t landed = seconds(2.0) + kRamp;
    s.probes = {landed + 9600};
    const Stereo in = noise(s.frames, 305);

    SECTION("in real time")
    {
        const Result r = run(s, in, spool::testaudio::fixedBlocks(s.frames, 512));
        const std::int64_t late = 12000;
        // The heard position at the landing: the head is L_D + 12,000 behind the newest input.
        const std::int64_t heardAtLanding = static_cast<std::int64_t>(landed) - CorridorEngine::kLatency - late;
        const double bar = GesturePlan::nextGridLine(ppqOf(heardAtLanding), 4.0);
        const std::int64_t returnAt = sampleOfBeat(bar) + CorridorEngine::kLatency + late;
        INFO("landed at " << landed << ", heard PPQ " << ppqOf(heardAtLanding) << ", bar line " << bar << ", return at "
                          << returnAt);

        const CorridorStatus& holding = r.at(landed + 9600);
        CHECK(holding.state == CorridorState::Returning);
        CHECK(holding.lag == static_cast<double>(late));
        CHECK(holding.returnPending);
        CHECK(holding.returnBeatsLeft > 0.0);
        CHECK(holding.returnBeatsLeft <= 4.0);
        // Late: the input 12,066 late until the return's crossfade starts (its first sample is still all old).
        CHECK(firstDifference(r.out, delayed(in, CorridorEngine::kLatency + late), landed) == at(returnAt) + 1);
        // Then at rest: the input 66 late, bit for bit.
        CHECK(firstDifference(r.out, delayed(in, CorridorEngine::kLatency), at(returnAt + kResyncOut)) == kNone);

        const CorridorStatus& last = r.last();
        CHECK(last.lateStarts == 1);
        CHECK(last.lastLate == Catch::Approx(12000.0).margin(1e-6));
        CHECK(last.returns == 1);
        CHECK(last.lastReturnAt == returnAt);
        CHECK(last.state == CorridorState::Locked);
        CHECK_FALSE(last.returnPending);
        CHECK(last.wallViolations == 0);
    }
    SECTION("offline, the lookahead not reported: planned from d0 = L_D, so the same")
    {
        // 6.7: "Offline they are planned from the offline resting lag of 6.6.1: from d0 = L_D while the lookahead is not
        // reported, so a tape start lands r * T / 2 late and Return splices back at the next bar."
        s.offline = true;
        s.lookahead0 = 0.3;
        const Result r = run(s, in, spool::testaudio::fixedBlocks(s.frames, 512));
        CHECK(r.last().restLag == CorridorEngine::kLatency);
        CHECK(r.last().lateStarts == 1);
        CHECK(r.last().lastLate == Catch::Approx(12000.0).margin(1e-6));
        CHECK(r.last().returns == 1);
        CHECK(r.last().state == CorridorState::Locked);
    }
    SECTION("offline, the lookahead reported: planned from d0 = L_D + LA, so it lands exactly")
    {
        s.offline = true;
        s.lookahead0 = 0.3;
        s.report = true;
        const Result r = run(s, in, spool::testaudio::fixedBlocks(s.frames, 512));
        const std::int64_t d0 = CorridorEngine::kLatency + static_cast<std::int64_t>(seconds(0.3));
        CHECK(r.last().restLag == d0);
        CHECK(r.last().lateStarts == 0);
        CHECK(r.last().returns == 0);
        CHECK(firstDifference(r.out, delayed(in, static_cast<std::size_t>(d0)), landed) == kNone);
    }
    SECTION("a loop that wraps before the bar line: the return comes at the wrap")
    {
        // A 6-beat loop: the heard audio at the landing is at beat 5.25, and it wraps at beat 6 before reaching beat 8.
        s.loop = true;
        s.loopStart = 0.0;
        s.loopEnd = 6.0;
        const Result r = run(s, in, spool::testaudio::fixedBlocks(s.frames, 512));
        const std::int64_t late = 12000;
        const std::int64_t heardAtLanding = static_cast<std::int64_t>(landed) - CorridorEngine::kLatency - late;
        REQUIRE(ppqOf(heardAtLanding) > 4.0);
        REQUIRE(ppqOf(heardAtLanding) < 6.0);
        // FL-like: the wrap is the first sample of the second pass (the table moves an unsplit wrap back to it).
        const std::int64_t returnAt = sampleOfBeat(6.0) + CorridorEngine::kLatency + late;
        CHECK(r.last().lastReturnAt == returnAt);
        CHECK(firstDifference(r.out, delayed(in, CorridorEngine::kLatency + late), landed) == at(returnAt) + 1);
        CHECK(r.last().seeks == 0);
    }
}

TEST_CASE("Gestures: the dip returns exactly with nothing dropped and never reads unwritten input", "[gesture][t304]")
{
    // 6.7 and 13.4 #8: rate x for the dip's length (default one bar), then the catch-up at 2x for (1 - x) of it, landing
    // exactly on the input, with nothing dropped and no bank needed.
    for (const double x : {0.5, 0.25, 0.3})
    {
        INFO("x = " << x);
        Session s;
        s.frames = seconds(4.5);
        s.gestures0.dipRatio = x;
        s.gestures0.dipBeats = 4.0;
        const std::size_t dipAt = seconds(1.0);
        s.dipPresses = {dipAt};
        s.trace = true;
        const Stereo in = noise(s.frames, 306);
        const Result r = run(s, in, spool::testaudio::fixedBlocks(s.frames, 256));
        const Result steady = run(withoutGestures(s), in, spool::testaudio::fixedBlocks(s.frames, 256));

        const std::int64_t length = GesturePlan::dipSamples(4.0, kBpm, kFs); // 82,286
        const auto catchUp = static_cast<std::int64_t>(std::ceil((1.0 - x) * static_cast<double>(length) - 1e-9));
        const std::size_t landed = dipAt + at(length + catchUp);
        const CorridorStatus& last = r.last();
        CHECK(last.dips == 1);
        CHECK(last.lastLandingAt == static_cast<std::int64_t>(landed) - 1);
        CHECK(firstDifference(r.out, delayed(in, CorridorEngine::kLatency), 0, dipAt) == kNone);
        CHECK(firstDifference(r.out, delayed(in, CorridorEngine::kLatency), landed) == kNone);
        CHECK(firstDifference(r.out, delayed(in, CorridorEngine::kLatency), dipAt, landed) != kNone);
        // Nothing dropped: the head moved continuously (no crossfade, no seek), never faster than 2x, and never read
        // what is not written (no wall violation) or older than the floor (no reads there beyond the start's own).
        CHECK(last.seeks == 0);
        CHECK(last.wallViolations == 0);
        CHECK(last.floorReads == steady.last().floorReads);
        CHECK(last.state == CorridorState::Locked);
        for (const Trace& t : r.trace)
        {
            CHECK_FALSE(t.crossfading);
            CHECK(t.playedRate <= 2.0);
            CHECK(t.bank >= 0.0);
        }
    }
}

TEST_CASE("Gestures: Return waits for the next beat or bar as heard", "[gesture][t304]")
{
    // 6.7: "Back to rest by a splice on the next beat or bar as heard (found through the tag table), behind the
    // normalised seek crossfade." A slow-down leaves a whole lag of about 6,600 samples (HOLDING, 0.32 beat); Return is
    // pressed where the newest input is 0.1 beat past beat 12, so the audio heard is just before it: the grid line as
    // heard (12) is not the live audio's (16 for a bar, 13 for a beat).
    Session s;
    s.frames = seconds(7.0);
    s.speed0 = kSlow;
    s.speeds = {{seconds(2.0), 0.0}};
    std::size_t pressAt = static_cast<std::size_t>(sampleOfBeat(12.1));
    const Stereo in = noise(s.frames, 307);

    const auto expectReturn = [&](ReturnQuant quant, double grid, bool liveLineDiffers = true) {
        s.gestures0.returnQuant = quant;
        s.returnPresses = {pressAt};
        s.probes = {pressAt, pressAt + 2400};
        const Result r = run(s, in, spool::testaudio::fixedBlocks(s.frames, 512));
        const CorridorStatus& before = r.at(pressAt);
        REQUIRE(before.state == CorridorState::Holding);
        const auto lag = static_cast<std::int64_t>(before.lag);
        REQUIRE(before.lag == static_cast<double>(lag));
        const std::int64_t late = CorridorEngine::kLatency + lag;
        std::int64_t returnAt = static_cast<std::int64_t>(pressAt);
        if (grid > 0.0)
        {
            const double heardLine = GesturePlan::nextGridLine(ppqOf(static_cast<std::int64_t>(pressAt) - late), grid);
            // The audio heard is the point: the live audio's next line is another one here.
            if (liveLineDiffers)
                REQUIRE(heardLine != GesturePlan::nextGridLine(ppqOf(static_cast<std::int64_t>(pressAt)), grid));
            returnAt = sampleOfBeat(heardLine) + late;
        }
        INFO("lag " << lag << ", return at " << returnAt);
        CHECK(firstDifference(r.out, delayed(in, static_cast<std::size_t>(late)), seconds(3.0)) == at(returnAt) + 1);
        CHECK(firstDifference(r.out, delayed(in, CorridorEngine::kLatency), at(returnAt + kResyncOut)) == kNone);
        CHECK(r.last().lastReturnAt == returnAt);
        CHECK(r.last().returns == 1);
        CHECK(r.last().state == CorridorState::Locked);
        if (grid > 0.0)
        {
            const CorridorStatus& waiting = r.at(pressAt + 2400);
            CHECK(waiting.state == CorridorState::Returning);
            CHECK(waiting.returnPending);
            CHECK(waiting.returnBeatsLeft > 0.0);
            CHECK(waiting.returnBeatsLeft <= grid);
            CHECK(waiting.returnIn > 0);
        }
    };

    SECTION("BAR") { expectReturn(ReturnQuant::Bar, 4.0); }
    SECTION("BEAT") { expectReturn(ReturnQuant::Beat, 1.0); }
    SECTION("OFF: at once") { expectReturn(ReturnQuant::Off, 0.0); }
    SECTION("BAR in 3/4")
    {
        // Pressed where the audio heard is at beat 13.6: the next 3/4 bar line is 15, a 4/4 one would be 16.
        s.beatsPerBar = 3.0;
        pressAt = static_cast<std::size_t>(sampleOfBeat(13.9));
        const double heard = ppqOf(static_cast<std::int64_t>(pressAt) - CorridorEngine::kLatency - 6600);
        REQUIRE(GesturePlan::nextGridLine(heard, 3.0) != GesturePlan::nextGridLine(heard, 4.0));
        expectReturn(ReturnQuant::Bar, 3.0, false);
    }
    SECTION("pressed at rest it changes nothing")
    {
        Session rest;
        rest.frames = seconds(3.0);
        rest.returnPresses = {seconds(1.0)};
        // Right after the press, and a beat on: nothing armed, nothing waiting.
        rest.probes = {seconds(1.0) + 512, seconds(1.0) + 21000};
        const Stereo quiet = noise(rest.frames, 308);
        const Result r = run(rest, quiet, spool::testaudio::fixedBlocks(rest.frames, 512));
        CHECK(firstDifference(r.out, delayed(quiet, CorridorEngine::kLatency)) == kNone);
        for (const std::size_t probe : rest.probes)
        {
            INFO("probe at " << probe);
            CHECK_FALSE(r.at(probe).returnPending);
            CHECK(r.at(probe).state == CorridorState::Locked);
        }
        CHECK_FALSE(r.last().returnPending);
    }
    SECTION("without a PPQ: whole beats of the tempo from the transport start")
    {
        s.hasPpq = false;
        s.gestures0.returnQuant = ReturnQuant::Beat;
        s.returnPresses = {pressAt};
        s.probes = {pressAt};
        const Result r = run(s, in, spool::testaudio::fixedBlocks(s.frames, 512));
        const CorridorStatus& before = r.at(pressAt);
        REQUIRE(before.state == CorridorState::Holding);
        const std::int64_t late = CorridorEngine::kLatency + static_cast<std::int64_t>(before.lag);
        const double beat = 60.0 * kFs / kBpm;
        const std::int64_t heard = static_cast<std::int64_t>(pressAt) - late;
        const auto lineOf = [&](std::int64_t sample) {
            return static_cast<std::int64_t>(std::ceil(std::ceil(static_cast<double>(sample) / beat - 1e-9) * beat - 1e-9));
        };
        REQUIRE(lineOf(heard) != lineOf(static_cast<std::int64_t>(pressAt)));
        CHECK(r.last().lastReturnAt == lineOf(heard) + late);
        CHECK(r.last().state == CorridorState::Locked);
    }
}

TEST_CASE("Gestures: a 1-sample trigger pulse is not lost", "[gesture][t304]")
{
    // 6.7: "Triggers are latched ... so a pulse shorter than a block is never lost." The stop is switched on and off
    // again before a block: the block takes the press with the level already off, so the tape stops and starts again.
    Session s;
    s.frames = seconds(3.0);
    s.lookahead0 = 0.3;
    const std::size_t pulse = seconds(1.0);
    s.stopPulses = {pulse};
    s.dipPresses = {seconds(2.5)};
    s.probes = {pulse + 4800, pulse + kRamp + 4800};
    const Stereo in = noise(s.frames, 309);
    const Result r = run(s, in, spool::testaudio::fixedBlocks(s.frames, 2048));
    CHECK(r.at(pulse + 4800).gesture == GestureKind::Stop);
    CHECK(r.at(pulse + kRamp + 4800).gesture == GestureKind::Start);
    CHECK(r.last().gestureStops == 1);
    CHECK(r.last().gestureStarts == 1);
    CHECK(r.last().dips == 1);
    CHECK(r.last().lateStarts == 0);
    const std::size_t d0 = CorridorEngine::kLatency + seconds(0.3);
    CHECK(firstDifference(r.out, delayed(in, d0), pulse + 2 * kRamp, seconds(2.5)) == kNone);
    CHECK(firstDifference(r.out, delayed(in, d0), pulse, pulse + 2 * kRamp) != kNone);
}

TEST_CASE("Gestures: a press waits for the lookahead's PRE-ROLL to end", "[gesture][t304]")
{
    Session s;
    s.frames = seconds(2.0);
    s.lookahead0 = 0.3;
    s.stopLevels = {{1000, true}};
    s.probes = {6000};
    const Stereo in = noise(s.frames, 310);
    const Result r = run(s, in, spool::testaudio::fixedBlocks(s.frames, 512));
    CHECK(r.at(6000).state == CorridorState::PreRoll);
    CHECK(r.at(6000).gestureStops == 0);
    CHECK(r.last().gestureStops == 1);
    CHECK(r.last().gesture == GestureKind::Stopped);
}

TEST_CASE("Gestures: bend is a factor on the speed and the walls apply", "[gesture][t304]")
{
    // 6.7: "A momentary offset of up to the bend range (default 4 %), like a jog nudge. Faster needs a bank. The lag or
    // lead it leaves is the point of the gesture; Return clears it."
    SECTION("slower: a lag, held at 1.00x when the bend ends, and Return clears it")
    {
        Session s;
        s.frames = seconds(4.0);
        s.bends = {{seconds(1.0), -1.0}, {seconds(2.0), 0.0}};
        s.gestures0.returnQuant = ReturnQuant::Off;
        s.returnPresses = {seconds(3.0)};
        s.probes = {seconds(1.5), seconds(2.8)};
        const Stereo in = noise(s.frames, 311);
        const Result r = run(s, in, spool::testaudio::fixedBlocks(s.frames, 512));
        CHECK(r.at(seconds(1.5)).bendFactor == Catch::Approx(0.96).margin(1e-12));
        CHECK(r.at(seconds(1.5)).state == CorridorState::Behind);
        const CorridorStatus& held = r.at(seconds(2.8));
        CHECK(held.state == CorridorState::Holding);
        CHECK(held.bendFactor == 1.0);
        // 1 s at 0.96 (the 10 ms glides in and out cost half their length each): 1,920 samples behind.
        CHECK(held.lag == Catch::Approx(1920.0).margin(1.0));
        CHECK(r.last().state == CorridorState::Locked);
        CHECK(firstDifference(r.out, delayed(in, CorridorEngine::kLatency), seconds(3.0) + kResyncOut) == kNone);
    }
    SECTION("faster needs a bank")
    {
        Session s;
        s.frames = seconds(2.0);
        s.bends = {{seconds(1.0), 1.0}};
        s.probes = {seconds(1.5)};
        const Stereo in = noise(s.frames, 312);
        const Result none = run(s, in, spool::testaudio::fixedBlocks(s.frames, 512));
        CHECK(none.at(seconds(1.5)).state == CorridorState::Starved);
        CHECK(none.at(seconds(1.5)).requestedRate == Catch::Approx(1.04).margin(1e-12));
        CHECK(none.at(seconds(1.5)).playedRate == 1.0);
        s.lookahead0 = 0.3;
        const Result banked = run(s, in, spool::testaudio::fixedBlocks(s.frames, 512));
        CHECK(banked.at(seconds(1.5)).state == CorridorState::Bank);
        CHECK(banked.at(seconds(1.5)).playedRate == Catch::Approx(1.04).margin(1e-12));
    }
}

TEST_CASE("Gestures: a relocation ends a move and the outgoing voice keeps its gain", "[gesture][t304]")
{
    // Stopped is silent, so a seek while stopped must not let the stopped head's audio through the resync's 12 ms
    // fade-out: the input is loud until 2.0 s and silent after; the stopped head reads 0.25 s back (still loud), the new
    // place is silent. From the stop's end on, the output stays exactly 0.
    Session s;
    s.frames = seconds(3.0);
    s.stopLevels = {{seconds(1.0), true}};
    s.seeks = {{seconds(2.1), 100.0}};
    s.seekBlock = 512;
    s.probes = {seconds(2.5)};
    Stereo in = noise(s.frames, 313);
    for (std::size_t n = seconds(2.0); n < s.frames; ++n)
    {
        in.left[n] = 0.0f;
        in.right[n] = 0.0f;
    }
    const Result r = run(s, in, spool::testaudio::fixedBlocks(s.frames, 512));
    CHECK(r.last().seeks == 1);
    CHECK(r.at(seconds(2.5)).gesture == GestureKind::None);
    CHECK(r.at(seconds(2.5)).state == CorridorState::Locked);
    CHECK(powerDb(r.out, seconds(1.0) + kRamp, s.frames) == -400.0);

    SECTION("a transport stop ends a dip")
    {
        Session t;
        t.frames = seconds(3.0);
        t.dipPresses = {seconds(0.5)};
        t.transport = {{seconds(1.0), false}, {seconds(2.0), true}};
        t.probes = {seconds(1.5), seconds(2.5)};
        const Stereo noiseIn = noise(t.frames, 314);
        const Result u = run(t, noiseIn, spool::testaudio::fixedBlocks(t.frames, 512));
        CHECK(u.at(seconds(1.5)).state == CorridorState::Stopped);
        CHECK(u.at(seconds(1.5)).gesture == GestureKind::None);
        CHECK(u.at(seconds(2.5)).state == CorridorState::Locked);
        CHECK(firstDifference(u.out, delayed(noiseIn, CorridorEngine::kLatency), seconds(2.0)) == kNone);
    }
}

TEST_CASE("Gestures: five block partitions give identical output through stop start dip and Return", "[gesture][t304]")
{
    // 6.6.5's invariant: for the same input and events, the output does not depend on how the host cuts the blocks.
    Session s;
    s.frames = seconds(6.0);
    s.lookahead0 = 0.1; // too little for the start: it lands late and Return takes over
    s.stopLevels = {{seconds(0.5), true}, {seconds(1.2), false}};
    s.dipPresses = {seconds(3.6)};
    s.gestures0.dipRatio = 0.3;
    s.gestures0.dipBeats = 2.0;
    s.bends = {{seconds(5.0), 0.5}, {seconds(5.5), 0.0}};
    const Stereo in = noise(s.frames, 315);
    const auto partitions = fivePartitions(s);
    const Result first = run(s, in, partitions[0]);
    CHECK(first.last().lateStarts == 1);
    CHECK(first.last().returns == 1);
    CHECK(first.last().dips == 1);
    CHECK(first.allocations == 0);
    for (std::size_t i = 1; i < partitions.size(); ++i)
    {
        INFO(partitionName(i));
        const Result r = run(s, in, partitions[i]);
        CHECK(firstDifference(r.out, first.out) == kNone);
        CHECK(r.finalPosition == first.finalPosition);
        CHECK(r.last().lastReturnAt == first.last().lastReturnAt);
        CHECK(r.allocations == 0);
    }
}
