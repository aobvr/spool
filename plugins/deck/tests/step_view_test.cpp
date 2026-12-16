// The Deck's stepping (DESIGN 8.5 "Steps", 8.7's STEP row; docs/design/deck-layout.md "Stepping"), label "deck":
//   - the strip's step: the next point of the snap's grid (a whole percent, a whole semitone, an exact key landing),
//     never the point it is on, never past the speed's limits, and a speed past a limit steps back one point at a time;
//   - the step buttons: the edit each makes (one new speed, no tempo declared, no hint), where each goes as its tooltip
//     says, and when each is off and why (TAPE's 2x, the parameter's ends, FL at the new tempo);
//   - the wheel over the ruler steps on the grid; with Shift it moves one fine step off it, as a Shift-drag does.
// Every figure is re-derived from 8.5's rules (r = 2^(cents / 1200), the landings 100 n - d0), never with this code.

#include "DeckViewModel.h"

#include "common/StripModel.h"

#include "spool_core/Units.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <limits>
#include <optional>
#include <string>

using namespace spool;
using namespace spool::deck;
using namespace spool::deck::view;
namespace strip = spool::common::strip;

namespace
{
    constexpr double kRate = 48000.0;

    // 1200 * log2 of the ratios the tests land on, from exact arithmetic.
    constexpr double kResult150At140 = 119.44280826109726;  // RESULT 150 at SOURCE 140: +7.142857 %
    constexpr double kPercent108 = 133.23757486649274;
    constexpr double kPercent107 = 117.13295595170679;
    constexpr double kPercent106 = 100.87711774616947;
    constexpr double kPercent101 = 17.226351572484063;
    constexpr double kPercent199 = 1191.322116922709;
    constexpr double kPercent201 = 1208.6346016850446;

    bool closeTo(double a, double b, double tolerance = 1e-9)
    {
        return std::abs(a - b) <= tolerance * std::max(1.0, std::abs(b));
    }

    double cents(double ratio)
    {
        return 1200.0 * std::log2(ratio);
    }

    // A Deck at a host tempo, in THRU, as the processor would report it.
    Inputs at(double hostBpm, double speedCents = 0.0)
    {
        Inputs in;
        in.status.sampleRate = kRate;
        in.status.maxBlock = 512;
        in.status.latencySamples = 66;
        in.status.block.hostTempoValid = 1;
        in.status.block.hostBpm = hostBpm;
        in.status.effectiveBpm = hostBpm;
        in.status.block.restLag = 66;
        in.settings.speedCents = speedCents;
        in.status.speedCents = speedCents;
        return in;
    }

    Inputs tapeAt(double hostBpm, double speedCents, EngineState state)
    {
        Inputs in = at(hostBpm, speedCents);
        in.settings.mode = DeckMode::Tape;
        in.status.mode = static_cast<int>(DeckMode::Tape);
        in.status.tapeEffective = 1;
        in.status.block.tapeEngaged = 1;
        in.status.block.tapeRequested = 1;
        in.status.block.ringReady = 1;
        in.status.block.playing = state != EngineState::Stopped ? 1 : 0;
        in.status.block.engineState = static_cast<int>(state);
        in.status.block.corridor = static_cast<std::int64_t>(60.0 * kRate);
        in.status.block.requestedRate = units::ratioFromCents(speedCents);
        in.status.block.playedRate = in.status.block.requestedRate;
        return in;
    }

    // What the processor does with an edit.
    void apply(Inputs& in, const Edit& e)
    {
        REQUIRE(e.problem.empty());
        if (e.settings.isObject())
            REQUIRE(in.settings.apply(e.settings));
        if (e.speedCents)
        {
            in.settings.speedCents = *e.speedCents;
            in.status.speedCents = *e.speedCents;
        }
    }

    // A step as the window takes it: one new speed and nothing else (8.1: a direct user action, one gesture).
    double stepped(Inputs& in, int direction)
    {
        const Edit e = stepSpeed(in, direction);
        INFO("a step " << direction << " from " << in.settings.speedCents << " c");
        REQUIRE(e.speedCents.has_value());
        CHECK(e.problem.empty());
        CHECK(e.hint.empty());
        CHECK_FALSE(e.settings.isObject());
        CHECK_FALSE(e.mode.has_value());
        CHECK_FALSE(e.hzFrom.has_value());
        apply(in, e);
        return in.settings.speedCents;
    }

    // RESULT 150 at SOURCE 140 (on "= host"), the key typed, a grid chosen.
    Inputs result150(DeckSettings::Snap snap, const char* key = "A min")
    {
        Inputs in = at(140.0);
        apply(in, typeResult(in, "150"));
        apply(in, typeKey(in, key));
        apply(in, chooseSnap(in, snap));
        REQUIRE(closeTo(in.settings.speedCents, kResult150At140));
        return in;
    }

    constexpr const char* kTapeLimit = "TAPE plays up to 2x";
    constexpr const char* kSpeedLimit = "Speed spans -2400 .. +2400 c";
    constexpr const char* kNewTempo = "FL is at the new tempo: change FL's tempo, as the line at the right says";
}

TEST_CASE("strip: a step lands on the next point of the grid and never past the limits", "[deck][view][strip][step]")
{
    using strip::Snap;
    strip::Strip s;
    s.setting = keys::Setting::DeckOriginalTempo;
    s.hostBpm = 140.0;
    const auto step = [&s](Snap snap, int direction, double maxCents = 2400.0) {
        return strip::steppedCents(snap, s, direction, -2400.0, maxCents);
    };

    // From RESULT 150 at 140 (+119.44 c), off every grid: the first step lands on the grid.
    s.cents = kResult150At140;
    CHECK(step(Snap::Semitone, +1) == 200.0);
    CHECK(step(Snap::Semitone, -1) == 100.0);
    CHECK(closeTo(*step(Snap::Off, +1), kPercent108));
    CHECK(closeTo(*step(Snap::Off, -1), kPercent107));
    s.tuningCents = 7.85;
    CHECK(closeTo(*step(Snap::Key, +1), 192.15));
    CHECK(closeTo(*step(Snap::Key, -1), 92.15));
    // SEMITONE keeps to whole semitones of the speed whatever the tuning; KEY with d0 = 0 is SEMITONE.
    CHECK(step(Snap::Semitone, +1) == 200.0);
    s.tuningCents = 0.0;
    CHECK(step(Snap::Key, +1) == 200.0);

    // TAPE's 2x (+1200 c): reached exactly, then no further; down from it as usual.
    s.cents = 1100.0;
    CHECK(step(Snap::Semitone, +1, 1200.0) == 1200.0);
    s.cents = 1200.0;
    CHECK_FALSE(step(Snap::Semitone, +1, 1200.0).has_value());
    CHECK(step(Snap::Semitone, -1, 1200.0) == 1100.0);
    CHECK_FALSE(step(Snap::Off, +1, 1200.0).has_value());
    CHECK(closeTo(*step(Snap::Off, +1), kPercent201));
    CHECK(closeTo(*step(Snap::Off, -1, 1200.0), kPercent199));
    s.cents = kPercent199;
    CHECK(step(Snap::Off, +1, 1200.0) == 1200.0);
    s.tuningCents = 7.85;
    s.cents = 1192.15;
    CHECK_FALSE(step(Snap::Key, +1, 1200.0).has_value());
    CHECK(closeTo(*step(Snap::Key, +1), 1292.15));
    CHECK(closeTo(*step(Snap::Key, -1, 1200.0), 1092.15));
    s.tuningCents = 0.0;

    // A speed past the limit (typed in THRU, then TAPE): it steps back down one point at a time, never up.
    s.cents = 1500.0;
    CHECK_FALSE(step(Snap::Semitone, +1, 1200.0).has_value());
    CHECK(step(Snap::Semitone, -1, 1200.0) == 1400.0);

    // The parameter's ends, -2400 and +2400 c.
    s.cents = 2350.0;
    CHECK(step(Snap::Semitone, +1) == 2400.0);
    s.cents = 2400.0;
    CHECK_FALSE(step(Snap::Semitone, +1).has_value());
    CHECK_FALSE(step(Snap::Off, +1).has_value());
    s.cents = -2400.0;
    s.tuningCents = 7.85;
    for (const Snap snap : {Snap::Off, Snap::Semitone, Snap::Key})
    {
        INFO("snap " << static_cast<int>(snap));
        CHECK_FALSE(step(snap, -1).has_value());
        CHECK(step(snap, +1).has_value());
    }
    s.cents = -2300.0;
    CHECK(closeTo(*step(Snap::Key, -1), -2307.85));
    s.cents = -2307.85;
    CHECK_FALSE(step(Snap::Key, -1).has_value());
    s.tuningCents = 0.0;
    s.cents = units::centsFromRatio(0.26);  // -74 %
    CHECK(step(Snap::Off, -1) == -2400.0);

    // A landing within 1e-6 c of a limit is the limit, so the window never says "clamped".
    s.cents = 1100.0;
    CHECK(step(Snap::Semitone, +1, 1199.9999996) == 1199.9999996);
    CHECK_FALSE(step(Snap::Semitone, +1, 1199.99).has_value());

    // With a tempo part (8.1's example, the Host in TEMPO lock at 150 over 140): the total steps, the offset follows.
    strip::Strip host;
    host.setting = keys::Setting::HostTempoLock;
    host.hostBpm = 150.0;
    host.declaredBpm = 140.0;
    host.cents = 0.0;
    CHECK(closeTo(*strip::steppedCents(Snap::Semitone, host, +1, -2400.0, 2400.0), 200.0 - kResult150At140));
    CHECK(closeTo(*strip::steppedCents(Snap::Semitone, host, -1, -2400.0, 2400.0), 100.0 - kResult150At140));

    // Nothing for a speed that is not finite, or no direction.
    s.cents = std::numeric_limits<double>::quiet_NaN();
    for (const Snap snap : {Snap::Off, Snap::Semitone, Snap::Key})
        CHECK_FALSE(step(snap, +1).has_value());
    s.cents = 0.0;
    CHECK_FALSE(step(Snap::Semitone, 0).has_value());
}

TEST_CASE("view-model: a semitone step from RESULT 150 at 140 lands on +2 st and +1 st", "[deck][view][step]")
{
    Inputs in = result150(DeckSettings::Snap::Semitone);
    View v = makeView(in);
    CHECK(v.stepUpEnabled);
    CHECK(v.stepDownEnabled);
    CHECK(v.stepUpTip == "Up to +2 st: RESULT 157.145");
    CHECK(v.stepDownTip == "Down to +1 st: RESULT 148.325");

    // A step declares no tempo (X6) and says nothing: the readings, RESULT and the ruler are what follows it.
    const Edit up = stepSpeed(in, +1);
    CHECK_FALSE(up.hasSetting("sourceBpm"));
    CHECK_FALSE(up.hasSetting("originalBpm"));
    CHECK_FALSE(up.hasSetting("manualBpm"));
    CHECK_FALSE(up.hasSetting("tempoRef"));
    CHECK(stepped(in, +1) == 200.0);
    v = makeView(in);
    CHECK(v.rightValue == "157.145");
    CHECK(v.totals.semitones == "+2.000");
    CHECK(v.reading == "B min (10A) exactly");
    CHECK(v.stepUpTip == "Up to +3 st: RESULT 166.489");
    CHECK(v.stepDownTip == "Down to +1 st: RESULT 148.325");

    CHECK(stepped(in, -1) == 100.0);
    v = makeView(in);
    CHECK(v.rightValue == "148.325");
    CHECK(v.reading == "Bb min (3A) exactly");
    CHECK(stepped(in, -1) == 0.0);
    v = makeView(in);
    CHECK(v.rightValue == "140.000");
    CHECK(v.reading == "A min (8A) exactly");
    CHECK(v.stepUpTip == "Up to +1 st: RESULT 148.325");
    CHECK(v.stepDownTip == "Down to -1 st: RESULT 132.142");
    CHECK(stepped(in, -1) == -100.0);
    v = makeView(in);
    CHECK(v.rightValue == "132.142");
    CHECK(v.stepUpTip == "Up to 0 st: RESULT 140.000");
}

TEST_CASE("view-model: a key step lands exactly in tune for the source's tuning", "[deck][view][step]")
{
    // A4 = 442 (+7.85 c): the landings are 100 n - 7.85, each exactly a key at A4 = 440.
    Inputs in = result150(DeckSettings::Snap::Key);
    apply(in, typeTuning(in, "+7.85"));
    View v = makeView(in);
    CHECK(v.stepUpEnabled);
    CHECK(v.stepDownEnabled);
    CHECK(v.stepUpTip == "Up to B min (10A) exactly: RESULT 156.434");
    CHECK(v.stepDownTip == "Down to Bb min (3A) exactly: RESULT 147.654");
    {
        Inputs up = in;
        CHECK(closeTo(stepped(up, +1), 192.15));
        v = makeView(up);
        CHECK(v.reading == "B min (10A) exactly");
        CHECK(v.rightValue == "156.434");
    }
    CHECK(closeTo(stepped(in, -1), 92.15));
    v = makeView(in);
    CHECK(v.reading == "Bb min (3A) exactly");
    CHECK(v.rightValue == "147.654");
    CHECK(closeTo(stepped(in, -1), -7.85));
    v = makeView(in);
    CHECK(v.reading == "A min (8A) exactly");
    CHECK(v.rightValue == "139.367");

    // A4 = 434.9 (-20 c): from +119.44 c the landings are +120 c, a 0.56 c step, and +20 c.
    in = result150(DeckSettings::Snap::Key);
    apply(in, typeTuning(in, "-20"));
    {
        Inputs up = in;
        CHECK(closeTo(stepped(up, +1), 120.0));
        CHECK(makeView(up).rightValue == "150.048");
        CHECK(makeView(up).reading == "Bb min (3A) exactly");
    }
    CHECK(makeView(in).stepUpTip == "Up to Bb min (3A) exactly: RESULT 150.048");
    CHECK(makeView(in).stepDownTip == "Down to A min (8A) exactly: RESULT 141.627");
    CHECK(closeTo(stepped(in, -1), 20.0));
    CHECK(makeView(in).rightValue == "141.627");
    CHECK(makeView(in).reading == "A min (8A) exactly");

    // No tuning: the landings are the whole semitones, named by the key.
    in = result150(DeckSettings::Snap::Key);
    CHECK(makeView(in).stepUpTip == "Up to B min (10A) exactly: RESULT 157.145");
    CHECK(stepped(in, +1) == 200.0);

    // No key typed: KEY still steps (d0 alone sets the grid); the landing is named in semitones.
    in = result150(DeckSettings::Snap::Key, "");
    REQUIRE(in.settings.key.isEmpty());
    v = makeView(in);
    CHECK(v.stepUpEnabled);
    CHECK(v.stepUpTip == "Up to +2 st exactly: RESULT 157.145");
    CHECK(v.stepDownTip == "Down to +1 st exactly: RESULT 148.325");
    CHECK(stepped(in, +1) == 200.0);

    // Camelot first, as the window's KEY NAMES say.
    in = result150(DeckSettings::Snap::Key);
    apply(in, typeTuning(in, "+7.85"));
    in.window.notation = keys::Notation::CamelotFirst;
    v = makeView(in);
    CHECK(v.stepUpTip == "Up to 10A (B min) exactly: RESULT 156.434");
    CHECK(v.stepDownTip == "Down to 3A (Bb min) exactly: RESULT 147.654");
}

TEST_CASE("view-model: a 1 % step moves to the next whole percent", "[deck][view][step]")
{
    // OFF: the `1 %` pill. One tick of the default +/-10 % ruler, as the % reading and RESULT say it.
    Inputs in = result150(DeckSettings::Snap::Off);
    View v = makeView(in);
    CHECK(v.stepUpTip == "Up to +8 %: RESULT 151.200");
    CHECK(v.stepDownTip == "Down to +7 %: RESULT 149.800");
    {
        Inputs up = in;
        CHECK(closeTo(stepped(up, +1), kPercent108));
        v = makeView(up);
        CHECK(v.totals.percent == "+8.000");
        CHECK(v.rightValue == "151.200");
    }
    CHECK(closeTo(stepped(in, -1), kPercent107));
    v = makeView(in);
    CHECK(v.totals.percent == "+7.000");
    CHECK(v.rightValue == "149.800");

    // A typed "+7 %" is on the grid: a whole percent each way.
    apply(in, typeTotal(in, strip::Field::Percent, "+7"));
    {
        Inputs down = in;
        CHECK(closeTo(stepped(down, -1), kPercent106));
        CHECK(makeView(down).totals.percent == "+6.000");
        CHECK(makeView(down).rightValue == "148.400");
    }
    CHECK(closeTo(stepped(in, +1), kPercent108));
    CHECK(makeView(in).totals.percent == "+8.000");

    // From 0.
    v = makeView(at(140.0));
    CHECK(v.stepUpTip == "Up to +1 %: RESULT 141.400");
    CHECK(v.stepDownTip == "Down to -1 %: RESULT 138.600");
    // OFF leaves the ruler free: a drag is on the fine grid, not on whole percents.
    CHECK(closeTo(*faderTo(at(140.0), 3.35).speedCents, cents(1.0335)));
}

TEST_CASE("view-model: steps stop at 2x in TAPE and at -2400 and +2400 c", "[deck][view][step]")
{
    // TAPE: up to +1200 c, exactly, with no hint; then the button is off and says why.
    Inputs in = tapeAt(140.0, 1100.0, EngineState::Locked);
    apply(in, chooseSnap(in, DeckSettings::Snap::Semitone));
    CHECK(makeView(in).stepUpEnabled);
    CHECK(stepped(in, +1) == 1200.0);
    CHECK(makeView(in).rightValue == "280.000");
    View v = makeView(in);
    CHECK_FALSE(v.stepUpEnabled);
    CHECK(v.stepUpTip == kTapeLimit);
    CHECK(v.stepDownEnabled);
    CHECK(stepSpeed(in, +1).empty());
    CHECK(wheelStep(in, +1, false).empty());
    CHECK(stepped(in, -1) == 1100.0);

    // THRU plays nothing faster: a step is a calculator move, up to +2400 c.
    Inputs thru = at(140.0, 1200.0);
    apply(thru, chooseSnap(thru, DeckSettings::Snap::Semitone));
    CHECK(makeView(thru).stepUpEnabled);
    CHECK(stepped(thru, +1) == 1300.0);
    thru.settings.speedCents = 2400.0;
    v = makeView(thru);
    CHECK_FALSE(v.stepUpEnabled);
    CHECK(v.stepUpTip == kSpeedLimit);
    CHECK(v.stepDownEnabled);

    // The bottom, -2400 c (-75 %), for every grid.
    for (const auto snap : {DeckSettings::Snap::Off, DeckSettings::Snap::Semitone, DeckSettings::Snap::Key})
    {
        INFO("snap " << static_cast<int>(snap));
        Inputs low = at(140.0, -2400.0);
        low.settings.snap = snap;
        low.settings.tuningCents = 7.85;
        v = makeView(low);
        CHECK_FALSE(v.stepDownEnabled);
        CHECK(v.stepDownTip == kSpeedLimit);
        CHECK(v.stepUpEnabled);
        CHECK(stepSpeed(low, -1).empty());
    }

    // TAPE with 1 %: from +99 % the next is 2x itself, with no "clamped" hint; then the button is off.
    Inputs percent = tapeAt(140.0, kPercent199, EngineState::Locked);
    const Edit toTop = stepSpeed(percent, +1);
    REQUIRE(toTop.speedCents.has_value());
    CHECK(*toTop.speedCents == 1200.0);
    CHECK(toTop.hint.empty());
    apply(percent, toTop);
    CHECK_FALSE(makeView(percent).stepUpEnabled);

    // TAPE with KEY at A4 = 442: the last landing under 2x is +1192.15 c.
    Inputs key = tapeAt(140.0, 1192.15, EngineState::Locked);
    key.settings.snap = DeckSettings::Snap::Key;
    key.settings.tuningCents = 7.85;
    CHECK_FALSE(makeView(key).stepUpEnabled);
    CHECK(closeTo(stepped(key, -1), 1092.15));

    // A speed past 2x in TAPE (typed in THRU first): up is off, down steps one point at a time.
    Inputs past = tapeAt(140.0, 1500.0, EngineState::Locked);
    past.settings.snap = DeckSettings::Snap::Semitone;
    v = makeView(past);
    CHECK_FALSE(v.stepUpEnabled);
    CHECK(v.stepUpTip == kTapeLimit);
    CHECK(v.stepDownEnabled);
    CHECK(v.stepDownTip == "Down to +14 st: RESULT 314.289");
    CHECK(stepped(past, -1) == 1400.0);

    // Past the ruler's span the thumb pins at its end and the value over it says the speed.
    Inputs wide = result150(DeckSettings::Snap::Semitone);
    CHECK(stepped(wide, +1) == 200.0);
    v = makeView(wide);
    CHECK(closeTo(v.faderPercent, 12.246204830937302, 1e-6));
    CHECK(v.faderText == "+12.246 %");
    CHECK(v.faderHigh == 10.0);

    // Into TAPE's shaded part (nothing banked): the step is taken, as a ruler position is (8.8).
    Inputs starved = tapeAt(140.0, 0.0, EngineState::Starved);
    starved.settings.snap = DeckSettings::Snap::Semitone;
    v = makeView(starved);
    REQUIRE(v.shadeTo > v.shadeFrom);
    CHECK(v.stepUpEnabled);
    CHECK(stepped(starved, +1) == 100.0);

    // A reopened TAPE save waiting for its resume is THRU: its limit is +2400 c.
    Inputs reopened = at(140.0, 1200.0);
    reopened.settings.mode = DeckMode::Tape;
    reopened.status.resumePending = 1;
    reopened.status.resumeCents = 1200.0;
    reopened.settings.snap = DeckSettings::Snap::Semitone;
    REQUIRE_FALSE(tapeSelected(reopened));
    CHECK(makeView(reopened).stepUpEnabled);
    CHECK(stepped(reopened, +1) == 1300.0);
}

TEST_CASE("view-model: at the new tempo the steps are off and the advice names FL's tempo", "[deck][view][step]")
{
    // The ratio is fixed by two tempos: a step would add a speed that is not varispeed (8.5).
    Inputs in = at(140.0);
    in.settings.tempoRef = DeckSettings::TempoRef::New;
    in.settings.originalBpm = 125.0;
    apply(in, typeKey(in, "A min"));
    apply(in, chooseSnap(in, DeckSettings::Snap::Semitone));
    View v = makeView(in);
    CHECK_FALSE(v.stepUpEnabled);
    CHECK_FALSE(v.stepDownEnabled);
    CHECK(v.stepUpTip == kNewTempo);
    CHECK(v.stepDownTip == kNewTempo);
    CHECK(stepSpeed(in, +1).empty());
    CHECK(stepSpeed(in, -1).empty());
    CHECK(v.snapAdvice == "set FL to 140.308 for exactly +2 st");

    // One rule there, whatever the grid: with OFF the advice beside the buttons is the landing.
    apply(in, chooseSnap(in, DeckSettings::Snap::Off));
    v = makeView(in);
    CHECK_FALSE(v.stepUpEnabled);
    CHECK_FALSE(v.stepDownEnabled);
    CHECK(v.snapAdvice.empty());
    CHECK(v.landing == "B min exactly with the project at 140.308; Bb min at 132.433");

    // The wheel moves the range's fine step, unsnapped, as before.
    apply(in, chooseSnap(in, DeckSettings::Snap::Semitone));
    const Edit wheel = wheelStep(in, +1, false);
    REQUIRE(wheel.speedCents.has_value());
    CHECK(closeTo(*wheel.speedCents, 0.8654006923848617));

    // Without ORIGINAL typed, the same.
    in.settings.originalBpm.reset();
    v = makeView(in);
    CHECK_FALSE(v.stepUpEnabled);
    CHECK(v.stepUpTip == kNewTempo);
}

TEST_CASE("view-model: the wheel steps on the grid and Shift moves one fine step off it", "[deck][view][step]")
{
    // A notch is a step on the grid: from +119.44 c up to +2 st, down to +1 st. Before, the wheel moved one fine step
    // and the snap took it back, so both ways gave +1 st.
    Inputs in = result150(DeckSettings::Snap::Semitone);
    CHECK(wheelStep(in, +1, false).speedCents == 200.0);
    CHECK(wheelStep(in, -1, false).speedCents == 100.0);
    {
        const double onGrid = strip::onGrid(makeView(in).faderPercent, 0.05);
        CHECK(faderTo(in, onGrid + 0.05).speedCents == 100.0);
        CHECK(faderTo(in, onGrid - 0.05).speedCents == 100.0);
    }
    // OFF: 1 %.
    Inputs off = at(140.0);
    CHECK(closeTo(*wheelStep(off, +1, false).speedCents, kPercent101));

    // Shift: one fine step of the range from the speed's place on its grid, not snapped. At +1 st (5.946 %) under the
    // semitone grid, range 10: 5.95 % on the 0.05 % grid, then 6.00 % or 5.90 %.
    in.settings.speedCents = 100.0;
    CHECK(closeTo(*wheelStep(in, +1, true).speedCents, kPercent106));
    CHECK(closeTo(*wheelStep(in, -1, true).speedCents, cents(1.059)));
    // Not held to the ruler's span: from +2 st (12.246 %) at range 10, 12.25 % then 12.30 %, not back to +10 %.
    in.settings.speedCents = 200.0;
    CHECK(closeTo(*wheelStep(in, +1, true).speedCents, cents(1.123)));
    CHECK(closeTo(*wheelStep(in, -1, true).speedCents, cents(1.122)));
    // Range 6's fine step is 0.02 %; WIDE's 0.5 %.
    in.settings.speedCents = 0.0;
    in.settings.faderRange = "6";
    CHECK(closeTo(*wheelStep(in, +1, true).speedCents, cents(1.0002)));
    in.settings.faderRange = "WIDE";
    CHECK(closeTo(*wheelStep(in, -1, true).speedCents, cents(0.995)));

    // A Shift-drag is not snapped either; a plain drag still is.
    Inputs drag = at(140.0);
    drag.settings.faderRange = "16";
    apply(drag, chooseSnap(drag, DeckSettings::Snap::Semitone));
    CHECK(closeTo(*faderTo(drag, 7.03, true).speedCents, cents(1.0705)));
    CHECK(faderTo(drag, 7.03).speedCents == 100.0);
    CHECK(faderTo(drag, 7.03, false).speedCents == 100.0);

    // At a limit neither the wheel nor its fine step moves, and nothing is said.
    Inputs top = tapeAt(140.0, 1200.0, EngineState::Locked);
    top.settings.snap = DeckSettings::Snap::Semitone;
    CHECK(wheelStep(top, +1, false).empty());
    top.settings.faderRange = "WIDE";
    CHECK(wheelStep(top, +1, true).empty());
    CHECK(closeTo(*wheelStep(top, -1, true).speedCents, cents(1.995)));
    Inputs bottom = at(140.0, -2400.0);
    bottom.settings.faderRange = "WIDE";
    CHECK(wheelStep(bottom, -1, true).empty());
    CHECK(wheelStep(bottom, -1, false).empty());
    CHECK(wheelStep(bottom, 0, false).empty());
}
