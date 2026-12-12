// The Deck window's view-model (PLAN T1.10), label "deck": typing each field gives the right speed and never changes a
// declared BPM (anti-goal X6); the "FL is at" switch and its reverse flip (6.2); snap as input quantisation (8.5) and
// the key readout's hysteresis (9.1); the fader's ranges and grid; the state line, badge, shading and instruction
// lines (6.6.3, 6.6.6, 6.8.4, 8.7, 8.8); the shared strip model's parsing (8.4).

#include "DeckViewModel.h"

#include "common/KeyView.h"
#include "common/Notifications.h"
#include "common/StripModel.h"

#include "spool_core/KeyMath.h"
#include "spool_core/Units.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <string>

using namespace spool;
using namespace spool::deck;
using namespace spool::deck::view;
namespace strip = spool::common::strip;

namespace
{
    constexpr double kRate = 48000.0;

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
        if (e.mode)
        {
            in.settings.mode = *e.mode;
            in.status.mode = static_cast<int>(*e.mode);
            in.status.tapeEffective = *e.mode == DeckMode::Tape ? 1 : 0;
            in.status.resumePending = 0;
        }
        if (e.hzFrom)
            in.window.hzFrom = *e.hzFrom;
    }

    void setHost(Inputs& in, double bpm)
    {
        in.status.block.hostBpm = bpm;
        in.status.effectiveBpm = bpm;
    }

    // X6: an edit that types a total, a RESULT, a key or a fader position declares no tempo.
    void requireNoTempoDeclared(const Edit& e)
    {
        CHECK_FALSE(e.hasSetting("sourceBpm"));
        CHECK_FALSE(e.hasSetting("originalBpm"));
        CHECK_FALSE(e.hasSetting("manualBpm"));
        CHECK_FALSE(e.hasSetting("tempoRef"));
    }
}

//==================================================================================================
// The MS1 checklist's readouts (PLAN MS1 checklist 2)

TEST_CASE("view-model: RESULT 150 at 140 reads +7.143 % +119.44 c +1.194 st and Bb min", "[deck][view]")
{
    Inputs in = at(140.0);
    const Edit result = typeResult(in, "150");
    REQUIRE(result.speedCents.has_value());
    CHECK(closeTo(*result.speedCents, cents(150.0 / 140.0)));
    requireNoTempoDeclared(result);
    apply(in, result);

    const Edit key = typeKey(in, "A min");
    CHECK(key.setting("key").toString() == "A min");
    apply(in, key);

    const View v = makeView(in);
    CHECK(v.totals.percent == "+7.143");
    CHECK(v.totals.cents == "+119.44");
    CHECK(v.totals.semitones == "+1.194");
    CHECK(v.totals.ratio == "1.071429");
    CHECK(v.leftLabel == "SOURCE");
    CHECK(v.leftValue == "140.000");
    CHECK(v.leftTag == "HOST");
    CHECK(v.sourceIsHost);
    CHECK(v.rightLabel == "RESULT");
    CHECK(v.rightValue == "150.000");
    CHECK(v.typedKey == "A min (8A)");
    CHECK(v.reading == "Bb min (3A) +19.4 c");
    CHECK(v.a4 == "A4 = 445.0");
    CHECK(v.hzFrom == "440.00");
    CHECK(v.hzTo == "471.43");
    CHECK(v.landing == "exact +1 st at RESULT 148.325");
    CHECK(v.latency == "66 smp 1.38 ms");
}

TEST_CASE("view-model: the Hz preset 440 to 432 gives -31.77 c", "[deck][view]")
{
    Inputs in = at(140.0);
    const Edit e = chooseHzPreset(in, 0);
    REQUIRE(e.speedCents.has_value());
    CHECK(closeTo(*e.speedCents, cents(432.0 / 440.0)));
    REQUIRE(e.hzFrom.has_value());
    CHECK(*e.hzFrom == 440.0);
    requireNoTempoDeclared(e);
    apply(in, e);
    const View v = makeView(in);
    CHECK(v.totals.cents == "-31.77");
    CHECK(v.hzFrom == "440.00");
    CHECK(v.hzTo == "432.00");

    // 44.1k -> 48k: the "from" becomes 44,100 and the pair gives +146.71 c.
    const Edit rates = chooseHzPreset(in, 2);
    apply(in, rates);
    const View w = makeView(in);
    CHECK(w.totals.cents == "+146.71");
    CHECK(w.hzFrom == "44100.00");
    CHECK(w.hzTo == "48000.00");

    // Typing "from" moves only the reference; typing "to" solves.
    const Edit from = typeHzFrom(in, "440");
    CHECK_FALSE(from.speedCents.has_value());
    apply(in, from);
    const Edit to = typeHzTo(in, "466.16");
    REQUIRE(to.speedCents.has_value());
    CHECK(closeTo(*to.speedCents, cents(466.16 / 440.0)));
    CHECK(resetHzFrom(in).hzFrom == 440.0);
}

//==================================================================================================
// Typing (8.1, X6)

TEST_CASE("view-model: typing each total field solves for the speed and never declares a tempo", "[deck][view]")
{
    struct Typed
    {
        strip::Field field;
        const char* text;
        double ratio;
    };
    const Typed typed[] = {
        {strip::Field::Percent, "+7.143", 1.07143},
        {strip::Field::Percent, "-6.6667 %", 1.0 - 0.066667},
        {strip::Field::Semitones, "+1", std::exp2(1.0 / 12.0)},
        {strip::Field::Semitones, "+1 st +19.4 c", std::exp2(1.194 / 12.0)},
        {strip::Field::Cents, "+119.44", std::exp2(119.44 / 1200.0)},
        {strip::Field::Cents, "-31.77 c", std::exp2(-31.77 / 1200.0)},
        {strip::Field::Ratio, "15/14", 15.0 / 14.0},
        {strip::Field::Ratio, "x1.12", 1.12},
    };

    SECTION("FL at the original tempo, SOURCE = host")
    {
        for (const auto& t : typed)
        {
            Inputs in = at(140.0, 55.0);
            const Edit e = typeTotal(in, t.field, t.text);
            INFO(t.text);
            REQUIRE(e.speedCents.has_value());
            requireNoTempoDeclared(e);
            apply(in, e);
            CHECK(closeTo(totalRatio(in), t.ratio));
            CHECK_FALSE(in.settings.sourceBpm.has_value());
        }
    }
    SECTION("FL at the original tempo, SOURCE typed 128: RESULT moves, SOURCE stays")
    {
        for (const auto& t : typed)
        {
            Inputs in = at(140.0, 55.0);
            in.settings.sourceBpm = 128.0;
            const Edit e = typeTotal(in, t.field, t.text);
            INFO(t.text);
            requireNoTempoDeclared(e);
            apply(in, e);
            CHECK(closeTo(totalRatio(in), t.ratio));
            REQUIRE(in.settings.sourceBpm.has_value());
            CHECK(*in.settings.sourceBpm == 128.0);
            CHECK(makeView(in).rightValue == units::formatBpm(128.0 * t.ratio));
        }
    }
    SECTION("FL at the new tempo, ORIGINAL 125, host 140: the speed is the extra offset")
    {
        for (const auto& t : typed)
        {
            Inputs in = at(140.0, 10.0);
            in.settings.tempoRef = DeckSettings::TempoRef::New;
            in.settings.originalBpm = 125.0;
            const Edit e = typeTotal(in, t.field, t.text);
            INFO(t.text);
            REQUIRE(e.speedCents.has_value());
            requireNoTempoDeclared(e);
            CHECK(closeTo(*e.speedCents, cents(t.ratio) - cents(140.0 / 125.0)));
            apply(in, e);
            CHECK(closeTo(totalRatio(in), t.ratio));
            CHECK(*in.settings.originalBpm == 125.0);
        }
    }
    SECTION("the Hz pair and RESULT")
    {
        Inputs in = at(140.0);
        in.settings.sourceBpm = 128.0;
        const Edit hz = typeHzTo(in, "432 Hz");
        requireNoTempoDeclared(hz);
        apply(in, hz);
        CHECK(closeTo(totalRatio(in), 432.0 / 440.0));

        const Edit result = typeResult(in, "140.5");
        requireNoTempoDeclared(result);
        apply(in, result);
        CHECK(closeTo(totalRatio(in), 140.5 / 128.0));
        CHECK(*in.settings.sourceBpm == 128.0);
        CHECK(makeView(in).rightValue == "140.500");
    }
}

TEST_CASE("view-model: typed values keep 8.4's accepted decimals and are clamped to the parameter", "[deck][view]")
{
    Inputs in = at(140.0);
    // Percent keeps 4 decimals, cents 2, semitones 3.
    CHECK(closeTo(*typeTotal(in, strip::Field::Percent, "7.142857").speedCents, cents(1.071429)));
    CHECK(closeTo(*typeTotal(in, strip::Field::Cents, "119.4428").speedCents, 119.44));
    CHECK(closeTo(*typeTotal(in, strip::Field::Semitones, "1.19443").speedCents, 119.4));
    // A RESULT keeps the full precision of the ratio: 8.4 "the engine uses the stored double".
    CHECK(closeTo(*typeResult(in, "148.3253").speedCents, cents(148.3253 / 140.0)));

    // Beyond the parameter's -2400 .. +2400 c: clamped, and said so.
    const Edit high = typeTotal(in, strip::Field::Cents, "+3000");
    REQUIRE(high.speedCents.has_value());
    CHECK(*high.speedCents == 2400.0);
    CHECK_FALSE(high.hint.empty());
    CHECK(*typeTotal(in, strip::Field::Percent, "-90").speedCents == -2400.0);
}

TEST_CASE("view-model: typed text that is not understood changes nothing", "[deck][view]")
{
    Inputs in = at(140.0);
    for (const Edit& e : {typeTotal(in, strip::Field::Percent, "lots"), typeTotal(in, strip::Field::Cents, "7 st"),
                          typeTotal(in, strip::Field::Ratio, "0"), typeTotal(in, strip::Field::Ratio, "1/0"),
                          typeResult(in, "-140"), typeHzTo(in, "0 Hz"), typeKey(in, "H# major"), typeTuning(in, "flat"),
                          typeSource(in, "fast"), typeGlide(in, "slow"), typeCustomRange(in, "wide")})
    {
        CHECK_FALSE(e.problem.empty());
        CHECK_FALSE(e.speedCents.has_value());
        CHECK_FALSE(e.settings.isObject());
        CHECK_FALSE(e.mode.has_value());
    }
}

TEST_CASE("view-model: SOURCE is declared by typing it and RESULT follows", "[deck][view]")
{
    const double speed = cents(150.0 / 140.0);
    Inputs in = at(140.0, speed);

    const Edit source = typeSource(in, "128");
    CHECK_FALSE(source.speedCents.has_value());  // the speed is kept
    CHECK(source.setting("sourceBpm") == juce::var(128.0));
    apply(in, source);
    View v = makeView(in);
    CHECK(v.leftValue == "128.000");
    CHECK(v.leftTag == "TYPED");
    CHECK_FALSE(v.sourceIsHost);
    CHECK(v.rightValue == units::formatBpm(128.0 * 150.0 / 140.0));
    CHECK(closeTo(in.settings.speedCents, speed));

    // typeLeft is SOURCE here.
    const Edit left = typeLeft(in, "131");
    CHECK(left.setting("sourceBpm") == juce::var(131.0));

    // "= host": SOURCE follows FL again.
    apply(in, sourceEqualsHost(in));
    CHECK_FALSE(in.settings.sourceBpm.has_value());
    v = makeView(in);
    CHECK(v.leftValue == "140.000");
    CHECK(v.leftTag == "HOST");

    // A host tempo change with SOURCE on "= host" and a speed: RESULT follows FL, and the window says so (6.2).
    setHost(in, 145.0);
    CHECK(tempoFollowHint(in, 140.0) == "RESULT follows FL's tempo; speed held at +119.44 c");
    CHECK(tempoFollowHint(in, 145.0).empty());
    in.settings.sourceBpm = 128.0;
    CHECK(tempoFollowHint(in, 140.0).empty());
}

TEST_CASE("view-model: a host tempo step while TAPE has a speed says both apply whatever SOURCE is", "[deck][view]")
{
    // 6.2: "A host tempo step while TAPE has a speed shows a hint: changing FL's tempo and the Deck's speed at the same
    // time applies both." That rests on TAPE and a speed only. "RESULT follows FL's tempo" is for SOURCE on "= host".
    const std::string both = "Changing FL's tempo and the Deck's speed at the same time applies both";
    Inputs in = tapeAt(150.0, cents(140.0 / 150.0), EngineState::Behind);
    setHost(in, 152.0);
    CHECK(tempoFollowHint(in, 150.0) == "RESULT follows FL's tempo; speed held at -119.44 c. " + both);

    // A typed SOURCE (an unsynced 128 BPM track): RESULT stays where it is, and both still apply.
    in.settings.sourceBpm = 128.0;
    CHECK(tempoFollowHint(in, 150.0) == both);
    CHECK(tempoFollowHint(in, 152.0).empty());  // no step, no hint

    // THRU with a typed SOURCE: RESULT does not move and nothing plays at the speed.
    in.settings.mode = DeckMode::Thru;
    in.status.mode = static_cast<int>(DeckMode::Thru);
    in.status.tapeEffective = 0;
    CHECK(tempoFollowHint(in, 150.0).empty());

    // TAPE with no speed: FL's tempo is all there is.
    in = tapeAt(150.0, 0.0, EngineState::Locked);
    in.settings.sourceBpm = 128.0;
    setHost(in, 152.0);
    CHECK(tempoFollowHint(in, 150.0).empty());
}

TEST_CASE("view-model: no host tempo makes the left field the manual BPM", "[deck][view]")
{
    Inputs in = at(140.0, cents(134.4 / 120.0));
    in.status.block.hostTempoValid = 0;
    View v = makeView(in);
    CHECK(v.leftLabel == "HOST");
    CHECK(v.leftValue == "120.000");
    CHECK(v.leftTag == "MANUAL");
    CHECK(v.leftTagTone == Tone::Warning);
    CHECK(v.leftSetsManual);
    CHECK(v.rightValue == "134.400");  // 8.8's example
    CHECK(v.tempoNote == "the host sends no tempo");

    const Edit manual = typeLeft(in, "100");
    CHECK(manual.setting("manualBpm") == juce::var(100.0));
    CHECK_FALSE(manual.hasSetting("sourceBpm"));
    CHECK_FALSE(manual.speedCents.has_value());

    // Force manual with a host tempo: the manual value is used, tagged MANUAL but not as a warning.
    Inputs forced = at(140.0);
    apply(forced, setManualForce(forced, true));
    CHECK(forced.settings.manualForce);
    v = makeView(forced);
    CHECK(v.leftValue == "120.000");
    CHECK(v.leftTag == "MANUAL");
    CHECK(v.leftTagTone == Tone::Dim);
    CHECK(v.tempoNote.empty());
}

TEST_CASE("view-model: ORIGINAL at the new tempo with = host and halves and doubles", "[deck][view]")
{
    Inputs in = at(140.0);
    in.settings.tempoRef = DeckSettings::TempoRef::New;
    View v = makeView(in);
    CHECK(v.newTempo);
    CHECK(v.leftLabel == "ORIGINAL");
    CHECK(v.leftValue.empty());  // waits to be typed
    CHECK(v.rightLabel == "HOST");
    CHECK(v.rightValue == "140.000");
    CHECK_FALSE(v.rightEditable);

    const Edit original = typeOriginal(in, "125");
    CHECK_FALSE(original.speedCents.has_value());
    CHECK(original.setting("originalBpm") == juce::var(125.0));
    apply(in, original);
    v = makeView(in);
    CHECK(v.leftValue == "125.000");
    CHECK(v.totals.cents == "+196.20");
    CHECK(v.totals.percent == "+12.000");

    CHECK(originalHalf(in).setting("originalBpm") == juce::var(62.5));
    CHECK(originalDouble(in).setting("originalBpm") == juce::var(250.0));
    CHECK(originalEqualsHost(in).setting("originalBpm") == juce::var(140.0));
    CHECK(typeLeft(in, "124").setting("originalBpm") == juce::var(124.0));

    // At the new tempo the key advice is about the project tempo (9.1).
    apply(in, typeKey(in, "G min"));
    apply(in, typeOriginal(in, "128"));
    setHost(in, 124.0);
    v = makeView(in);
    CHECK(v.landing == "F# min exactly with the project at 120.816; G min at 128.000");
    CHECK(v.keepTempo == "keep 124.000: shift the vocal -45.04 c (no longer pure varispeed), or retune the beat +45.04 c (its channels' pitch)");
    CHECK(v.reading == "between F# min (11A) +45.0 c and G min (6A) -55.0 c");
}

//==================================================================================================
// The "FL is at" switch (6.2)

TEST_CASE("view-model: flipping to the new tempo when FL is about to change keeps the total", "[deck][view]")
{
    Inputs in = at(125.0, cents(140.0 / 125.0));
    const double before = totalRatio(in);

    const Edit e = flipToNew(in, FlipAnswer::AboutToChange);
    REQUIRE(e.problem.empty());
    CHECK(e.setting("tempoRef").toString() == "NEW");
    CHECK(e.setting("originalBpm") == juce::var(125.0));
    REQUIRE(e.speedCents.has_value());
    CHECK(*e.speedCents == 0.0);
    CHECK(e.hint == "now set FL's tempo to 140.000");
    REQUIRE(e.hintClearsAtBpm.has_value());
    CHECK(closeTo(*e.hintClearsAtBpm, 140.0));
    apply(in, e);

    // Once FL's tempo has changed, the total is what it was.
    setHost(in, 140.0);
    CHECK(closeTo(totalRatio(in), before));
    CHECK(makeView(in).totals.cents == "+196.20");
}

TEST_CASE("view-model: flipping to the new tempo when FL is already there keeps the speed", "[deck][view]")
{
    Inputs in = at(140.0, 50.0);
    const Edit e = flipToNew(in, FlipAnswer::AlreadyThere);
    CHECK(e.setting("tempoRef").toString() == "NEW");
    CHECK_FALSE(e.speedCents.has_value());       // kept as an extra offset
    CHECK_FALSE(e.hasSetting("originalBpm"));    // nothing declared yet: it waits to be typed
    CHECK(e.hint == "type the original tempo");
    apply(in, e);
    CHECK(makeView(in).leftValue.empty());

    // The last declared value is taken when there is one.
    Inputs declared = at(140.0, 50.0);
    declared.settings.sourceBpm = 125.0;
    const Edit d = flipToNew(declared, FlipAnswer::AlreadyThere);
    CHECK(d.setting("originalBpm") == juce::var(125.0));
    CHECK(d.hint.empty());
    Inputs remembered = at(140.0, 50.0);
    remembered.settings.originalBpm = 126.0;
    remembered.settings.sourceBpm = 125.0;
    CHECK_FALSE(flipToNew(remembered, FlipAnswer::AlreadyThere).hasSetting("originalBpm"));
    apply(remembered, flipToNew(remembered, FlipAnswer::AlreadyThere));
    CHECK(*remembered.settings.originalBpm == 126.0);
}

TEST_CASE("view-model: flipping back to the original tempo keeps the total", "[deck][view]")
{
    Inputs in = at(140.0, 12.5);
    in.settings.tempoRef = DeckSettings::TempoRef::New;
    in.settings.originalBpm = 125.0;
    const double before = totalRatio(in);

    const Edit e = flipToOriginal(in);
    CHECK(e.setting("tempoRef").toString() == "ORIGINAL");
    REQUIRE(e.speedCents.has_value());
    CHECK(closeTo(*e.speedCents, cents(140.0 / 125.0) + 12.5));
    CHECK(e.hint == "set FL back to 125.000");
    REQUIRE(e.hintClearsAtBpm.has_value());
    CHECK(*e.hintClearsAtBpm == 125.0);
    CHECK_FALSE(e.hasSetting("originalBpm"));  // ORIGINAL is remembered
    apply(in, e);
    CHECK(closeTo(totalRatio(in), before));
    CHECK_FALSE(makeView(in).newTempo);

    // Without an ORIGINAL the speed was the whole total: it is kept.
    Inputs bare = at(140.0, 30.0);
    bare.settings.tempoRef = DeckSettings::TempoRef::New;
    const Edit b = flipToOriginal(bare);
    CHECK_FALSE(b.speedCents.has_value());
    CHECK(b.hint.empty());
}

TEST_CASE("view-model: TAPE forces FL at the original tempo", "[deck][view]")
{
    Inputs in = at(140.0);
    in.settings.tempoRef = DeckSettings::TempoRef::New;
    in.settings.originalBpm = 125.0;

    // Pressing TAPE at the new tempo flips back first, in the same edit.
    const Edit e = pressMode(in, DeckMode::Tape);
    REQUIRE(e.mode.has_value());
    CHECK(*e.mode == DeckMode::Tape);
    CHECK(e.setting("tempoRef").toString() == "ORIGINAL");
    REQUIRE(e.speedCents.has_value());
    CHECK(closeTo(*e.speedCents, cents(140.0 / 125.0)));
    CHECK(e.hint == "set FL back to 125.000");
    apply(in, e);
    CHECK(tapeSelected(in));

    // In TAPE the switch stays at the original tempo.
    const View v = makeView(in);
    CHECK_FALSE(v.newTempoAllowed);
    const Edit refused = flipToNew(in, FlipAnswer::AboutToChange);
    CHECK_FALSE(refused.problem.empty());
    CHECK_FALSE(refused.settings.isObject());

    // THRU from TAPE is just the mode.
    const Edit thru = pressMode(in, DeckMode::Thru);
    CHECK(*thru.mode == DeckMode::Thru);
    CHECK_FALSE(thru.settings.isObject());
    CHECK_FALSE(thru.speedCents.has_value());
}

//==================================================================================================
// Snap and the key readout (8.5, 9.1)

TEST_CASE("view-model: snap quantises the fader and not typed values", "[deck][view]")
{
    Inputs in = at(140.0);
    in.settings.faderRange = "16";

    SECTION("off: the fader's grid only")
    {
        CHECK(closeTo(*faderTo(in, 7.03).speedCents, cents(1.0705)));
    }
    SECTION("semitone: the total moves to whole semitones")
    {
        apply(in, chooseSnap(in, DeckSettings::Snap::Semitone));
        CHECK(in.settings.snap == DeckSettings::Snap::Semitone);
        CHECK(*faderTo(in, 7.0).speedCents == 100.0);
        CHECK(*faderTo(in, 9.0).speedCents == 100.0);
        CHECK(*faderTo(in, 9.25).speedCents == 200.0);
        CHECK(*faderTo(in, -3.0).speedCents == -100.0);
        CHECK(*faderTo(in, 1.0).speedCents == 0.0);
        // Typed values stay exact (8.1: the total equals what was typed).
        CHECK(closeTo(*typeTotal(in, strip::Field::Cents, "+119.44").speedCents, 119.44));
        CHECK(closeTo(*typeResult(in, "150").speedCents, cents(150.0 / 140.0)));
    }
    SECTION("key: the nearest exact landing given the tuning offset")
    {
        in.settings.tuningCents = 20.0;
        apply(in, chooseSnap(in, DeckSettings::Snap::Key));
        CHECK(*faderTo(in, 7.0).speedCents == 80.0);    // total 137.1 c -> +1 st -> 100 - 20
        CHECK(*faderTo(in, 0.5).speedCents == -20.0);   // total 28.6 c -> 0 st -> 0 - 20
        const View v = makeView(in);
        CHECK(v.snap == DeckSettings::Snap::Key);
    }
    SECTION("at the new tempo the snap is advice, not applied")
    {
        in.settings.tempoRef = DeckSettings::TempoRef::New;
        in.settings.originalBpm = 140.0;
        setHost(in, 140.0);
        apply(in, chooseSnap(in, DeckSettings::Snap::Semitone));
        const Edit e = faderTo(in, 7.0);
        CHECK(closeTo(*e.speedCents, cents(1.07)));
        apply(in, e);
        // The ratio is fixed by the two tempos: "set FL to 148.325 for exactly +1 st" (8.5), here with the 7 %.
        const View v = makeView(in);
        CHECK(v.snapAdvice == "set FL to " + units::formatBpm(140.0 * std::exp2(1.0 / 12.0) / 1.07) + " for exactly +1 st");
        // 8.5's own example: near +1 st from 140, FL is told the tempo for exactly +1 st.
        in.settings.speedCents = 0.0;
        setHost(in, 147.0);
        CHECK(makeView(in).snapAdvice == "set FL to 148.325 for exactly +1 st");
        setHost(in, 140.0);
        CHECK(makeView(in).snapAdvice == "on the grid: exactly 0 st");
    }
    SECTION("double-click resets to 0, unsnapped")
    {
        in.settings.tuningCents = 20.0;
        apply(in, chooseSnap(in, DeckSettings::Snap::Key));
        CHECK(*faderReset(in).speedCents == 0.0);
    }
}

TEST_CASE("view-model: the key readout shows both neighbours with hysteresis", "[deck][view]")
{
    Inputs in = at(140.0);
    apply(in, typeKey(in, "A min"));

    const auto readAt = [&in](double speed) {
        in.settings.speedCents = speed;
        const View v = makeView(in);
        in.window.keyBoth = v.readingBoth;
        return v;
    };

    View v = readAt(36.0);
    CHECK_FALSE(v.readingBoth);
    CHECK(v.reading == "A min (8A) +36.0 c");
    v = readAt(38.0);
    CHECK(v.readingBoth);
    CHECK(v.reading == "between A min (8A) +38.0 c and Bb min (3A) -62.0 c");
    v = readAt(35.0);  // between 33 and 37: what was shown stays
    CHECK(v.readingBoth);
    v = readAt(32.0);
    CHECK_FALSE(v.readingBoth);
    v = readAt(35.0);
    CHECK_FALSE(v.readingBoth);

    // The same rules in the shared readout the Host will use.
    common::KeyReadout readout;
    CHECK_FALSE(readout.update(keys::Key{9, keys::Mode::Minor}, units::ratioFromCents(-36.0), 0.0, keys::Notation::NoteNames).both);
    CHECK(readout.update(keys::Key{9, keys::Mode::Minor}, units::ratioFromCents(-40.26), 0.0, keys::Notation::NoteNames).both);
    CHECK(readout.update(keys::Key{9, keys::Mode::Minor}, units::ratioFromCents(-34.0), 0.0, keys::Notation::NoteNames).both);
    CHECK_FALSE(readout.update(keys::Key{9, keys::Mode::Minor}, units::ratioFromCents(-30.0), 0.0, keys::Notation::NoteNames).both);

    // Camelot first, as in rekordbox; and with no key, semitones and cents.
    in.window.notation = keys::Notation::CamelotFirst;
    in.window.keyBoth = false;
    in.settings.speedCents = cents(150.0 / 140.0);
    CHECK(makeView(in).reading == "3A (Bb min) +19.4 c");
    CHECK(makeView(in).typedKey == "8A (A min)");
    apply(in, typeKey(in, ""));
    CHECK(in.settings.key.isEmpty());
    const View none = makeView(in);
    CHECK(none.reading == "+1 st +19.4 c");
    CHECK(none.typedKey.empty());
}

TEST_CASE("view-model: keys and tunings as typed", "[deck][view]")
{
    Inputs in = at(140.0);
    CHECK(typeKey(in, "8a").setting("key").toString() == "A min");
    CHECK(typeKey(in, "F#m").setting("key").toString() == "F# min");
    CHECK(typeKey(in, "Bb").setting("key").toString() == "Bb maj");
    CHECK(closeTo(static_cast<double>(typeTuning(in, "+7.85").setting("tuningCents")), 7.85));
    CHECK(closeTo(static_cast<double>(typeTuning(in, "442 Hz").setting("tuningCents")), cents(442.0 / 440.0)));
    in.settings.tuningCents = -12.5;
    CHECK(makeView(in).tuning == "-12.50 c");
}

//==================================================================================================
// The fader (8.5)

TEST_CASE("view-model: the fader's ranges grid ends and the parameter's floor", "[deck][view]")
{
    Inputs in = at(140.0);
    View v = makeView(in);
    CHECK(v.rangeIndex == 2);  // 10 by default (6.14)
    CHECK(v.faderLow == -10.0);
    CHECK(v.faderHigh == 10.0);
    CHECK(v.faderLowText == "-10");
    CHECK(v.faderHighText == "+10");

    struct Expect
    {
        std::size_t index;
        const char* name;
        double low, high, step;
    };
    for (const Expect& e : {Expect{0, "6", -6, 6, 0.02}, Expect{1, "8", -8, 8, 0.05}, Expect{2, "10", -10, 10, 0.05},
                            Expect{3, "16", -16, 16, 0.05}, Expect{4, "WIDE", -75, 100, 0.5}, Expect{5, "custom", -10, 10, 0.05}})
    {
        const Edit choose = chooseRange(in, e.index);
        CHECK(choose.setting("faderRange").toString() == e.name);
        Inputs r = in;
        apply(r, choose);
        v = makeView(r);
        CHECK(v.rangeIndex == e.index);
        CHECK(v.faderLow == e.low);
        CHECK(v.faderHigh == e.high);
        CHECK(v.faderStep == e.step);
    }

    // The fader's values sit on the step grid and inside the span.
    in.settings.faderRange = "6";
    CHECK(closeTo(*faderTo(in, 3.009).speedCents, cents(1.03)));
    CHECK(closeTo(*faderTo(in, 3.011).speedCents, cents(1.0302)));
    CHECK(closeTo(*faderTo(in, 9.0).speedCents, cents(1.06)));
    in.settings.faderRange = "WIDE";
    CHECK(closeTo(*faderTo(in, 33.3).speedCents, cents(1.335)));
    CHECK(*faderTo(in, 100.0).speedCents == 1200.0);
    CHECK(*faderTo(in, -75.0).speedCents == -2400.0);
    v = makeView(in);
    CHECK(v.faderLowText == "-75");
    CHECK(v.faderHighText == "+100");

    // custom +/-100 %: below -75 % the parameter cannot follow (-2400 c), so that part is marked.
    const Edit custom = typeCustomRange(in, "100");
    CHECK(custom.setting("faderRange").toString() == "custom");
    CHECK(custom.setting("faderCustomPct") == juce::var(100.0));
    apply(in, custom);
    v = makeView(in);
    CHECK(v.faderLow == -100.0);
    CHECK(v.unreachableBelow == -75.0);
    CHECK(v.customPercent == "100");
    CHECK(*faderTo(in, -90.0).speedCents == -2400.0);

    // The fader shows the speed in percent.
    in.settings.speedCents = cents(1.12);
    v = makeView(in);
    CHECK(closeTo(v.faderPercent, 12.0));
    CHECK(v.faderText == "+12.000 %");

    // glide (7.3: 5 .. 2000 ms, the Deck's default 80).
    CHECK(makeView(at(140.0)).glide == "80");
    CHECK(typeGlide(in, "20 ms").setting("glideMs") == juce::var(20.0));
    CHECK(typeGlide(in, "1").setting("glideMs") == juce::var(5.0));
}

TEST_CASE("view-model: TAPE shades the fader above 1.00x with nothing banked", "[deck][view]")
{
    Inputs starved = tapeAt(150.0, cents(160.0 / 150.0), EngineState::Starved);
    View v = makeView(starved);
    CHECK(v.shadeFrom == 0.0);
    CHECK(v.shadeTo == v.faderHigh);
    CHECK(v.bankText.empty());

    // With a bank (an earlier slow-down) nothing is shaded, and the bank's lifetime at this speed is shown.
    Inputs banked = tapeAt(150.0, cents(160.0 / 150.0), EngineState::Bank);
    banked.status.block.bank = 4.0 * kRate;
    v = makeView(banked);
    CHECK(v.shadeFrom >= v.shadeTo);
    CHECK(v.bankText == "bank 4.00 s = 60.0 s at this speed");

    // In THRU nothing is shaded.
    v = makeView(at(150.0, 100.0));
    CHECK(v.shadeFrom >= v.shadeTo);
}

//==================================================================================================
// The state line and the badge (6.6.3, 8.8)

TEST_CASE("view-model: the state line and badge follow the corridor state", "[deck][view]")
{
    SECTION("THRU shows nothing")
    {
        const View v = makeView(at(140.0));
        CHECK_FALSE(v.tape);
        CHECK(v.badge.empty());
        CHECK(v.state.empty());
        CHECK_FALSE(v.corridorVisible);
    }
    SECTION("BEHIND with seconds and the time to a full ring")
    {
        Inputs in = tapeAt(150.0, cents(140.0 / 150.0), EngineState::Behind);
        in.status.block.lag = 4.0 * kRate;
        const View v = makeView(in);
        CHECK(v.tape);
        CHECK(v.badge == "TRUE VARISPEED");
        CHECK(v.badgeTone == Tone::Accent);
        CHECK(v.state == "BEHIND 4.00 s - ring full in 14:00");
        CHECK(v.corridorVisible);
        CHECK(v.ringText == "ring 60 s");
        CHECK(closeTo(v.headSeconds, 4.0 + 66.0 / kRate));
        CHECK(v.corridorText == "lag 4.00 s");
    }
    SECTION("HOLDING offers Return")
    {
        Inputs in = tapeAt(150.0, 0.0, EngineState::Holding);
        in.status.block.lag = 3.2 * kRate;
        const View v = makeView(in);
        CHECK(v.state == "HOLDING 3.2 s at 1.00x");
        CHECK(v.badge == "1.00x");
        CHECK(v.returnEnabled);
    }
    SECTION("STARVED in the warning colour")
    {
        const View v = makeView(tapeAt(150.0, cents(160.0 / 150.0), EngineState::Starved));
        CHECK(v.state == "1.00x (STARVED) - nothing banked");
        CHECK(v.stateTone == Tone::Warning);
        CHECK(v.badge == "1.00x (STARVED)");
        CHECK(v.badgeTone == Tone::Warning);
    }
    SECTION("STOPPED, LOCKED, BANK")
    {
        CHECK(makeView(tapeAt(150.0, 0.0, EngineState::Stopped)).state == "STOPPED: 1.00x");
        CHECK(makeView(tapeAt(150.0, 0.0, EngineState::Stopped)).badge == "STOPPED: 1.00x");
        const View locked = makeView(tapeAt(150.0, 0.0, EngineState::Locked));
        CHECK(locked.state == "LOCKED");
        CHECK(locked.stateTone == Tone::Good);
        Inputs bank = tapeAt(150.0, cents(1.0714), EngineState::Bank);
        bank.status.block.bank = 0.62 * kRate;
        CHECK(makeView(bank).state == "BANK 0.62 s = 8.7 s left");
        CHECK(makeView(bank).badge == "TRUE VARISPEED");
    }
    SECTION("PREPARING, a failed ring, bypass, a render, CLAMPED, RING FULL")
    {
        Inputs preparing = tapeAt(150.0, 0.0, EngineState::Idle);
        preparing.status.block.ringReady = 0;
        CHECK(makeView(preparing).state == "PREPARING the 60 s ring");
        CHECK(makeView(preparing).badge == "PREPARING");
        preparing.status.ringFailed = 1;
        CHECK(makeView(preparing).state == "RING FAILED: not enough memory for a 60 s ring");

        Inputs bypassed = tapeAt(150.0, 100.0, EngineState::Idle);
        bypassed.status.block.bypassed = 1;
        bypassed.status.block.tapeEngaged = 0;
        CHECK(makeView(bypassed).state == "BYPASSED: the input, 66 samples late");

        Inputs render = tapeAt(150.0, 100.0, EngineState::Idle);
        render.status.block.rendering = 1;
        render.status.block.tapeEngaged = 0;
        CHECK(makeView(render).state == "EXPORT (MASTER): held speed not in FL's file");
        CHECK(makeView(render).badge == "EXPORT");

        Inputs clamped = tapeAt(150.0, 1500.0, EngineState::Starved);
        clamped.status.block.speedClamped = 1;
        CHECK(makeView(clamped).state == "1.00x (STARVED) - nothing banked - CLAMPED at 2.00x");

        CHECK(makeView(tapeAt(150.0, -100.0, EngineState::RingFull)).state == "RING FULL: back to rest");

        Inputs waiting = tapeAt(150.0, 0.0, EngineState::Idle);
        waiting.status.block.tapeEngaged = 0;
        CHECK(makeView(waiting).state == "TAPE: waiting for the audio thread");
    }
}

//==================================================================================================
// The instruction lines (8.7, 6.6.6, 6.8.4)

TEST_CASE("view-model: the instruction lines follow the mode the speed and the placement", "[deck][view]")
{
    SECTION("THRU at the original tempo is a calculator")
    {
        Inputs in = at(125.0, cents(140.0 / 125.0));
        apply(in, typeKey(in, "A min"));
        const View v = makeView(in);
        REQUIRE_FALSE(v.lines.empty());
        CHECK(v.lines[0].text == "FL is at 125.000. Nothing is processed. A print of this project at 140.000 would be "
                                 "+196.20 c: B min (10A) -3.8 c.");
        CHECK(v.printTotal == "140.000 BPM (+196.20 c)");
    }
    SECTION("THRU at the new tempo is the Inspector")
    {
        Inputs in = at(140.0);
        in.settings.tempoRef = DeckSettings::TempoRef::New;
        in.settings.originalBpm = 125.0;
        const View v = makeView(in);
        REQUIRE_FALSE(v.lines.empty());
        // The Host is parked with MS2 (2026-12-11): the line names Resample clips only.
        CHECK(v.lines[0].text == "FL is at 140.000, original 125.000. Resample clips are already varispeeded; "
                                 "this plugin passes audio through. Sampler one-shot channels: set their pitch to +196 c. "
                                 "For a pitch shifter on the master (an approximation): +196.20 c.");
    }
    SECTION("TAPE slower on the Master")
    {
        Inputs in = tapeAt(150.0, cents(140.0 / 150.0), EngineState::Behind);
        in.status.placement = static_cast<int>(Placement::Master);
        in.status.notificationSeen = 1;
        const View v = makeView(in);
        REQUIRE(v.lines.size() >= 2);
        CHECK(v.lines[0].text == "FL: leave the tempo at 150.000. You hear 140.000, true varispeed, falling behind "
                                 "4.00 s per minute; Return catches up.");
        // 6.8.4's line, which offers to arm the export print (6.8.3 step 1; T3.05).
        CHECK(v.lines[1].text == "Export: FL's file is the 150.000 BPM original. Spool writes the 140.000 BPM print if armed: "
                                 "arm PRINT ON EXPORT, or drop FL's file on Print.");
    }
    SECTION("TAPE faster offers the routes")
    {
        // 8.8, with MS3's routes and their figures (T3.07).
        const View v = makeView(tapeAt(150.0, cents(160.0 / 150.0), EngineState::Starved));
        REQUIRE_FALSE(v.lines.empty());
        CHECK(v.lines[0].text.starts_with("To hear 160.000 now: loop a section (a 4-bar loop pre-rolls "));
        CHECK(v.lines[0].text.ends_with("or set a lookahead (2.00 s buys 0:30). For the faster file, arm PRINT ON EXPORT or "
                                        "drop FL's export on Print."));
    }
    SECTION("TAPE faster from a bank")
    {
        Inputs in = tapeAt(150.0, cents(160.0 / 150.0), EngineState::Bank);
        in.status.block.bank = 2.0 * kRate;
        const View v = makeView(in);
        REQUIRE_FALSE(v.lines.empty());
        // MS3: the bank may be a lookahead's or a pre-roll's as well as a slow-down's.
        CHECK(v.lines[0].text == "FL: leave the tempo at 150.000. You hear 160.000, true varispeed, from the bank; when it "
                                 "runs out the speed glides back to 1.00x.");
    }
    SECTION("TAPE on a track drifts against the others")
    {
        Inputs in = tapeAt(140.0, cents(150.0 / 140.0), EngineState::Starved);
        in.status.placement = static_cast<int>(Placement::Track);
        const View v = makeView(in);
        REQUIRE_FALSE(v.lines.empty());
        CHECK(v.lines[0].text == "On a track or bus: a held speed drifts this track 4.29 s/min against the others. "
                                 "Use the gestures for moves that come back in time.");
    }
    SECTION("the standing export warning and the automated speed line")
    {
        Inputs in = tapeAt(150.0, cents(140.0 / 150.0), EngineState::Behind);
        in.status.standingWarning = 1;
        in.status.speedAutomated = 1;
        const View v = makeView(in);
        bool standing = false;
        bool automated = false;
        for (const auto& line : v.lines)
        {
            standing = standing || (line.text == common::notifications::kStandingExportWarning && line.tone == Tone::Warning);
            automated = automated || line.text == common::notifications::kAutomatedSpeedLine;
        }
        CHECK(standing);
        CHECK(automated);
    }
    SECTION("the EFFECT role renders TAPE")
    {
        Inputs in = tapeAt(150.0, cents(140.0 / 150.0), EngineState::Behind);
        in.settings.exportRole = ExportRole::Effect;
        in.status.exportRole = static_cast<int>(ExportRole::Effect);
        const View v = makeView(in);
        REQUIRE(v.lines.size() >= 2);
        CHECK(v.lines[1].text == "Export (EFFECT role): FL's file gets what TAPE plays, speed and its automation included.");
    }
    SECTION("sticky notes")
    {
        Inputs in = at(140.0);
        in.status.notes = kNoteSpeedNotRendered | kNoteLateRenderDetection;
        const View v = makeView(in);
        REQUIRE(v.notes.size() == 2);
        CHECK(v.notes[0].bit == kNoteSpeedNotRendered);
        CHECK(v.notes[0].text == common::notifications::kSpeedNotRenderedNote);
        CHECK(v.notes[1].bit == kNoteLateRenderDetection);
    }
}

TEST_CASE("view-model: the standing export warning asks to check that Notify is still ticked, and names no preset",
          "[deck][view]")
{
    // 6.8.4, measure M7: FL 26.2 ticks "Notify about rendering mode" by default for a new VST3, so the warning shows
    // only until the first notified render, or for a user who unticked the option. It asks to check the option, not to
    // tick it and save a "Spool Deck" preset.
    Inputs in = tapeAt(150.0, cents(140.0 / 150.0), EngineState::Behind);
    in.status.standingWarning = 1;
    const View v = makeView(in);
    const auto warning = std::find_if(v.lines.begin(), v.lines.end(), [](const auto& line) {
        return line.text.rfind("FL has not yet told Spool when it exports.", 0) == 0;
    });
    REQUIRE(warning != v.lines.end());
    CHECK(warning->tone == Tone::Warning);
    CHECK(warning->text == "FL has not yet told Spool when it exports. Switch to THRU before exporting, or check that "
                           "Notify about rendering mode is still ticked in the wrapper (FL's default).");
}

TEST_CASE("view-model: resume placement role and print texts", "[deck][view]")
{
    Inputs in = at(140.0, cents(150.0 / 140.0));
    in.status.resumePending = 1;
    in.status.resumeCents = cents(150.0 / 140.0);
    View v = makeView(in);
    CHECK(v.resume == "TAPE +119.44 c: resume");
    in.status.resumeArmed = 1;
    CHECK(makeView(in).resume == "TAPE +119.44 c (print armed): resume");

    in.status.placement = static_cast<int>(Placement::Master);
    in.status.trackNameKnown = 1;
    CHECK(makeView(in).placement == "Master (auto)");
    in.status.placement = static_cast<int>(Placement::Unknown);
    in.status.trackNameKnown = 0;
    CHECK(makeView(in).placement == "not known: say where");
    in.settings.placement = PlacementSetting::Track;
    in.status.placementSetting = static_cast<int>(PlacementSetting::Track);
    in.status.placement = static_cast<int>(Placement::Track);
    CHECK(makeView(in).placement == "a track or bus");
    CHECK(choosePlacement(in, PlacementSetting::Master).setting("placement").toString() == "MASTER");

    CHECK(chooseRole(in, ExportRole::Effect).setting("exportRole").toString() == "EFFECT");
    CHECK(typeProject(in, "  beat ").setting("projectName").toString() == "beat");

    const Edit speeds = typePrintSpeeds(in, "150 and 110");
    const juce::var list = speeds.setting("printSpeeds");
    REQUIRE(list.isArray());
    REQUIRE(list.size() == 2);
    CHECK(closeTo(static_cast<double>(list[0]), cents(150.0 / 140.0)));
    CHECK(closeTo(static_cast<double>(list[1]), cents(110.0 / 140.0)));
    apply(in, speeds);
    CHECK(makeView(in).printSpeeds == "150.000, 110.000");
    CHECK(typePrintSpeeds(in, "").setting("printSpeeds").size() == 0);
}

//==================================================================================================
// The shared strip model (8.4) and the window's formats

TEST_CASE("strip: typed numbers keep the accepted decimals", "[deck][view][strip]")
{
    using strip::Field;
    CHECK(closeTo(*strip::parseNumber(Field::Percent, "+7.14285"), 7.1429, 1e-12));
    CHECK(closeTo(*strip::parseNumber(Field::Percent, "-6.6667 %"), -6.6667, 1e-12));
    CHECK(closeTo(*strip::parseNumber(Field::Cents, "119.4428"), 119.44, 1e-12));
    CHECK(closeTo(*strip::parseNumber(Field::Cents, "-31.77 c"), -31.77, 1e-12));
    CHECK(closeTo(*strip::parseNumber(Field::Semitones, "1.19443 st"), 1.194, 1e-12));
    CHECK(closeTo(*strip::parseNumber(Field::Semitones, "+1 st +19.4 c"), 1.194, 1e-12));
    CHECK(closeTo(*strip::parseNumber(Field::Semitones, "-1 st -5 c"), -1.05, 1e-12));
    CHECK(*strip::parseNumber(Field::Ratio, "15/14") == 15.0 / 14.0);
    CHECK(*strip::parseNumber(Field::Ratio, "x1.12") == 1.12);
    CHECK(*strip::parseNumber(Field::Ratio, "6:5") == 1.2);
    CHECK(*strip::parseNumber(Field::Hz, "44.1k") == 44100.0);
    CHECK(*strip::parseNumber(Field::Hz, "48 kHz") == 48000.0);
    CHECK(*strip::parseNumber(Field::Hz, "432.004 Hz") == 432.0);
    CHECK(*strip::parseNumber(Field::Bpm, "148.3253") == 148.3253);
    CHECK(*strip::parseNumber(Field::Bpm, "140 BPM") == 140.0);
    CHECK(*strip::parseNumber(Field::Ms, "80 ms") == 80.0);

    for (const char* bad : {"", "  ", "+", "7 st", "lots", "nan", "inf", "1e999", "--3", "3..1"})
        CHECK_FALSE(strip::parseNumber(Field::Percent, bad).has_value());
    CHECK_FALSE(strip::parseNumber(Field::Ratio, "1/0").has_value());
    CHECK_FALSE(strip::parseNumber(Field::Cents, "7 %").has_value());

    CHECK(closeTo(*strip::parseTuningCents("+7.85"), 7.85, 1e-12));
    CHECK(closeTo(*strip::parseTuningCents("442 Hz"), cents(442.0 / 440.0)));
    CHECK(closeTo(*strip::parseTuningCents("A4 = 442"), cents(442.0 / 440.0)));
    CHECK(closeTo(*strip::parseTuningCents("442"), cents(442.0 / 440.0)));
    CHECK(*strip::parseTuningCents("+60") == 50.0);
    CHECK_FALSE(strip::parseTuningCents("flat").has_value());
}

TEST_CASE("strip: speed lists for Print", "[deck][view][strip]")
{
    auto list = strip::parseSpeedList("140 and 110", 125.0);
    REQUIRE(list.has_value());
    REQUIRE(list->size() == 2);
    CHECK(closeTo((*list)[0], cents(140.0 / 125.0)));
    CHECK(closeTo((*list)[1], cents(110.0 / 125.0)));

    list = strip::parseSpeedList("+1 st, -50 c; x1.12 7%", 125.0);
    REQUIRE(list.has_value());
    REQUIRE(list->size() == 4);
    CHECK(closeTo((*list)[0], 100.0));
    CHECK(closeTo((*list)[1], -50.0));
    CHECK(closeTo((*list)[2], cents(1.12)));
    CHECK(closeTo((*list)[3], cents(1.07)));

    CHECK(strip::parseSpeedList("", 125.0)->empty());
    CHECK_FALSE(strip::parseSpeedList("140, fast", 125.0).has_value());
    CHECK_FALSE(strip::parseSpeedList("140", 0.0).has_value());  // a BPM needs a SOURCE
    CHECK(strip::speedListText({cents(140.0 / 125.0), cents(110.0 / 125.0)}, 125.0) == "140.000, 110.000");
    CHECK(strip::speedListText({100.0}, 0.0) == "+100.00 c");
}

TEST_CASE("view-model: lengths peaks and folder sizes as the Print panel shows them", "[deck][view]")
{
    CHECK(lengthText(160.714) == "2:40.714");
    CHECK(lengthText(180.0) == "3:00.000");
    CHECK(lengthText(4.5) == "0:04.500");
    CHECK(lengthText(-1.0) == "-");
    CHECK(dbfsText(std::pow(10.0, -0.3 / 20.0)) == "-0.3 dBFS");
    CHECK(dbfsText(std::pow(10.0, 1.24 / 20.0)) == "+1.2 dBFS");
    CHECK(dbfsText(0.0) == "-inf dBFS");
    CHECK(bytesText(1288490189ull) == "1.2 GB");
    CHECK(bytesText(340ull * 1024 * 1024) == "340 MB");
    CHECK(bytesText(12ull * 1024) == "12 kB");
    CHECK(bytesText(0) == "0 B");
}
