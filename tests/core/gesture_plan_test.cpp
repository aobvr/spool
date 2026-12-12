// The gesture planner on its own (T3.04; DESIGN 6.7, 6.12 GesturePlan, 13.3 "Gesture planner"):
//   - the closed forms: a ramp of L samples from a to b covers (a + b) / 2 * L times the speed; a start needs r T / 2;
//   - stop, hold and start with a bank of at least r T / 2 lands exactly on steady playback (the shadow); with less it
//     ends late by the difference;
//   - the dip at x r, then the catch-up at 2 r, lands exactly after (1 - x) of the dip's length, never ahead of the shadow;
//   - below 5 % speed the gain follows the rate;
//   - latched triggers: a pulse shorter than a block is never lost;
//   - "the next beat or bar as heard" through the tag table, with a loop that wraps before the bar line.
// The planner is driven here by a small stand-in for the engine: a head that the planner moves while a move runs and
// that otherwise plays at the speed, with the near wall L_D behind the newest input.

#include "spool_core/GesturePlan.h"
#include "spool_core/TagTable.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <thread>
#include <vector>

using namespace spool;

namespace
{
    constexpr double kFs = 48000.0;
    constexpr std::int64_t kLd = 66;

    // The engine's part, for one head: the newest input, the resting lag, the corridor.
    struct Drive
    {
        GesturePlan plan;
        Fix p;
        std::int64_t newest = 0;  // the input index of the current output sample
        std::int64_t restLag = kLd;
        std::int64_t corridor = 60 * 48000;
        std::int64_t samples = 0; // output samples driven
        GesturePlan::Step last;
        bool moved = false;
        double lowestBank = 1e300; // the smallest d - L_D seen at a read

        explicit Drive(std::int64_t lag, std::int64_t start = 200000)
            : restLag(lag), newest(start)
        {
            plan.prepare(kFs);
            p = fromInt(newest - restLag);
        }

        void control(const GestureControls& c, double bpm = 140.0) { plan.control(c, bpm); }

        // One output sample at the speed r.
        void step(double r)
        {
            GesturePlan::Bounds b;
            b.wall = fromInt(newest + 1 - kLd);
            b.rest = fromInt(newest + 1 - restLag);
            b.farWall = fromInt(newest + 1 - corridor);
            GesturePlan::Step s;
            moved = plan.advance(r, p, b, s);
            if (moved)
            {
                lowestBank = std::min(lowestBank, toDouble(sub(fromInt(newest - kLd), s.at)));
                p = s.next;
                last = s;
            }
            else
            {
                const Fix wall = fromInt(newest + 1 - kLd);
                const Fix next = add(p, fromDouble(r));
                p = next < wall ? next : wall;
            }
            ++newest;
            ++samples;
        }

        void run(double r, std::int64_t n)
        {
            for (std::int64_t i = 0; i < n; ++i)
                step(r);
        }

        // Steps until the move lands; returns the samples it took (or -1 after `limit`).
        std::int64_t untilLanded(double r, std::int64_t limit)
        {
            for (std::int64_t i = 0; i < limit; ++i)
            {
                step(r);
                if (moved && last.landed)
                    return i + 1;
            }
            return -1;
        }
    };

    GestureControls press(bool stopLevel, bool stopPressed = false, bool dipPressed = false)
    {
        GestureControls c;
        c.stop = stopLevel;
        c.stopPressed = stopPressed;
        c.dipPressed = dipPressed;
        return c;
    }
}

TEST_CASE("GesturePlan: the closed forms", "[gesture][t304]")
{
    CHECK(GesturePlan::samplesFor(500.0, kFs) == 24000);
    CHECK(GesturePlan::samplesFor(20.0, 44100.0) == 882);
    CHECK(GesturePlan::dipSamples(4.0, 140.0, kFs) == 82286); // one bar at 140: 82,285.714
    CHECK(GesturePlan::dipSamples(1.0, 120.0, kFs) == 24000);
    CHECK(GesturePlan::rampGround(1.0, 0.0, 24000, 1.0) == 12000.0);
    CHECK(GesturePlan::rampGround(0.0, 1.0, 24000, 15.0 / 14.0) == Catch::Approx(12857.142857142857).epsilon(1e-15));
    // 6.7: "268 ms for T = 0.5 s at 140 -> 150, 250 ms at unity".
    CHECK(GesturePlan::startBank(15.0 / 14.0, 24000) / kFs == Catch::Approx(0.267857).margin(1e-6));
    CHECK(GesturePlan::startBank(1.0, 24000) / kFs == 0.25);
}

TEST_CASE("GesturePlan: the next grid line", "[gesture][t304]")
{
    CHECK(GesturePlan::nextGridLine(3.2, 4.0) == 4.0);
    CHECK(GesturePlan::nextGridLine(4.0, 4.0) == 4.0);
    CHECK(GesturePlan::nextGridLine(4.0 - 1e-9, 4.0) == 4.0);  // FL's PPQ at a true line can read a hair low
    CHECK(GesturePlan::nextGridLine(4.0 + 1e-3, 4.0) == 8.0);
    CHECK(GesturePlan::nextGridLine(4.25, 1.0) == 5.0);
    CHECK(GesturePlan::nextGridLine(-0.5, 1.0) == 0.0);
    CHECK(GesturePlan::nextGridLine(129.7, 3.0) == 132.0);
}

TEST_CASE("GesturePlan: stop and hold and start with a bank of r T over 2 lands exactly on steady playback", "[gesture][t304]")
{
    // 6.7: "A spin-up covers r * T / 2 less ground than steady playback would, so to land in sync the head must start
    // r * T / 2 ahead." The head rests at d0 = L_D + bank; the stop ramps to 0 over 0.5 s; it holds for a second; the
    // start lands where steady playback is, exactly (Fix equality), and from then on the two are the same.
    struct Case
    {
        double rate;
        std::int64_t bank;
    };
    for (const Case c : {Case{1.0, 12000}, Case{1.0, 30000}, Case{15.0 / 14.0, 20000}, Case{14.0 / 15.0, 15000},
                         Case{0.5, 6000}})
    {
        INFO("r = " << c.rate << ", bank " << c.bank);
        Drive d(kLd + c.bank);
        Drive steady(kLd + c.bank); // the same head with no gesture
        d.run(c.rate, 1000);
        steady.run(c.rate, 1000);

        d.control(press(true, true));
        d.step(c.rate);
        steady.step(c.rate);
        REQUIRE(d.moved);
        CHECK(d.plan.kind() == GestureKind::Stop);
        // The stop: 24,000 samples ramping r to 0, covering r T / 2.
        const Fix before = d.p;
        d.run(c.rate, 23999);
        steady.run(c.rate, 23999);
        CHECK(d.plan.kind() == GestureKind::Stopped);
        // (`before` is after the ramp's first sample, which ran at r (1 - 0.5 / T).)
        CHECK(toDouble(sub(d.p, before)) ==
              Catch::Approx(GesturePlan::rampGround(1.0, 0.0, 24000, c.rate) - c.rate * (1.0 - 0.5 / 24000.0))
                  .margin(1e-6));
        // Stopped: silent for a second.
        d.run(c.rate, 48000);
        steady.run(c.rate, 48000);
        CHECK(d.plan.kind() == GestureKind::Stopped);
        CHECK(d.last.gain == 0.0);

        // Released: placed r T / 2 ahead of steady playback, landing on it after T.
        d.control(press(false));
        const std::int64_t took = d.untilLanded(c.rate, 30000);
        steady.run(c.rate, took);
        CHECK(took == 24000);
        CHECK(d.last.late == 0.0);
        CHECK(d.p == steady.p);
        CHECK(d.plan.kind() == GestureKind::None);
        CHECK(d.lowestBank >= 0.0);
        // Afterwards the head plays at the speed, as steady playback does.
        d.run(c.rate, 5000);
        steady.run(c.rate, 5000);
        CHECK(d.p == steady.p);
    }
}

TEST_CASE("GesturePlan: a start with less bank than r T over 2 ends late by the difference", "[gesture][t304]")
{
    // 6.7: "With less bank than that, the start ends late by the difference and Return takes over." At unity with
    // nothing banked (d0 = L_D) a 0.5 s start ends 12,000 samples late; with 5,000 banked, 7,000.
    for (const std::int64_t bank : {std::int64_t{0}, std::int64_t{5000}})
    {
        INFO("bank " << bank);
        Drive d(kLd + bank);
        d.run(1.0, 100);
        d.control(press(true, true));
        d.run(1.0, 24000 + 4800);
        d.control(press(false));
        const std::int64_t took = d.untilLanded(1.0, 30000);
        CHECK(took == 24000);
        CHECK(d.last.late == Catch::Approx(static_cast<double>(12000 - bank)).margin(1e-6));
        // Late means behind rest: the lag left is exactly the difference.
        CHECK(toDouble(sub(fromInt(d.newest - kLd - bank), d.p)) == Catch::Approx(12000.0 - static_cast<double>(bank)).margin(1e-6));
        CHECK(d.lowestBank >= 0.0);
    }
}

TEST_CASE("GesturePlan: the dip returns exactly after 1 minus x of its length", "[gesture][t304]")
{
    // 6.7: rate x for the dip's length, then back by catch-up at 2x, which lasts (1 - x) of the dip's length and lands
    // exactly on the input, with nothing dropped and no bank needed.
    struct Case
    {
        double x;
        double rate;
    };
    for (const Case c : {Case{0.5, 1.0}, Case{0.25, 1.0}, Case{0.3, 1.0}, Case{0.5, 14.0 / 15.0}, Case{0.9, 0.5}})
    {
        INFO("x = " << c.x << ", r = " << c.rate);
        Drive d(kLd); // nothing banked
        Drive steady(kLd);
        d.run(c.rate, 500);
        steady.run(c.rate, 500);
        GestureControls g;
        g.dipPressed = true;
        g.dipRatio = c.x;
        g.dipBeats = 4.0;
        d.control(g, 140.0);
        const std::int64_t length = GesturePlan::dipSamples(4.0, 140.0, kFs);
        Fix previous = d.p;
        std::int64_t samples = 0;
        bool ahead = false;
        double fastest = 0.0;
        while (samples < 4 * length)
        {
            d.step(c.rate);
            steady.step(c.rate);
            ++samples;
            REQUIRE(d.moved);
            ahead = ahead || steady.p < d.p;
            fastest = std::max(fastest, d.last.rate);
            CHECK_FALSE(d.p < previous); // never backwards: nothing is read twice or skipped by a jump
            previous = d.p;
            if (samples == length)
                CHECK(d.plan.kind() == GestureKind::CatchUp);
            if (d.last.landed)
                break;
        }
        CHECK(d.last.landed);
        CHECK_FALSE(ahead);
        CHECK(fastest <= 2.0);
        CHECK(d.p == steady.p); // exactly on steady playback
        // The catch-up closes (1 - x) r L at r a sample: (1 - x) L samples, the last one partial.
        const double catchUp = static_cast<double>(samples - length);
        CHECK(std::abs(catchUp - (1.0 - c.x) * static_cast<double>(length)) <= 1.0);
        CHECK(d.lowestBank >= 0.0);
    }
}

TEST_CASE("GesturePlan: below 5 percent speed the gain follows the rate", "[gesture][t304]")
{
    Drive d(kLd + 20000);
    d.control(press(true, true));
    bool sawPartial = false;
    for (int i = 0; i < 24000; ++i)
    {
        d.step(1.0);
        REQUIRE(d.moved);
        const double expected = std::min(1.0, d.last.rate / GesturePlan::kSilentRate);
        CHECK(d.last.gain == Catch::Approx(expected).margin(1e-12));
        sawPartial = sawPartial || (d.last.gain > 0.0 && d.last.gain < 1.0);
    }
    CHECK(sawPartial);
    d.step(1.0);
    CHECK(d.plan.kind() == GestureKind::Stopped);
    CHECK(d.last.gain == 0.0);
    // The start fades in the same way from 0.
    d.control(press(false));
    d.step(1.0);
    CHECK(d.plan.kind() == GestureKind::Start);
    CHECK(d.last.gain < 0.01);
    CHECK(d.last.gain == Catch::Approx(d.last.rate / GesturePlan::kSilentRate).margin(1e-12));
}

TEST_CASE("GesturePlan: presses during a move", "[gesture][t304]")
{
    SECTION("a stop during a start ramps down from the rate it has, and the next start still lands on steady playback")
    {
        Drive d(kLd + 20000);
        Drive steady(kLd + 20000);
        d.control(press(true, true));
        d.run(1.0, 24000 + 2000);
        steady.run(1.0, 24000 + 2000);
        d.control(press(false));
        d.run(1.0, 12000); // half way up: factor 0.5
        steady.run(1.0, 12000);
        CHECK(d.plan.kind() == GestureKind::Start);
        CHECK(d.plan.factor() == Catch::Approx(0.5).margin(1e-3));
        d.control(press(true, true));
        d.step(1.0);
        steady.step(1.0);
        CHECK(d.plan.kind() == GestureKind::Stop);
        // The slope is kept: from 0.5 to 0 in 12,000 samples.
        CHECK(d.plan.remaining() == Catch::Approx(11999).margin(1));
        d.run(1.0, 12000 + 4000);
        steady.run(1.0, 12000 + 4000);
        CHECK(d.plan.kind() == GestureKind::Stopped);
        d.control(press(false));
        const std::int64_t took = d.untilLanded(1.0, 30000);
        steady.run(1.0, took);
        CHECK(d.last.late == 0.0);
        CHECK(d.p == steady.p);
    }
    SECTION("a dip pressed during a stop is dropped")
    {
        Drive d(kLd + 20000);
        d.control(press(true, true));
        d.run(1.0, 100);
        d.control(press(true, false, true));
        d.run(1.0, 30000);
        CHECK(d.plan.kind() == GestureKind::Stopped);
        d.control(press(false));
        CHECK(d.untilLanded(1.0, 30000) == 24000);
        d.run(1.0, 10);
        CHECK(d.plan.kind() == GestureKind::None);
    }
    SECTION("a stop during a dip: the start lands where steady playback is")
    {
        Drive d(kLd + 30000);
        Drive steady(kLd + 30000);
        GestureControls dip;
        dip.dipPressed = true;
        d.control(dip);
        d.run(1.0, 10000);
        steady.run(1.0, 10000);
        CHECK(d.plan.kind() == GestureKind::Dip);
        d.control(press(true, true));
        d.run(1.0, 30000);
        steady.run(1.0, 30000);
        CHECK(d.plan.kind() == GestureKind::Stopped);
        d.control(press(false));
        const std::int64_t took = d.untilLanded(1.0, 30000);
        steady.run(1.0, took);
        CHECK(d.last.late == 0.0);
        CHECK(d.p == steady.p);
    }
    SECTION("a stop pressed and released before the next block still stops, then starts")
    {
        Drive d(kLd + 20000);
        d.control(press(false, true)); // the level is already off again
        d.step(1.0);
        CHECK(d.plan.kind() == GestureKind::Stop);
        d.run(1.0, 23999);
        d.step(1.0);
        CHECK(d.plan.kind() == GestureKind::Start);
        CHECK(d.untilLanded(1.0, 30000) == 23999);
        CHECK(d.last.late == 0.0);
    }
    SECTION("cancel ends the move; a press not yet begun still waits")
    {
        Drive d(kLd + 20000);
        d.control(press(true, true));
        d.step(1.0);
        CHECK(d.plan.moving());
        d.plan.cancel();
        CHECK_FALSE(d.plan.moving());
        CHECK_FALSE(d.plan.busy());
        GestureControls dip;
        dip.dipPressed = true;
        d.control(dip);
        CHECK(d.plan.busy());
        d.plan.cancel();
        CHECK(d.plan.busy());
        d.plan.reset();
        CHECK_FALSE(d.plan.busy());
    }
}

TEST_CASE("GesturePlan: the head never comes nearer than L_D in a stop at 2x", "[gesture][t304]")
{
    // At r = 2 a stop's ramp first runs faster than the input: with little bank the near wall stops it. Steady playback
    // with nothing banked is at the wall too (STARVED, 1.00x), and that is where the start lands: a spin-up to 2x from
    // the wall covers exactly T, as the input does.
    Drive d(kLd + 100);
    d.control(press(true, true));
    d.run(2.0, 24000);
    CHECK(d.lowestBank >= 0.0);
    d.control(press(false));
    CHECK(d.untilLanded(2.0, 30000) == 24000);
    CHECK(d.lowestBank >= 0.0);
    CHECK(d.last.late == 0.0);
    CHECK(d.p == fromInt(d.newest - kLd));
}

TEST_CASE("GesturePlan: bend glides to its factor over 10 ms", "[gesture][t304]")
{
    GesturePlan plan;
    plan.prepare(kFs);
    GestureControls g;
    g.bend = 1.0;
    g.bendRangePct = 4.0;
    plan.control(g, 140.0);
    double previous = 1.0;
    for (int i = 0; i < 480; ++i)
    {
        const double f = plan.nextBend();
        CHECK(f > previous);
        previous = f;
    }
    CHECK(previous == Catch::Approx(1.04).margin(1e-12));
    CHECK(plan.nextBend() == Catch::Approx(1.04).margin(1e-12));
    g.bend = -0.5;
    plan.control(g, 140.0);
    for (int i = 0; i < 480; ++i)
        previous = plan.nextBend();
    CHECK(previous == Catch::Approx(0.98).margin(1e-12));
    CHECK(plan.bendFactor() == Catch::Approx(0.98).margin(1e-12));
}

TEST_CASE("GestureLatch: a pulse shorter than a block is never lost", "[gesture][t304]")
{
    // 6.7: "A rising edge of stop, dip or return is remembered until the planner consumes it, so a pulse shorter than a
    // block is never lost."
    GestureLatch latch;
    CHECK_FALSE(latch.take().stopPressed);

    latch.note(GestureLatch::Trigger::Stop, true);
    latch.note(GestureLatch::Trigger::Stop, false);
    GestureLatch::Edges e = latch.take();
    CHECK(e.stopPressed);
    CHECK_FALSE(latch.level(GestureLatch::Trigger::Stop));
    CHECK_FALSE(latch.take().stopPressed); // taken once

    latch.note(GestureLatch::Trigger::Dip, true);
    latch.note(GestureLatch::Trigger::Dip, true); // no new edge
    e = latch.take();
    CHECK(e.dipPressed);
    CHECK_FALSE(e.stopPressed);
    CHECK_FALSE(e.returnPressed);
    latch.note(GestureLatch::Trigger::Dip, true);
    CHECK_FALSE(latch.take().dipPressed);
    latch.note(GestureLatch::Trigger::Dip, false);
    latch.note(GestureLatch::Trigger::Return, true);
    latch.note(GestureLatch::Trigger::Return, false);
    latch.note(GestureLatch::Trigger::Return, true);
    e = latch.take();
    CHECK(e.returnPressed);
    CHECK(latch.level(GestureLatch::Trigger::Return));

    // Muted (a state restore): levels follow, nothing is pressed.
    latch.mute();
    latch.note(GestureLatch::Trigger::Stop, true);
    latch.unmute();
    CHECK(latch.level(GestureLatch::Trigger::Stop));
    CHECK_FALSE(latch.take().stopPressed);

    // discard() drops what was not taken.
    latch.note(GestureLatch::Trigger::Stop, false);
    latch.note(GestureLatch::Trigger::Stop, true);
    latch.discard();
    CHECK_FALSE(latch.take().stopPressed);
}

TEST_CASE("GestureLatch: presses from another thread are all seen", "[gesture][t304]")
{
    // A parameter listener on the message thread notes pulses while the audio thread takes: every pulse made since the
    // last take shows as a press at the next one, and a take after the last pulse sees it.
    GestureLatch latch;
    std::atomic<int> made{0};
    std::atomic<bool> done{false};
    std::thread other([&] {
        for (int i = 0; i < 20000; ++i)
        {
            latch.note(GestureLatch::Trigger::Dip, true);
            latch.note(GestureLatch::Trigger::Dip, false);
            made.fetch_add(1, std::memory_order_release);
        }
        done.store(true, std::memory_order_release);
    });
    // Pulse j rises after pulse j - 1 was counted. So if two pulses were counted since just after the previous take, the
    // second of them rose after that take, and this take must see a press.
    int seen = 0;
    int lost = 0;
    int afterPrevious = 0; // pulses counted just after the previous take
    while (!done.load(std::memory_order_acquire))
    {
        const int now = made.load(std::memory_order_acquire);
        const bool pressed = latch.take().dipPressed;
        if (pressed)
            ++seen;
        else if (now >= afterPrevious + 2)
            ++lost;
        afterPrevious = made.load(std::memory_order_acquire);
        std::this_thread::yield();
    }
    other.join();
    if (made.load() >= afterPrevious + 2)
        CHECK(latch.take().dipPressed);
    CHECK(seen > 0);
    CHECK(lost == 0);
}

TEST_CASE("GesturePlan: the next bar as heard is found in the tag table", "[gesture][t304]")
{
    // 6.7: "on the next beat or bar as heard (found through the tag table)". 140 BPM: a bar is 82,285.714 samples.
    TagTable tags(10 * 48000, kFs);
    const double perSample = 140.0 / 60.0 / kFs;

    SECTION("a straight play")
    {
        HostPosition host;
        host.playing = true;
        host.hasPpq = true;
        host.hasTempo = true;
        host.bpm = 140.0;
        for (std::int64_t w = 0; w < 200000; w += 512)
        {
            host.ppq = static_cast<double>(w) * perSample;
            (void)tags.write(w, 512, host);
        }
        CHECK(GesturePlan::findReturnPoint(tags, 1000, tags.next(), 4.0) == 82286);
        CHECK(GesturePlan::findReturnPoint(tags, 90000, tags.next(), 8.0) == 164572);
        CHECK(GesturePlan::findReturnPoint(tags, 90000, tags.next(), 1.0 * 4 * 3) == -1); // not written yet
        // Already past it: at once.
        CHECK(GesturePlan::findReturnPoint(tags, 90000, tags.next(), 4.0) == 90000);
    }
    SECTION("a loop that wraps before the bar line: the loop's start is the next bar")
    {
        // A 2-beat loop from PPQ 0 (41,142.857 samples); the host wraps at block edges, as FL does (M4).
        HostPosition host;
        host.playing = true;
        host.hasPpq = true;
        host.hasTempo = true;
        host.bpm = 140.0;
        host.hasLoop = true;
        host.loopStartPpq = 0.0;
        host.loopEndPpq = 2.0;
        double ppq = 0.0;
        for (std::int64_t w = 0; w < 120000;)
        {
            host.ppq = ppq;
            std::int64_t n = 512;
            const double toEnd = (2.0 - ppq) / perSample;
            const auto split = static_cast<std::int64_t>(std::ceil(toEnd - 1e-9));
            if (split < n && split > 0)
                n = split;
            (void)tags.write(w, static_cast<int>(n), host);
            w += n;
            ppq += static_cast<double>(n) * perSample;
            if (ppq >= 2.0 - 1e-9)
                ppq -= 2.0;
        }
        const std::int64_t wrap = 41143; // the first sample of the second pass
        CHECK(tags.at(wrap).ppq < 0.001);
        CHECK(GesturePlan::findReturnPoint(tags, 30000, tags.next(), 4.0) == wrap);
        // The beat at the loop's end is never reached either: the wrap is the next beat.
        CHECK(GesturePlan::findReturnPoint(tags, 30000, tags.next(), 2.0) == wrap);
        // The next beat inside the pass is found as usual.
        CHECK(GesturePlan::findReturnPoint(tags, 10000, tags.next(), 1.0) == 20572);
    }
    SECTION("a stop before the line")
    {
        HostPosition host;
        host.hasPpq = true;
        host.hasTempo = true;
        host.bpm = 140.0;
        host.playing = true;
        std::int64_t w = 0;
        for (; w < 40960; w += 512)
        {
            host.ppq = static_cast<double>(w) * perSample;
            (void)tags.write(w, 512, host);
        }
        host.playing = false;
        (void)tags.write(w, 512, host);
        CHECK(GesturePlan::findReturnPoint(tags, 30000, tags.next(), 4.0) == w);
    }
}
