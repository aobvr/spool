// The Deck window's view-model for MS3 (PLAN T3.07; DESIGN 6.6.2 to 6.6.6, 6.7, 8.7, 8.8), label "deck":
//   - the state line and badge in the MS3 states: PRIMING with its length, time left and cause, LOOP with the audio's
//     age and the next splice, LOOP NOT REPEATING, a loop longer than the ring, PRE-ROLL, the gestures and RETURNING;
//   - "hearing bar X, FL at Y" in BEHIND and on the corridor meter, with the loop's span;
//   - the fader's shading from the engine's reach, and what a bank or loop slip buys;
//   - the lookahead (what it buys, PENDING, the cap while reported), the report switch, the loop control, the monitor
//     trim and "reopen in TAPE", with the edits they make;
//   - the gesture buttons' labels from the settings;
//   - the texts no longer send the user to Hosts, which are parked with MS2;
//   - every engine state has a state line;
//   - the tab layout's texts (docs/design/deck-layout.md): the instruction lines split into the guidance, the
//     warnings and the sentence beside PRINT ON EXPORT with nothing lost, and the status line's detail.

#include "DeckViewModel.h"

#include "common/Notifications.h"

#include "spool_core/CorridorEngine.h"
#include "spool_core/GesturePlan.h"
#include "spool_core/LoopTracker.h"
#include "spool_core/Units.h"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstddef>
#include <string>
#include <vector>

using namespace spool;
using namespace spool::deck;
using namespace spool::deck::view;

namespace
{
    constexpr double kRate = 48000.0;

    double cents(double ratio)
    {
        return 1200.0 * std::log2(ratio);
    }

    bool contains(const std::string& text, const std::string& part)
    {
        return text.find(part) != std::string::npos;
    }

    Inputs tapeAt(double hostBpm, double speedCents, EngineState state)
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
        in.status.block.ppqValid = 1;
        in.status.placement = static_cast<int>(Placement::Master);
        in.status.notificationSeen = 1;
        return in;
    }

    // A loop of `bars` 4/4 bars at the host's tempo, as the engine reports it.
    void withLoop(Inputs& in, double bars, LoopStatus status = LoopStatus::Confirmed)
    {
        auto& b = in.status.block;
        b.loopStatus = static_cast<int>(status);
        b.loopSource = static_cast<int>(LoopSource::HostPoints);
        b.loopBeats = 4.0 * bars;
        b.loopSamples = 4.0 * bars * 60.0 * kRate / b.hostBpm;
        b.loopFitsRing = 1;
        b.loopTempoSteady = 1;
    }

    void apply(Inputs& in, const Edit& e)
    {
        REQUIRE(e.problem.empty());
        if (e.settings.isObject())
            REQUIRE(in.settings.apply(e.settings));
        if (e.speedCents)
            in.settings.speedCents = *e.speedCents;
    }
}

TEST_CASE("window view: PRIMING says the loop's length the time left and the cause", "[deck][view][window-v2]")
{
    Inputs in = tapeAt(140.0, cents(150.0 / 140.0), EngineState::Priming);
    in.status.block.playedRate = 1.0;
    withLoop(in, 4.0, LoopStatus::Provisional);
    in.status.block.primingLeft = static_cast<std::int64_t>(3.2 * kRate);
    View v = makeView(in);
    CHECK(v.state == "1.00x (PRIMING 4 bars - 3.2 s left)");
    CHECK(v.badge == "1.00x (PRIMING)");
    CHECK(v.badgeTone == Tone::Dim);

    // A restart gives its cause (6.6.4: "pattern changed").
    in.status.block.loopCause = static_cast<int>(LoopCause::HostLoopChanged);
    CHECK(makeView(in).state == "1.00x (PRIMING 4 bars - 3.2 s left) - pattern changed");

    // FL sends its loop points from the first block, the whole song with no loop: nothing proves a loop yet (M4).
    in.status.block.loopCause = 0;
    in.status.block.loopStatus = static_cast<int>(LoopStatus::Seeded);
    in.status.block.loopBeats = 0.0;
    in.status.block.loopSamples = 0.0;
    CHECK(makeView(in).state == "1.00x (PRIMING) - loop not yet known");

    // Bars that are not whole are told in beats.
    withLoop(in, 1.5, LoopStatus::Provisional);
    CHECK(contains(makeView(in).state, "PRIMING 6 beats - "));
    withLoop(in, 1.0, LoopStatus::Provisional);
    CHECK(contains(makeView(in).state, "PRIMING 1 bar - "));
}

TEST_CASE("window view: LOOP gives the audio's age the longest age and the next splice", "[deck][view][window-v2]")
{
    // 8.7: TAPE on the Master, project at 125, result 140, looping four bars.
    Inputs in = tapeAt(125.0, cents(140.0 / 125.0), EngineState::Loop);
    withLoop(in, 4.0);
    in.status.block.slipReady = 1;
    in.status.block.lag = 2.3 * kRate - 66.0;
    in.status.block.nextSpliceIn = static_cast<std::int64_t>(19.0 * kRate);
    View v = makeView(in);
    CHECK(v.state == "LOOP 4 bars - audio 2.3 s old (max 7.7 s) - next splice in 0:19");
    CHECK(v.badge == "TRUE VARISPEED");

    // At the wall, waiting up to a beat for the first planned splice, the head plays 1.00x: no TRUE VARISPEED (PU16).
    in.status.block.playedRate = 1.0;
    CHECK(makeView(in).badge == "1.00x");
    in.status.block.playedRate = in.status.block.requestedRate;

    // The tempo moved inside the last pass: slip waits, and the line says so (6.6.4).
    in.status.block.loopTempoSteady = 0;
    CHECK(makeView(in).state == "LOOP 4 bars - audio 2.3 s old (max 7.7 s) - tempo moved: no splice until it holds a pass");
    in.status.block.loopTempoSteady = 1;

    // No splice due: no timer.
    in.status.block.nextSpliceIn = -1;
    CHECK(makeView(in).state == "LOOP 4 bars - audio 2.3 s old (max 7.7 s)");

    // The meter shows one loop's span and the bar being heard against FL's.
    in.status.block.heardKnown = 1;
    in.status.block.heardHasPpq = 1;
    in.status.block.heardPpq = 4.0 * 36.2;
    in.status.block.ppq = 4.0 * 37.4;
    v = makeView(in);
    CHECK(std::abs(v.loopSeconds - 4.0 * 4.0 * 60.0 / 125.0) < 1e-9);
    CHECK(v.loopText == "one loop = 7.68 s");
    CHECK(v.hearing == "hearing bar 37.2, FL at 38.4");
    CHECK(v.corridorText == "audio 2.30 s old");
}

TEST_CASE("window view: LOOP NOT REPEATING and a loop longer than the ring", "[deck][view][window-v2]")
{
    // A refused splice at the near wall: STARVED, with the reason on the state line in the warning colour (8.8).
    Inputs in = tapeAt(140.0, cents(150.0 / 140.0), EngineState::Starved);
    in.status.block.playedRate = 1.0;
    withLoop(in, 4.0);
    in.status.block.notRepeating = 1;
    View v = makeView(in);
    CHECK(v.state == "1.00x (STARVED) - LOOP NOT REPEATING");
    CHECK(v.stateTone == Tone::Warning);

    // A typed length the audio did not confirm.
    in.status.block.notRepeating = 0;
    in.status.block.loopStatus = static_cast<int>(LoopStatus::NotRepeating);
    in.status.block.loopSource = static_cast<int>(LoopSource::Typed);
    CHECK(makeView(in).state == "1.00x (STARVED) - LOOP NOT REPEATING");

    // 6.6.4: a loop that does not fit the ring with a second to spare: 32 bars at 125 is 61.44 s.
    Inputs longLoop = tapeAt(125.0, cents(140.0 / 125.0), EngineState::Starved);
    longLoop.status.block.playedRate = 1.0;
    withLoop(longLoop, 32.0, LoopStatus::Provisional);
    longLoop.status.block.loopFitsRing = 0;
    v = makeView(longLoop);
    CHECK(v.state == "1.00x (STARVED) - loop longer than the ring");
    CHECK(contains(v.lines.front().text, "the 32-bar loop is longer than the 60 s ring: set the ring to 70 s (used from the "
                                         "next stop)"));
}

TEST_CASE("window view: PRE-ROLL counts down and tells the lookahead's silence apart", "[deck][view][window-v2]")
{
    Inputs in = tapeAt(140.0, cents(150.0 / 140.0), EngineState::PreRoll);
    in.status.block.preRoll = 24275;
    in.status.block.preRollLeft = static_cast<std::int64_t>(0.37 * kRate);
    in.status.block.preRollLoop = 1;
    View v = makeView(in);
    CHECK(v.state == "PRE-ROLL 0.37 s of 0.51 s");
    CHECK(v.badge == "PRE-ROLL");

    in.status.block.preRollLoop = 0;
    in.status.block.preRoll = static_cast<std::int64_t>(2.0 * kRate);
    in.status.block.preRollLeft = static_cast<std::int64_t>(1.42 * kRate);
    v = makeView(in);
    CHECK(v.state == "PRE-ROLL 1.42 s of 2.00 s: the lookahead fills");
}

TEST_CASE("window view: the gestures and RETURNING on the state line", "[deck][view][window-v2]")
{
    Inputs in = tapeAt(140.0, 0.0, EngineState::Gesture);
    in.status.block.gesture = static_cast<int>(GestureKind::Dip);
    in.status.block.gestureLeft = static_cast<std::int64_t>(1.2 * kRate);
    in.status.block.playedRate = 0.5;
    View v = makeView(in);
    CHECK(v.state == "DIP - 1.2 s left");
    CHECK(v.badge == "TRUE VARISPEED");

    in.status.block.gesture = static_cast<int>(GestureKind::Stopped);
    in.status.block.gestureLeft = -1;
    in.status.block.playedRate = 0.0;
    v = makeView(in);
    CHECK(v.state == "STOPPED (tape stop): silent until STOP is let go");
    CHECK(v.badge == "TAPE STOPPED");

    in.status.block.gesture = static_cast<int>(GestureKind::CatchUp);
    in.status.block.gestureLeft = static_cast<std::int64_t>(0.5 * kRate);
    in.status.block.playedRate = 2.0;
    CHECK(makeView(in).state == "CATCH-UP - 0.5 s left");

    // 6.6.3: "RETURN in 0.4 bar", in bars of the host's time signature.
    Inputs back = tapeAt(140.0, 0.0, EngineState::Returning);
    back.status.block.returnPending = 1;
    back.status.block.returnBeatsLeft = 1.6;
    back.status.block.beatsPerBar = 4.0;
    back.status.block.playedRate = 1.0;
    CHECK(makeView(back).state == "RETURN in 0.4 bar");
}

TEST_CASE("window view: BEHIND names the bar being heard and the engine's time to a full ring", "[deck][view][window-v2]")
{
    // 8.8: "BEHIND 4.00 s - hearing bar 37.2, FL at 39.7 - ring full in 14:00".
    Inputs in = tapeAt(150.0, cents(140.0 / 150.0), EngineState::Behind);
    in.status.block.lag = 4.0 * kRate;
    in.status.block.heardKnown = 1;
    in.status.block.heardHasPpq = 1;
    in.status.block.heardPpq = 4.0 * 36.2;
    in.status.block.ppq = 4.0 * 38.7;
    in.status.block.ringFullIn = static_cast<std::int64_t>(14.0 * 60.0 * kRate);
    CHECK(makeView(in).state == "BEHIND 4.00 s - hearing bar 37.2, FL at 39.7 - ring full in 14:00");

    // In 3/4 the bars are three beats.
    in.status.block.beatsPerBar = 3.0;
    in.status.block.heardPpq = 3.0 * 10.5;
    in.status.block.ppq = 3.0 * 11.0;
    CHECK(contains(makeView(in).state, "hearing bar 11.5, FL at 12.0"));
}

TEST_CASE("window view: the fader is shaded from the engine's reach", "[deck][view][window-v2]")
{
    Inputs in = tapeAt(140.0, cents(150.0 / 140.0), EngineState::Starved);
    in.status.block.reachMaxRate = 1.0;
    View v = makeView(in);
    CHECK(v.shadeFrom == 0.0);
    CHECK(v.shadeTo == v.faderHigh);

    // Loop slip ready: any speed up to 2x is honoured for as long as the loop runs.
    in.status.block.engineState = static_cast<int>(EngineState::Loop);
    in.status.block.reachMaxRate = 2.0;
    in.status.block.reachUnlimited = 1;
    v = makeView(in);
    CHECK(v.shadeFrom >= v.shadeTo);
    CHECK(v.bankText == "loop slip: up to 2x for as long as the loop runs");

    // A pre-roll's bank (reach 2x, not unlimited) is no reason to shade, though nothing is banked yet.
    in.status.block.engineState = static_cast<int>(EngineState::PreRoll);
    in.status.block.reachUnlimited = 0;
    in.status.block.bank = 0.0;
    v = makeView(in);
    CHECK(v.shadeFrom >= v.shadeTo);

    // WIDE reaches +100 %: nothing above 2x shows; with the reach at 1.00x everything above 0 % is shaded.
    in.settings.faderRange = "WIDE";
    in.status.block.reachMaxRate = 1.0;
    v = makeView(in);
    CHECK(v.shadeFrom == 0.0);
    CHECK(v.shadeTo == 100.0);

    // Slowing down is never shaded.
    in.settings.speedCents = cents(130.0 / 140.0);
    v = makeView(in);
    CHECK(v.shadeFrom == 0.0);
}

TEST_CASE("window view: the lookahead says what it buys and when it waits", "[deck][view][window-v2]")
{
    // 8.7: "2.00 s buys 0:16" at 125 -> 140.
    Inputs in = tapeAt(125.0, cents(140.0 / 125.0), EngineState::Starved);
    in.settings.lookaheadSec = 2.0;
    in.status.lookaheadSeconds = 2.0;
    View v = makeView(in);
    CHECK(v.lookahead == "2.00");
    CHECK(v.lookaheadBuys == "2.00 s buys 0:16");
    CHECK(v.lookaheadTag.empty());

    in.status.block.lookaheadPending = 1;
    v = makeView(in);
    CHECK(v.lookaheadTag == "PENDING - stop the transport to apply");

    in.status.block.lookaheadPending = 0;
    in.settings.reportLookahead = true;
    in.status.reportLookahead = 1;
    in.status.block.lookaheadCapped = 1;
    v = makeView(in);
    CHECK(v.reportLookahead);
    CHECK(v.lookaheadTag == "capped at 0.50 s while reported");

    // Slower or at 1.00x a lookahead buys nothing.
    in.settings.speedCents = cents(120.0 / 125.0);
    CHECK(makeView(in).lookaheadBuys == "a lookahead serves speed-ups only");

    // The edits.
    Edit e = typeLookahead(in, "2.5 s");
    CHECK(e.setting("lookaheadSec") == juce::var(2.5));
    e = typeLookahead(in, "90");
    CHECK(e.setting("lookaheadSec") == juce::var(60.0));
    CHECK_FALSE(e.hint.empty());
    CHECK_FALSE(typeLookahead(in, "soon").problem.empty());
    in.settings.reportLookahead = false;
    in.settings.lookaheadSec = 2.0;
    e = setReportLookahead(in, true);
    CHECK(static_cast<bool>(e.setting("reportLookahead")));
    CHECK(e.hint == "reported, a lookahead is at most 0.50 s: 2.00 s is cut to 0.50 s");
    CHECK(e.hint.find("Host") == std::string::npos);
}

TEST_CASE("window view: the loop control trim and reopen in TAPE", "[deck][view][window-v2]")
{
    Inputs in = tapeAt(140.0, cents(150.0 / 140.0), EngineState::Starved);
    View v = makeView(in);
    CHECK(v.loopSetting == DeckSettings::LoopSlip::Auto);
    CHECK(v.loopBars == "4");

    Edit e = chooseLoop(in, DeckSettings::LoopSlip::Off);
    CHECK(e.setting("loopSlip").toString() == "OFF");
    e = typeLoopBars(in, "8");
    CHECK(e.setting("loopSlip").toString() == "TYPED");
    CHECK(e.setting("loopBars") == juce::var(8));
    apply(in, e);
    v = makeView(in);
    CHECK(v.loopSetting == DeckSettings::LoopSlip::Typed);
    CHECK(v.loopBars == "8");
    CHECK_FALSE(typeLoopBars(in, "0").problem.empty());
    CHECK_FALSE(typeLoopBars(in, "100").problem.empty());

    // The ring (6.14 ringSec, 10 .. 300 s): what a long loop needs, used from the next stop.
    e = typeRing(in, "120");
    CHECK(e.setting("ringSec") == juce::var(120.0));
    CHECK(e.hint == "the 120 s ring is used from the next stop");
    CHECK(typeRing(in, "5").setting("ringSec") == juce::var(10.0));
    CHECK_FALSE(typeRing(in, "long").problem.empty());

    // 6.6.6: the monitor trim's steps.
    e = chooseTrim(in, -3.0);
    CHECK(e.setting("monitorTrimDb") == juce::var(-3.0));
    apply(in, e);
    v = makeView(in);
    CHECK(v.trimIndex == 2);
    CHECK(v.trimText == "trim -3 dB");

    // 6.14 restoreTape: the Deck saved in TAPE reopens in TAPE.
    e = setRestoreTape(in, true);
    CHECK(static_cast<bool>(e.setting("restoreTape")));
    apply(in, e);
    CHECK(makeView(in).restoreTape);
    // And off again.
    e = setRestoreTape(in, false);
    REQUIRE(e.setting("restoreTape").isBool());
    CHECK_FALSE(static_cast<bool>(e.setting("restoreTape")));
    apply(in, e);
    CHECK_FALSE(makeView(in).restoreTape);
}

TEST_CASE("window view: the gesture buttons say what they do", "[deck][view][window-v2]")
{
    Inputs in = tapeAt(140.0, 0.0, EngineState::Locked);
    View v = makeView(in);
    // 8.7: "[ STOP 500 ms ]   [ DIP x0.5 1 bar ]   [ BEND -/+ 4 % ]   [ RETURN bar ]"
    CHECK(v.stopLabel == "STOP 500 ms");
    CHECK(v.dipLabel == "DIP x0.5 1 bar");
    CHECK(v.bendLabel == "BEND -/+ 4 %");
    CHECK(v.returnLabel == "RETURN bar");
    CHECK(v.gesturesEnabled);

    in.settings.dipBeats = 2.0;
    in.settings.dipRatio = 0.25;
    in.settings.returnQuant = DeckSettings::ReturnQuant::Beat;
    in.settings.stopMs = 1200.0;
    v = makeView(in);
    CHECK(v.dipLabel == "DIP x0.25 2 beats");
    CHECK(v.returnLabel == "RETURN beat");
    CHECK(v.stopLabel == "STOP 1200 ms");
    in.settings.returnQuant = DeckSettings::ReturnQuant::Off;
    CHECK(makeView(in).returnLabel == "RETURN now");

    // Gestures act only while TAPE plays (T3.04).
    CHECK_FALSE(makeView(tapeAt(140.0, 0.0, EngineState::Stopped)).gesturesEnabled);
}

TEST_CASE("window view: no text sends the user to Hosts", "[deck][view][window-v2]")
{
    // The Host is parked with MS2 (2026-12-11): the Deck's own routes only.
    Inputs track = tapeAt(140.0, cents(150.0 / 140.0), EngineState::Starved);
    track.status.placement = static_cast<int>(Placement::Track);
    Inputs inspector;
    inspector.status.sampleRate = kRate;
    inspector.status.block.hostTempoValid = 1;
    inspector.status.block.hostBpm = 124.0;
    inspector.status.effectiveBpm = 124.0;
    inspector.settings.tempoRef = DeckSettings::TempoRef::New;
    inspector.settings.originalBpm = 128.0;
    inspector.settings.key = "A min";
    Inputs faster = tapeAt(150.0, cents(160.0 / 150.0), EngineState::Starved);
    for (const Inputs* in : {&track, &inspector, &faster})
    {
        const View v = makeView(*in);
        for (const auto& line : v.lines)
        {
            INFO(line.text);
            CHECK(line.text.find("Host") == std::string::npos);
            CHECK(line.text.find("(MS") == std::string::npos);
        }
        CHECK(v.keepTempo.find("Host") == std::string::npos);
    }
    CHECK(makeView(track).lines.front().text == "On a track or bus: a held speed drifts this track 4.29 s/min against the others. "
                                                "Use the gestures for moves that come back in time.");
    CHECK(makeView(inspector).keepTempo == "keep 124.000: shift the vocal -45.04 c (no longer pure varispeed), or retune the beat "
                                           "+45.04 c (its channels' pitch)");
    // 8.8: what a speed-up with nothing banked needs, with the Deck's own figures.
    CHECK(makeView(faster).lines.front().text == "To hear 160.000 now: loop a section (a 4-bar loop pre-rolls 0.45 s), or set a "
                                                 "lookahead (2.00 s buys 0:30). For the faster file, arm PRINT ON EXPORT or drop FL's "
                                                 "export on Print.");
}

TEST_CASE("window view: every engine state has a state line and a known loop names its own pre-roll", "[deck][view][window-v2]")
{
    for (int state = static_cast<int>(EngineState::Stopped); state <= static_cast<int>(EngineState::Returning); ++state)
    {
        INFO("state " << state);
        Inputs in = tapeAt(140.0, cents(150.0 / 140.0), static_cast<EngineState>(state));
        withLoop(in, 4.0);
        CHECK_FALSE(makeView(in).state.empty());
    }

    // 8.8: "a known loop pre-rolls 0.89 s" (125 -> 140, 4 bars).
    Inputs in = tapeAt(125.0, cents(140.0 / 125.0), EngineState::Starved);
    withLoop(in, 4.0, LoopStatus::Seeded);
    const double expected = CorridorEngine::preRollSamples(4.0 * 4.0 * 60.0 * kRate / 125.0, 60.0 * kRate / 125.0, 1.12, kRate) / kRate;
    CHECK(std::abs(expected - 0.894) < 0.001);
    CHECK(contains(makeView(in).lines.front().text, "(this 4-bar loop pre-rolls 0.89 s)"));
}

//==================================================================================================
// The tab layout's texts (docs/design/deck-layout.md): the status line carries the state while the tape plays and
// the guidance otherwise, the warnings stand on their own, and the export line is said in short beside PRINT ON
// EXPORT. `lines` keeps its contents; the new fields only sort them.

namespace
{
    // The Deck in THRU at a host tempo, on the Master.
    Inputs thruAt(double hostBpm, double speedCents = 0.0)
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
        in.status.placement = static_cast<int>(Placement::Master);
        in.status.notificationSeen = 1;
        return in;
    }

    bool startsWith(const std::string& text, const std::string& start)
    {
        return text.rfind(start, 0) == 0;
    }
}

TEST_CASE("tabs view: the lines are split into guide export and warnings without loss", "[deck][view][tabs]")
{
    const std::string standingWarning = common::notifications::kStandingExportWarning;
    const std::string automatedSpeed = common::notifications::kAutomatedSpeedLine;

    struct Case
    {
        const char* name;
        Inputs in;
        std::size_t warnings;
    };
    std::vector<Case> cases;

    cases.push_back({"THRU default", thruAt(140.0), 0});

    Inputs loop = tapeAt(140.0, cents(150.0 / 140.0), EngineState::Loop);
    withLoop(loop, 4.0);
    cases.push_back({"TAPE LOOP", loop, 0});

    Inputs starved = tapeAt(140.0, cents(150.0 / 140.0), EngineState::Starved);
    starved.status.block.playedRate = 1.0;
    cases.push_back({"TAPE STARVED", starved, 0});

    cases.push_back({"TAPE STOPPED", tapeAt(140.0, cents(150.0 / 140.0), EngineState::Stopped), 0});

    Inputs inspector = thruAt(124.0);
    inspector.settings.tempoRef = DeckSettings::TempoRef::New;
    inspector.settings.originalBpm = 128.0;
    cases.push_back({"THRU at the new tempo", inspector, 0});

    Inputs warned = tapeAt(150.0, cents(140.0 / 150.0), EngineState::Behind);
    warned.status.standingWarning = 1;
    warned.status.speedAutomated = 1;
    cases.push_back({"TAPE with the standing warning and an automated speed", warned, 2});

    Inputs standing = thruAt(140.0, cents(150.0 / 140.0));
    standing.status.standingWarning = 1;
    cases.push_back({"THRU with the standing warning", standing, 1});

    for (const Case& c : cases)
    {
        INFO(c.name);
        const View v = makeView(c.in);
        REQUIRE_FALSE(v.lines.empty());

        // Every line has exactly one home: the guide, the export line (said in short beside PRINT ON EXPORT), or the
        // warnings.
        std::string guide;
        std::vector<Line> warnings;
        std::size_t exportLines = 0;
        for (const Line& line : v.lines)
        {
            INFO(line.text);
            const bool isExport = startsWith(line.text, "Export");
            const bool inGuide = contains(v.guide, line.text);
            bool inWarnings = false;
            for (const Line& warning : v.warnings)
                inWarnings = inWarnings || (warning.text == line.text && warning.tone == line.tone);
            CHECK((isExport ? 1 : 0) + (inGuide ? 1 : 0) + (inWarnings ? 1 : 0) == 1);

            if (isExport)
                ++exportLines;
            else if (line.text == standingWarning || line.text == automatedSpeed)
                warnings.push_back(line);
            else
                guide += (guide.empty() ? "" : " ") + line.text;
        }

        // The guide is the guidance lines in their order, joined with one space; it holds no warning and no export line.
        CHECK(v.guide == guide);
        CHECK_FALSE(v.guide.empty());
        CHECK_FALSE(contains(v.guide, standingWarning));
        CHECK_FALSE(contains(v.guide, automatedSpeed));
        CHECK_FALSE(startsWith(v.guide, "Export"));
        CHECK_FALSE(contains(v.guide, " Export:"));
        CHECK_FALSE(contains(v.guide, " Export ("));

        // The export line is not lost: PRINT ON EXPORT's sentence says it.
        CHECK(exportLines <= 1);
        if (exportLines == 1)
            CHECK_FALSE(v.exportShort.empty());

        // The warnings as `lines` has them: the standing export warning in the warning colour, then the automated-speed
        // line. Nothing else: no export has left a print here (one left incomplete is the footer's third warning, in
        // tab_layout_test's "footer: PRINT INCOMPLETE shows on every tab").
        REQUIRE(v.warnings.size() == c.warnings);
        REQUIRE(warnings.size() == c.warnings);
        for (std::size_t i = 0; i < warnings.size(); ++i)
        {
            CHECK(v.warnings[i].text == warnings[i].text);
            CHECK(v.warnings[i].tone == warnings[i].tone);
        }
        if (c.warnings >= 1)
        {
            CHECK(v.warnings[0].text == standingWarning);
            CHECK(v.warnings[0].tone == Tone::Warning);
        }
        if (c.warnings == 2)
            CHECK(v.warnings[1].text == automatedSpeed);
    }
}

TEST_CASE("tabs view: the status detail is the state while the tape plays and the guide otherwise", "[deck][view][tabs]")
{
    // The state without the badge drawn beside it.
    const auto withoutBadge = [](const View& v) {
        std::string rest = v.state;
        if (!v.badge.empty() && startsWith(rest, v.badge))
        {
            rest.erase(0, v.badge.size());
            if (startsWith(rest, " - "))
                rest.erase(0, 3);
        }
        return rest;
    };

    // LOOP: the badge says TRUE VARISPEED and the state has its own words, so the detail is the whole state.
    Inputs loop = tapeAt(125.0, cents(140.0 / 125.0), EngineState::Loop);
    withLoop(loop, 4.0);
    loop.status.block.slipReady = 1;
    loop.status.block.lag = 2.3 * kRate - 66.0;
    loop.status.block.nextSpliceIn = static_cast<std::int64_t>(19.0 * kRate);
    View v = makeView(loop);
    REQUIRE(v.badge == "TRUE VARISPEED");
    CHECK_FALSE(startsWith(v.state, v.badge));
    CHECK(v.statusDetail == "LOOP 4 bars - audio 2.3 s old (max 7.7 s) - next splice in 0:19");
    CHECK(v.statusDetail == v.state);
    CHECK(v.statusDetailTone == v.stateTone);

    // BEHIND, playing.
    Inputs behind = tapeAt(150.0, cents(140.0 / 150.0), EngineState::Behind);
    behind.status.block.lag = 4.0 * kRate;
    v = makeView(behind);
    CHECK(startsWith(v.statusDetail, "BEHIND 4.00 s"));
    CHECK(v.statusDetail == withoutBadge(v));
    CHECK(v.statusDetailTone == v.stateTone);

    // A state that starts with its badge does not say it twice.
    Inputs priming = tapeAt(140.0, cents(150.0 / 140.0), EngineState::Priming);
    priming.status.block.playedRate = 1.0;
    priming.status.block.loopStatus = static_cast<int>(LoopStatus::Seeded);
    priming.status.block.loopTempoSteady = 1;
    v = makeView(priming);
    REQUIRE(v.badge == "1.00x (PRIMING)");
    REQUIRE(v.state == "1.00x (PRIMING) - loop not yet known");
    CHECK(v.statusDetail == "loop not yet known");
    CHECK(v.statusDetail == withoutBadge(v));

    // PRIMING with a known loop says the loop's length and the time left inside the badge's own brackets. Beside the
    // badge the detail is what the brackets hold, then the cause: "1.00x (PRIMING" is not said twice.
    withLoop(priming, 4.0, LoopStatus::Provisional);
    priming.status.block.primingLeft = static_cast<std::int64_t>(3.2 * kRate);
    v = makeView(priming);
    REQUIRE(v.badge == "1.00x (PRIMING)");
    REQUIRE(v.state == "1.00x (PRIMING 4 bars - 3.2 s left)");
    CHECK(v.statusDetail == "4 bars - 3.2 s left");
    CHECK(v.statusDetailTone == v.stateTone);
    priming.status.block.loopCause = static_cast<int>(LoopCause::HostLoopChanged);
    v = makeView(priming);
    REQUIRE(v.state == "1.00x (PRIMING 4 bars - 3.2 s left) - pattern changed");
    CHECK(v.statusDetail == "4 bars - 3.2 s left - pattern changed");

    Inputs preRoll = tapeAt(140.0, cents(150.0 / 140.0), EngineState::PreRoll);
    preRoll.status.block.preRoll = 24275;
    preRoll.status.block.preRollLeft = static_cast<std::int64_t>(0.37 * kRate);
    preRoll.status.block.preRollLoop = 1;
    v = makeView(preRoll);
    REQUIRE(v.badge == "PRE-ROLL");
    REQUIRE(v.state == "PRE-ROLL 0.37 s of 0.51 s");
    CHECK(v.statusDetail == "0.37 s of 0.51 s");

    // A warning state keeps its colour beside its badge.
    v = makeView(tapeAt(140.0, cents(130.0 / 140.0), EngineState::RingFull));
    REQUIRE(v.badge == "RING FULL");
    REQUIRE(v.state == "RING FULL: back to rest");
    CHECK(v.statusDetail == "back to rest");
    CHECK(v.statusDetailTone == Tone::Warning);

    // STARVED, STOPPED (whatever follows the state's first words), idle, TAPE not yet engaged and THRU: the guidance,
    // which is never empty.
    Inputs starved = tapeAt(140.0, cents(150.0 / 140.0), EngineState::Starved);
    starved.status.block.playedRate = 1.0;
    Inputs stoppedClamped = tapeAt(140.0, cents(150.0 / 140.0), EngineState::Stopped);
    stoppedClamped.status.block.speedClamped = 1;
    REQUIRE(makeView(stoppedClamped).state == "STOPPED: 1.00x - CLAMPED at 2.00x");
    Inputs waiting = tapeAt(140.0, cents(150.0 / 140.0), EngineState::Idle);
    waiting.status.block.tapeEngaged = 0;
    for (const Inputs& in : {starved, tapeAt(140.0, cents(150.0 / 140.0), EngineState::Stopped), stoppedClamped,
                             tapeAt(140.0, cents(150.0 / 140.0), EngineState::Idle), waiting, thruAt(140.0),
                             thruAt(140.0, cents(150.0 / 140.0))})
    {
        v = makeView(in);
        INFO(v.state);
        CHECK_FALSE(v.guide.empty());
        CHECK(v.statusDetail == v.guide);
        CHECK(v.statusDetailTone == Tone::Normal);
    }
    CHECK(startsWith(makeView(starved).statusDetail, "To hear 150.000 now: "));
    CHECK(makeView(thruAt(140.0)).statusDetail
          == "FL is at 140.000. Nothing is processed: the strip is a calculator, and Print lives here.");

    // Bypassed, or exporting in MASTER role, the state says so whatever the engine did last: the status line is the
    // only place that does.
    Inputs bypassed = tapeAt(140.0, cents(150.0 / 140.0), EngineState::Stopped);
    bypassed.status.block.bypassed = 1;
    v = makeView(bypassed);
    CHECK(v.badge.empty());
    CHECK(v.statusDetail == "BYPASSED: the input, 66 samples late");
    Inputs exporting = tapeAt(140.0, cents(150.0 / 140.0), EngineState::Stopped);
    exporting.status.block.rendering = 1;
    v = makeView(exporting);
    REQUIRE(v.badge == "EXPORT");
    CHECK(v.statusDetail == "MASTER role: held speed not in FL's file");
}

TEST_CASE("tabs view: beside its badge the detail neither says the badge again nor opens with a bracket", "[deck][view][tabs]")
{
    // HOLDING: the badge is the rate being played, so the detail beside it leaves the rate out. The state line, which
    // stands alone, keeps it.
    Inputs holding = tapeAt(150.0, 0.0, EngineState::Holding);
    holding.status.block.lag = 4.0 * kRate;
    View v = makeView(holding);
    REQUIRE(v.badge == "1.00x");
    REQUIRE(v.state == "HOLDING 4.0 s at 1.00x");
    CHECK(v.statusDetail == "HOLDING 4.0 s");
    CHECK(v.statusDetailTone == v.stateTone);
    CHECK(v.statusAside.empty());
    // What the state says after the rate stays.
    holding.status.block.speedClamped = 1;
    v = makeView(holding);
    REQUIRE(v.state == "HOLDING 4.0 s at 1.00x - CLAMPED at 2.00x");
    CHECK(v.statusDetail == "HOLDING 4.0 s - CLAMPED at 2.00x");

    // A MASTER export: the badge says EXPORT, and the detail names the role in words, not in the brackets that
    // followed "EXPORT" in the state line.
    Inputs exporting = tapeAt(140.0, cents(150.0 / 140.0), EngineState::Stopped);
    exporting.status.block.rendering = 1;
    v = makeView(exporting);
    REQUIRE(v.badge == "EXPORT");
    REQUIRE(v.state == "EXPORT (MASTER): held speed not in FL's file");
    CHECK(v.statusDetail == "MASTER role: held speed not in FL's file");
    CHECK(v.statusDetailTone == v.stateTone);

    // In every engine state, with and without a loop, clamped or not: what stands beside a badge starts with a letter
    // or a digit, and never ends in the badge's own words.
    for (int state = static_cast<int>(EngineState::Stopped); state <= static_cast<int>(EngineState::Returning); ++state)
        for (const bool looped : {false, true})
            for (const bool clamped : {false, true})
                for (const double speed : {0.0, cents(150.0 / 140.0)})
                {
                    Inputs in = tapeAt(140.0, speed, static_cast<EngineState>(state));
                    if (looped)
                        withLoop(in, 4.0);
                    in.status.block.speedClamped = clamped ? 1 : 0;
                    v = makeView(in);
                    INFO("state " << state << ": '" << v.badge << "' beside '" << v.statusDetail << "' and '" << v.statusAside << "'");
                    if (v.badge.empty())
                        continue;
                    for (const std::string* said : {&v.statusDetail, &v.statusAside})
                    {
                        if (said->empty())
                            continue;
                        const char first = said->front();
                        CHECK(((first >= 'A' && first <= 'Z') || (first >= 'a' && first <= 'z') || (first >= '0' && first <= '9')));
                        CHECK_FALSE(said->ends_with(" at " + v.badge));
                        CHECK_FALSE(contains(*said, " at " + v.badge + " - "));
                    }
                }
}

TEST_CASE("tabs view: the state's own words stay beside the badge while the guidance has the detail", "[deck][view][tabs]")
{
    // 8.8: LOOP NOT REPEATING must be impossible to miss. STARVED's detail is the guidance, so the reason the state
    // gives after its badge is kept as the aside: what the old state line said is still said.
    Inputs starved = tapeAt(140.0, cents(150.0 / 140.0), EngineState::Starved);
    starved.status.block.playedRate = 1.0;
    View v = makeView(starved);
    REQUIRE(v.badge == "1.00x (STARVED)");
    REQUIRE(v.state == "1.00x (STARVED) - nothing banked");
    CHECK(v.statusAside == "nothing banked");
    CHECK(v.statusAsideTone == Tone::Warning);
    CHECK(v.statusDetail == v.guide);

    Inputs notRepeating = starved;
    withLoop(notRepeating, 4.0);
    notRepeating.status.block.notRepeating = 1;
    v = makeView(notRepeating);
    REQUIRE(v.state == "1.00x (STARVED) - LOOP NOT REPEATING");
    CHECK(v.statusAside == "LOOP NOT REPEATING");
    CHECK(v.statusAsideTone == Tone::Warning);
    CHECK(v.statusDetail == v.guide);

    Inputs longLoop = tapeAt(125.0, cents(140.0 / 125.0), EngineState::Starved);
    longLoop.status.block.playedRate = 1.0;
    withLoop(longLoop, 32.0);
    longLoop.status.block.loopFitsRing = 0;
    v = makeView(longLoop);
    REQUIRE(v.state == "1.00x (STARVED) - loop longer than the ring");
    CHECK(v.statusAside == "loop longer than the ring");

    // Stopped: nothing after the badge, or the clamp.
    Inputs stopped = tapeAt(140.0, cents(150.0 / 140.0), EngineState::Stopped);
    v = makeView(stopped);
    REQUIRE(v.badge == "STOPPED: 1.00x");
    CHECK(v.statusAside.empty());
    stopped.status.block.speedClamped = 1;
    v = makeView(stopped);
    REQUIRE(v.state == "STOPPED: 1.00x - CLAMPED at 2.00x");
    CHECK(v.statusAside == "CLAMPED at 2.00x");
    CHECK(v.statusAsideTone == v.stateTone);
    CHECK(v.statusDetail == v.guide);

    // The ring that could not be made says why.
    Inputs failed = tapeAt(140.0, cents(150.0 / 140.0), EngineState::Idle);
    failed.status.block.ringReady = 0;
    failed.status.ringFailed = 1;
    v = makeView(failed);
    REQUIRE(v.badge == "RING FAILED");
    REQUIRE(startsWith(v.state, "RING FAILED: not enough memory for a "));
    CHECK(startsWith(v.statusAside, "not enough memory for a "));
    CHECK(v.statusAsideTone == Tone::Warning);

    // Where the state is the detail, or there is no badge to stand beside, there is no aside.
    Inputs loop = tapeAt(125.0, cents(140.0 / 125.0), EngineState::Loop);
    withLoop(loop, 4.0);
    loop.status.block.slipReady = 1;
    Inputs behind = tapeAt(150.0, cents(140.0 / 150.0), EngineState::Behind);
    behind.status.block.lag = 4.0 * kRate;
    Inputs priming = tapeAt(140.0, cents(150.0 / 140.0), EngineState::Priming);
    priming.status.block.playedRate = 1.0;
    withLoop(priming, 4.0, LoopStatus::Provisional);
    Inputs idle = tapeAt(140.0, cents(150.0 / 140.0), EngineState::Idle);
    Inputs waiting = idle;
    waiting.status.block.tapeEngaged = 0;
    Inputs exporting = tapeAt(140.0, cents(150.0 / 140.0), EngineState::Stopped);
    exporting.status.block.rendering = 1;
    for (const Inputs& in : {loop, behind, priming, tapeAt(140.0, 0.0, EngineState::Locked), idle, waiting, exporting,
                             thruAt(140.0), thruAt(140.0, cents(150.0 / 140.0))})
    {
        v = makeView(in);
        INFO(v.state);
        CHECK(v.statusAside.empty());
    }
}

TEST_CASE("tabs view: the sentence beside PRINT ON EXPORT", "[deck][view][tabs]")
{
    // 140 -> 150 in TAPE, MASTER role.
    Inputs in = tapeAt(140.0, cents(150.0 / 140.0), EngineState::Loop);
    withLoop(in, 4.0);
    CHECK(makeView(in).exportShort == "FL's export stays at 140.000 BPM. Arm this to also get 150.000.");

    in.settings.printArmed = true;
    in.status.printArmed = 1;
    CHECK(makeView(in).exportShort == "Your export also writes the 150.000 BPM print.");

    // Stored armed but suspended (a reopened save waiting for its resume): not armed in effect.
    in.status.printArmed = 0;
    CHECK(makeView(in).exportShort == "FL's export stays at 140.000 BPM. Arm this to also get 150.000.");

    // The EFFECT role makes no print, armed or not.
    in.status.printArmed = 1;
    in.settings.exportRole = ExportRole::Effect;
    in.status.exportRole = static_cast<int>(ExportRole::Effect);
    CHECK(makeView(in).exportShort == "EFFECT role: FL's own file gets what TAPE plays.");

    // THRU with a speed exports the same way: FL's file at the project's tempo, the print when armed.
    Inputs thru = thruAt(140.0, cents(150.0 / 140.0));
    CHECK(makeView(thru).exportShort == "FL's export stays at 140.000 BPM. Arm this to also get 150.000.");
    thru.settings.printArmed = true;
    thru.status.printArmed = 1;
    CHECK(makeView(thru).exportShort == "Your export also writes the 150.000 BPM print.");

    // A declared SOURCE is the original the print is counted from, as on the export line.
    Inputs declared = tapeAt(150.0, cents(140.0 / 150.0), EngineState::Behind);
    declared.settings.sourceBpm = 75.0;
    CHECK(makeView(declared).exportShort == "FL's export stays at 75.000 BPM. Arm this to also get 70.000.");

    // Nothing to say at ratio 1, or with FL at the new tempo: the export is the song as FL plays it.
    CHECK(makeView(tapeAt(140.0, 0.0, EngineState::Locked)).exportShort.empty());
    CHECK(makeView(thruAt(140.0)).exportShort.empty());
    Inputs armedAtRest = thruAt(140.0);
    armedAtRest.settings.printArmed = true;
    armedAtRest.status.printArmed = 1;
    CHECK(makeView(armedAtRest).exportShort.empty());
    Inputs inspector = thruAt(150.0, cents(1.01));
    inspector.settings.tempoRef = DeckSettings::TempoRef::New;
    inspector.settings.originalBpm = 140.0;
    CHECK(makeView(inspector).exportShort.empty());
}
