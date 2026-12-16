// DESIGN 13.3 "Units, key maths", the units part (T1.04): every conversion of 8.2 round-trips to 1e-12;
// the table of 8.3 to the precision it is printed with; the constants, ladders and examples of 8.1 to
// 8.5; the display text of 8.4. The expected figures are the design's, re-derived with exact rational
// arithmetic at 60 digits (Python fractions and decimal), never with this code.

#include "spool_core/Units.h"

#include "decimal_text.h"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <limits>
#include <random>
#include <string>

namespace
{
    namespace units = spool::units;
    using spool::test::closeTo;
    using spool::test::decimalText;

    // Counts the comparisons that miss 1e-12 and reports the first few, so a sweep of thousands of
    // values stays one assertion when it passes.
    struct RoundTrips
    {
        int misses = 0;

        void expect(const char* what, double input, double got, double want)
        {
            if (closeTo(got, want, 1e-12))
                return;
            if (++misses <= 5)
            {
                CAPTURE(what, input, got, want);
                CHECK(closeTo(got, want, 1e-12));
            }
        }
    };
}

TEST_CASE("Units: every conversion of 8.2 and 8.1 round-trips to 1e-12", "[units]")
{
    std::mt19937_64 rng(0x5B001A7Eu);
    std::uniform_real_distribution<double> octaves(-4.0, 4.0);  // ratios 1/16 .. 16, beyond the plugins' 0.25 .. 4
    std::uniform_real_distribution<double> unit(0.0, 1.0);
    RoundTrips trips;

    for (int k = 0; k < 20000; ++k)
    {
        const double r = std::exp2(octaves(rng));
        trips.expect("ratio -> percent -> ratio", r, units::ratioFromPercent(units::percentFromRatio(r)), r);
        trips.expect("ratio -> cents -> ratio", r, units::ratioFromCents(units::centsFromRatio(r)), r);
        trips.expect("ratio -> semitones -> ratio", r, units::ratioFromSemitones(units::semitonesFromRatio(r)), r);
        trips.expect("cents = 100 semitones", r, units::centsFromRatio(r), 100.0 * units::semitonesFromRatio(r));

        const double bpm = 20.0 + 979.0 * unit(rng);  // the declared range, 20 .. 999
        const double outBpm = units::bpmOut(bpm, r);
        trips.expect("BPM pair -> ratio", r, units::ratioFromBpmPair(bpm, outBpm), r);
        trips.expect("BPM out -> BPM in", r, units::bpmIn(outBpm, r), bpm);
        trips.expect("RESULT -> speed -> RESULT", r,
                     units::bpmOut(bpm, units::totalRatio(1.0, units::speedForResultBpm(outBpm, bpm))), outBpm);

        const double length = 1.0 + 1e7 * unit(rng);
        trips.expect("length pair -> ratio", r, units::ratioFromLengths(length, units::lengthOut(length, r)), r);
        trips.expect("A4 becomes -> ratio", r, units::ratioFromA4Hz(units::a4BecomesHz(r)), r);
        const double fromHz = 20.0 + 96000.0 * unit(rng);
        trips.expect("Hz pair -> ratio", r, units::ratioFromHzPair(fromHz, units::hzTo(fromHz, r)), r);

        const double tempoRatio = std::exp2(octaves(rng) / 4.0);
        trips.expect("typed total -> offset -> total", r,
                     units::totalRatio(tempoRatio, units::offsetForTotal(r, tempoRatio)), r);
    }

    for (int k = 0; k < 20000; ++k)
    {
        const double cents = -4800.0 + 9600.0 * unit(rng);
        trips.expect("cents -> ratio -> cents", cents, units::centsFromRatio(units::ratioFromCents(cents)), cents);
        const double semitones = cents / 100.0;
        trips.expect("semitones -> ratio -> semitones", semitones,
                     units::semitonesFromRatio(units::ratioFromSemitones(semitones)), semitones);
        const double percent = -75.0 + 375.0 * unit(rng);
        trips.expect("percent -> ratio -> percent", percent, units::percentFromRatio(units::ratioFromPercent(percent)),
                     percent);
        const double tempoRatio = std::exp2(octaves(rng) / 4.0);
        trips.expect("offset -> total -> offset", cents,
                     units::offsetForTotal(units::totalRatio(tempoRatio, cents), tempoRatio), cents);
        const double residual = -50.0 + 100.0 * unit(rng);
        trips.expect("tuning cents -> A4 -> tuning cents", residual,
                     units::tuningCentsFromA4Hz(units::equivalentA4Hz(residual)), residual);
    }

    CHECK(trips.misses == 0);
}

TEST_CASE("Units: the worked examples of 8.3 to the precision they are printed with", "[units]")
{
    // The ratio of each row is made by the conversion its field uses. "percentShown" and "semitonesShown"
    // are the 8.4 display of the same values (3 decimals); the table itself prints 4.
    struct Row
    {
        const char* name;
        double r;
        int ratioDecimals;
        const char* ratio;
        int percentDecimals;
        const char* percent;
        const char* cents;  // 2 decimals
        int semitoneDecimals;
        const char* semitones;
        const char* length;  // 5 decimals; nullptr where the table prints "-"
        const char* hz440;   // "440 Hz becomes", 2 decimals
        const char* ratioShown;
        const char* percentShown;
        const char* semitonesShown;
    };

    const Row rows[] = {
        {"140 -> 150 BPM", units::ratioFromBpmPair(140.0, 150.0), 6, "1.071429", 4, "+7.1429", "+119.44", 4, "+1.1944",
         "0.93333", "471.43", "1.071429", "+7.143", "+1.194"},
        {"150 -> 140 BPM", units::ratioFromBpmPair(150.0, 140.0), 6, "0.933333", 4, "-6.6667", "-119.44", 4, "-1.1944",
         "1.07143", "410.67", "0.933333", "-6.667", "-1.194"},
        {"125 -> 140 BPM", units::ratioFromBpmPair(125.0, 140.0), 6, "1.120000", 4, "+12.0000", "+196.20", 4, "+1.9620",
         "0.89286", "492.80", "1.120000", "+12.000", "+1.962"},
        {"140 -> 130 BPM", units::ratioFromBpmPair(140.0, 130.0), 6, "0.928571", 4, "-7.1429", "-128.30", 4, "-1.2830",
         "1.07692", "408.57", "0.928571", "-7.143", "-1.283"},
        {"128 -> 124 BPM", units::ratioFromBpmPair(128.0, 124.0), 6, "0.968750", 4, "-3.1250", "-54.96", 4, "-0.5496",
         "1.03226", "426.25", "0.968750", "-3.125", "-0.550"},
        {"174 -> 170 BPM", units::ratioFromBpmPair(174.0, 170.0), 6, "0.977011", 4, "-2.2989", "-40.26", 4, "-0.4026",
         "1.02353", "429.89", "0.977011", "-2.299", "-0.403"},
        {"+1 semitone", units::ratioFromSemitones(1.0), 6, "1.059463", 4, "+5.9463", "+100.00", 4, "+1.0000", "0.94387",
         "466.16", "1.059463", "+5.946", "+1.000"},
        {"440 -> 432 Hz", units::ratioFromHzPair(440.0, 432.0), 6, "0.981818", 4, "-1.8182", "-31.77", 4, "-0.3177",
         "1.01852", "432.00", "0.981818", "-1.818", "-0.318"},
        {"44.1k -> 48k", units::ratioFromHzPair(44100.0, 48000.0), 6, "1.088435", 4, "+8.8435", "+146.71", 4, "+1.4671",
         "0.91875", "478.91", "1.088435", "+8.844", "+1.467"},
        {"33 1/3 -> 45 rpm", units::ratioFromTurntable(units::kRpm33, units::kRpm45), 6, "1.350000", 4, "+35.0000",
         "+519.55", 4, "+5.1955", "0.74074", "594.00", "1.350000", "+35.000", "+5.196"},
        {"CDJ +6 %", units::ratioFromPercent(6.0), 2, "1.06", 0, "+6", "+100.88", 3, "+1.009", nullptr, "466.40",
         "1.060000", "+6.000", "+1.009"},
        {"CDJ -6 %", units::ratioFromPercent(-6.0), 2, "0.94", 0, "-6", "-107.12", 3, "-1.071", nullptr, "413.60",
         "0.940000", "-6.000", "-1.071"},
        {"CDJ +10 %", units::ratioFromPercent(10.0), 2, "1.10", 0, "+10", "+165.00", 3, "+1.650", nullptr, "484.00",
         "1.100000", "+10.000", "+1.650"},
        {"CDJ -10 %", units::ratioFromPercent(-10.0), 2, "0.90", 0, "-10", "-182.40", 3, "-1.824", nullptr, "396.00",
         "0.900000", "-10.000", "-1.824"},
        // The semitones of +/-16 %: the exact values, 12 * log2(1.16) = +2.5694977 and 12 * log2(0.84) = -3.0184652,
        // round to +2.569 and -3.018, which is what the display shows (8.4: the stored double, never the display),
        // and what DESIGN 8.3 prints since Appendix E. Its old +2.570 / -3.019 were the 2-decimal cents divided by
        // 100 and rounded again.
        {"CDJ +16 %", units::ratioFromPercent(16.0), 2, "1.16", 0, "+16", "+256.95", 3, "+2.569", nullptr, "510.40",
         "1.160000", "+16.000", "+2.569"},
        {"CDJ -16 %", units::ratioFromPercent(-16.0), 2, "0.84", 0, "-16", "-301.85", 3, "-3.018", nullptr, "369.60",
         "0.840000", "-16.000", "-3.018"},
    };

    for (const Row& row : rows)
    {
        CAPTURE(row.name);
        CHECK(decimalText(row.r, row.ratioDecimals, false) == row.ratio);
        CHECK(decimalText(units::percentFromRatio(row.r), row.percentDecimals) == row.percent);
        CHECK(decimalText(units::centsFromRatio(row.r), 2) == row.cents);
        CHECK(decimalText(units::semitonesFromRatio(row.r), row.semitoneDecimals) == row.semitones);
        if (row.length != nullptr)
            CHECK(decimalText(units::lengthOut(1.0, row.r), 5, false) == row.length);
        CHECK(decimalText(units::a4BecomesHz(row.r), 2, false) == row.hz440);
        CHECK(decimalText(units::hzTo(440.0, row.r), 2, false) == row.hz440);

        // The same values as the window shows them (8.4).
        CHECK(units::formatRatio(row.r) == row.ratioShown);
        CHECK(units::formatPercent(units::percentFromRatio(row.r)) == row.percentShown);
        CHECK(units::formatCents(units::centsFromRatio(row.r)) == row.cents);
        CHECK(units::formatSemitones(units::semitonesFromRatio(row.r)) == row.semitonesShown);
        CHECK(units::formatHz(units::a4BecomesHz(row.r)) == row.hz440);
    }

    // The notes in the "Reads as" column: what a 140 BPM project becomes.
    CHECK(units::formatBpm(units::bpmOut(140.0, units::ratioFromSemitones(1.0))) == "148.325");
    CHECK(decimalText(units::bpmOut(140.0, units::ratioFromHzPair(440.0, 432.0)), 2, false) == "137.45");
}

TEST_CASE("Units: the constants and ladders of 8.3 and the examples of 8.1 and 6.2", "[units]")
{
    // 8.3 "Useful constants".
    CHECK(decimalText(units::centsFromRatio(units::ratioFromPercent(1.0)), 1) == "+17.2");
    CHECK(decimalText(units::percentFromRatio(units::ratioFromSemitones(1.0)), 4) == "+5.9463");
    CHECK(decimalText(units::percentFromRatio(units::ratioFromSemitones(-1.0)), 4) == "-5.6126");

    // The semitone ladder for a 140 BPM project in the Host: the SOURCE that gives an exact interval.
    CHECK(units::formatBpm(units::bpmIn(140.0, units::ratioFromSemitones(1.0))) == "132.142");
    CHECK(units::formatBpm(units::bpmIn(140.0, units::ratioFromSemitones(2.0))) == "124.726");
    CHECK(units::formatBpm(units::bpmIn(140.0, units::ratioFromSemitones(-1.0))) == "148.325");
    CHECK(units::formatBpm(units::bpmIn(140.0, units::ratioFromSemitones(-2.0))) == "157.145");
    CHECK(units::formatBpm(units::bpmIn(140.0, units::ratioFromSemitones(12.0))) == "70.000");

    // 8.2: percent is asymmetric in pitch; cents add and invert exactly.
    CHECK(decimalText(units::percentFromRatio(units::ratioFromPercent(10.0) * units::ratioFromPercent(-10.0)), 4) ==
          "-1.0000");
    CHECK(decimalText(units::percentFromRatio(1.0 / units::ratioFromPercent(10.0)), 4) == "-9.0909");
    CHECK(closeTo(units::centsFromRatio(units::ratioFromCents(119.44) * units::ratioFromCents(-19.44)), 100.0));
    CHECK(closeTo(units::centsFromRatio(1.0 / units::ratioFromCents(165.0)), -165.0));

    // 8.1: a 150 BPM project, Host in TEMPO lock with SOURCE 140. Typing "+1 st" in the TOTAL row sets the
    // offset to -19.44 c, and the hint gives the SOURCE at which offset 0 would give +1 st.
    const double tempoRatio = units::ratioFromBpmPair(140.0, 150.0);
    CHECK(units::formatCents(units::centsFromRatio(tempoRatio)) == "+119.44");
    const double offset = units::offsetForTotal(units::ratioFromSemitones(1.0), tempoRatio);
    CHECK(units::formatCents(offset) == "-19.44");
    CHECK(closeTo(units::semitonesFromRatio(units::totalRatio(tempoRatio, offset)), 1.0));
    CHECK(units::formatBpm(units::bpmIn(150.0, units::ratioFromSemitones(1.0))) == "141.581");

    // 6.2, FIXED at +8 % and 140: "sounds as if made at 129.630 BPM, plays at 140.000".
    CHECK(units::formatBpm(units::bpmIn(140.0, units::ratioFromPercent(8.0))) == "129.630");

    // MS1 checklist 2: at 140, typing RESULT 150 shows +7.143 %, +119.44 c and +1.194 st.
    const double speed = units::speedForResultBpm(150.0, 140.0);
    const double r = units::totalRatio(1.0, speed);
    CHECK(units::formatCents(speed) == "+119.44");
    CHECK(units::formatPercent(units::percentFromRatio(r)) == "+7.143");
    CHECK(units::formatSemitones(units::semitonesFromRatio(r)) == "+1.194");
    CHECK(units::formatBpm(units::bpmOut(140.0, r)) == "150.000");

    // 8.6 and 8.7: the TOTAL row for 125 -> 140.
    const double total = units::totalRatio(units::ratioFromBpmPair(125.0, 140.0), 0.0);
    CHECK(units::formatPercent(units::percentFromRatio(total)) == "+12.000");
    CHECK(units::formatSemitones(units::semitonesFromRatio(total)) == "+1.962");
    CHECK(units::formatCents(units::centsFromRatio(total)) == "+196.20");
    CHECK(units::formatRatio(total) == "1.120000");
    CHECK(units::formatHz(units::kConcertA4Hz) == "440.00");
    CHECK(units::formatHz(units::hzTo(units::kConcertA4Hz, total)) == "492.80");

    // 6.2, the Deck's "FL is at" switch, new -> original: speed := 1200 * log2(Bh / Bo) + speed leaves the
    // total unchanged.
    const double bh = 140.0;
    const double bo = 125.0;
    const double speedAtNew = -19.44;
    const double speedAtOriginal = units::centsFromRatio(bh / bo) + speedAtNew;
    CHECK(closeTo(units::totalRatio(1.0, speedAtOriginal), units::totalRatio(bh / bo, speedAtNew)));
}

TEST_CASE("Units: the Hz pair presets turntable speeds and typed tuning of 8.2 and 9.2", "[units]")
{
    REQUIRE(units::kHzPairPresets.size() == 6);
    const char* labels[] = {"440 -> 432", "432 -> 440", "44.1k -> 48k", "48k -> 44.1k", "33 1/3 -> 45", "45 -> 33 1/3"};
    const char* cents[] = {"-31.77", "+31.77", "+146.71", "-146.71", "+519.55", "-519.55"};
    for (std::size_t k = 0; k < units::kHzPairPresets.size(); ++k)
    {
        const units::HzPairPreset& preset = units::kHzPairPresets[k];
        CAPTURE(k);
        CHECK(preset.label == labels[k]);
        CHECK(units::formatCents(units::centsFromRatio(units::ratioFromHzPair(preset.from, preset.to))) == cents[k]);
    }

    // Each preset's partner is its exact inverse.
    for (std::size_t k = 0; k < units::kHzPairPresets.size(); k += 2)
    {
        const units::HzPairPreset& there = units::kHzPairPresets[k];
        const units::HzPairPreset& back = units::kHzPairPresets[k + 1];
        CHECK(closeTo(units::ratioFromHzPair(there.from, there.to) * units::ratioFromHzPair(back.from, back.to), 1.0));
    }

    // Turntable: rpm_play / rpm_cut.
    CHECK(closeTo(units::ratioFromTurntable(units::kRpm33, units::kRpm45), 1.35));
    CHECK(units::formatCents(units::centsFromRatio(units::ratioFromTurntable(units::kRpm45, units::kRpm33))) ==
          "-519.55");
    CHECK(closeTo(units::ratioFromTurntable(units::kRpm78, units::kRpm45), 45.0 / 78.0));

    // A tuning typed as A4 in Hz is the same number of cents as the 440 -> f pair (MS1 checklist 2: -31.77 c).
    CHECK(units::formatCents(units::tuningCentsFromA4Hz(432.0)) == "-31.77");
    CHECK(units::tuningCentsFromA4Hz(units::kConcertA4Hz) == 0.0);
    CHECK(units::equivalentA4Hz(0.0) == units::kConcertA4Hz);
    CHECK(units::formatHz(units::equivalentA4Hz(-50.0)) == "427.47");
    CHECK(units::formatHz(units::equivalentA4Hz(50.0)) == "452.89");
    CHECK(closeTo(units::ratioFromA4Hz(432.0), 432.0 / 440.0));
}

TEST_CASE("Units: the fader ranges of 8.5", "[units]")
{
    struct Range
    {
        units::FaderRange range;
        double low;
        double high;
        double fine;
        const char* lowCents;   // 1 decimal, as 8.5 prints them
        const char* highCents;
        const char* fineCents;  // 2 decimals
    };
    // The 16 % span: the exact +256.9498 and -301.8465 c round to +256.9 and -301.8, as DESIGN 8.5 prints them
    // since Appendix E. Its old +257.0 / -301.9 were the 2-decimal cents of 8.3 (+256.95, -301.85) rounded again.
    const Range ranges[] = {
        {units::FaderRange::Pct6, -6.0, 6.0, 0.02, "-107.1", "+100.9", "0.35"},
        {units::FaderRange::Pct8, -8.0, 8.0, 0.05, "-144.4", "+133.2", "0.87"},
        {units::FaderRange::Pct10, -10.0, 10.0, 0.05, "-182.4", "+165.0", "0.87"},
        {units::FaderRange::Pct16, -16.0, 16.0, 0.05, "-301.8", "+256.9", "0.87"},
    };
    for (const Range& range : ranges)
    {
        const units::FaderSpan span = units::faderSpan(range.range);
        CAPTURE(range.lowCents);
        CHECK(span.lowPercent == range.low);
        CHECK(span.highPercent == range.high);
        CHECK(span.fineStepPercent == range.fine);
        CHECK(decimalText(units::centsFromRatio(units::ratioFromPercent(span.lowPercent)), 1) == range.lowCents);
        CHECK(decimalText(units::centsFromRatio(units::ratioFromPercent(span.highPercent)), 1) == range.highCents);
        CHECK(decimalText(units::centsFromRatio(units::ratioFromPercent(span.fineStepPercent)), 2, false) ==
              range.fineCents);
    }
    CHECK(units::kDefaultFaderRange == units::FaderRange::Pct10);

    // WIDE: the Deck's -75 .. +100 % (-2400 / +1200 c), the Host's floor at the bottom; fine step 0.5 % = 8.6 c.
    const units::FaderSpan deckWide = units::faderSpan(units::FaderRange::Wide);
    CHECK(deckWide.lowPercent == -75.0);
    CHECK(deckWide.highPercent == 100.0);
    CHECK(deckWide.fineStepPercent == 0.5);
    CHECK(units::formatCents(units::centsFromRatio(units::ratioFromPercent(deckWide.lowPercent))) == "-2400.00");
    CHECK(units::formatCents(units::centsFromRatio(units::ratioFromPercent(deckWide.highPercent))) == "+1200.00");
    CHECK(decimalText(units::centsFromRatio(units::ratioFromPercent(deckWide.fineStepPercent)), 1, false) == "8.6");

    CHECK(units::hostWideLowPercent(0.5) == -50.0);
    CHECK(units::hostWideLowPercent(0.25) == -75.0);
    CHECK(units::hostWideLowPercent(0.75) == -25.0);
    const units::FaderSpan hostWide = units::faderSpan(units::FaderRange::Wide, units::hostWideLowPercent(0.5));
    CHECK(hostWide.lowPercent == -50.0);
    CHECK(hostWide.highPercent == 100.0);
    CHECK(units::formatCents(units::centsFromRatio(units::ratioFromPercent(hostWide.lowPercent))) == "-1200.00");

    // custom: +/-1 % to +/-100 %, typed; fine step 0.05 %.
    const units::FaderSpan custom = units::faderSpan(units::FaderRange::Custom, units::kDeckWideLowPercent, 2.5);
    CHECK(custom.lowPercent == -2.5);
    CHECK(custom.highPercent == 2.5);
    CHECK(custom.fineStepPercent == 0.05);
    CHECK(units::faderSpan(units::FaderRange::Custom, units::kDeckWideLowPercent, 0.2).highPercent == 1.0);
    CHECK(units::faderSpan(units::FaderRange::Custom, units::kDeckWideLowPercent, 250.0).lowPercent == -100.0);
    CHECK(units::faderSpan(units::FaderRange::Custom, units::kDeckWideLowPercent,
                           std::numeric_limits<double>::quiet_NaN()).highPercent == 1.0);
}

TEST_CASE("Units: the next whole percent above and below (8.5 steps)", "[units]")
{
    // The cents of 1200 * log2(1 + p / 100), from exact arithmetic.
    constexpr double k108 = 133.23757486649274;   // +8 %
    constexpr double k107 = 117.13295595170679;   // +7 %
    constexpr double k109 = 149.19376200264213;   // +9 %
    constexpr double k106 = 100.87711774616947;   // +6 %
    constexpr double k101 = 17.226351572484063;   // +1 %
    constexpr double k099 = -17.399483634138107;  // -1 %
    constexpr double k199 = 1191.322116922709;    // +99 %
    constexpr double k026 = -2332.099765960359;   // -74 %
    constexpr double k201 = 1208.6346016850446;   // +101 %

    // RESULT 150 at 140, +7.142857 %: off the grid, the first step lands on +8 % or +7 %.
    const double t = units::centsFromRatio(150.0 / 140.0);
    CHECK(closeTo(units::nextWholePercentCents(t, +1), k108));
    CHECK(closeTo(units::nextWholePercentCents(t, -1), k107));
    // On the grid, a whole percent.
    CHECK(closeTo(units::nextWholePercentCents(k108, +1), k109));
    CHECK(closeTo(units::nextWholePercentCents(k108, -1), k107));
    CHECK(closeTo(units::nextWholePercentCents(0.0, +1), k101));
    CHECK(closeTo(units::nextWholePercentCents(0.0, -1), k099));
    // A typed "+7 %" reads 7.000000000000006 %: it is on the grid.
    const double typed = units::centsFromRatio(units::ratioFromPercent(7.0));
    CHECK(closeTo(units::nextWholePercentCents(typed, +1), k108));
    CHECK(closeTo(units::nextWholePercentCents(typed, -1), k106));
    CHECK(closeTo(units::nextWholePercentCents(k107 + 1e-7, -1), k106));
    CHECK(closeTo(units::nextWholePercentCents(k107 + 1e-3, -1), k107));

    // The limits are whole percents, reached exactly: +100 % (2x), +300 % (+2400 c), -75 % (-2400 c).
    CHECK(units::nextWholePercentCents(k199, +1) == 1200.0);
    CHECK(units::nextWholePercentCents(units::centsFromRatio(1.995), +1) == 1200.0);
    CHECK(units::nextWholePercentCents(units::centsFromRatio(3.99), +1) == 2400.0);
    CHECK(units::nextWholePercentCents(k026, -1) == -2400.0);
    CHECK(closeTo(units::nextWholePercentCents(1200.0, +1), k201));
    CHECK(closeTo(units::nextWholePercentCents(1200.0, -1), k199));

    // Nothing below -99 %, for cents that are not finite, or with no direction.
    CHECK(std::isnan(units::nextWholePercentCents(units::centsFromRatio(0.01), -1)));
    CHECK(std::isnan(units::nextWholePercentCents(units::centsFromRatio(0.005), -1)));
    CHECK(closeTo(units::nextWholePercentCents(units::centsFromRatio(0.005), +1), units::centsFromRatio(0.01)));
    CHECK(std::isnan(units::nextWholePercentCents(std::numeric_limits<double>::quiet_NaN(), +1)));
    CHECK(std::isnan(units::nextWholePercentCents(-std::numeric_limits<double>::infinity(), +1)));
    CHECK(std::isnan(units::nextWholePercentCents(t, 0)));
}

TEST_CASE("Units: display text follows 8.4", "[units]")
{
    CHECK(units::formatRatio(1.12) == "1.120000");
    CHECK(units::formatRatio(1.0) == "1.000000");
    CHECK(units::formatPercent(12.0) == "+12.000");
    CHECK(units::formatPercent(-9.0909090909) == "-9.091");
    CHECK(units::formatCents(-19.442808) == "-19.44");
    CHECK(units::formatSemitones(1.0) == "+1.000");
    CHECK(units::formatBpm(140.0) == "140.000");
    CHECK(units::formatBpm(124.7258701) == "124.726");
    CHECK(units::formatHz(440.0) == "440.00");

    // Zero has no sign; a non-zero value that rounds to zero keeps its sign (rounding is never hidden).
    CHECK(units::formatPercent(0.0) == "0.000");
    CHECK(units::formatPercent(-0.0) == "0.000");
    CHECK(units::formatCents(0.0) == "0.00");
    CHECK(units::formatPercent(1e-9) == "+0.000");
    CHECK(units::formatPercent(-1e-9) == "-0.000");
    CHECK(units::formatSemitones(-0.0004) == "-0.000");

    // The general form behind them.
    CHECK(units::formatFixed(19.44, 1, true) == "+19.4");
    CHECK(units::formatFixed(-55.04, 1, true) == "-55.0");
    CHECK(units::formatFixed(445.04, 1, false) == "445.0");
    CHECK(units::formatFixed(0.0, 1, true) == "0.0");
    CHECK(units::formatFixed(-0.04, 1, true) == "-0.0");
    CHECK(units::formatFixed(41.0137, 0, false) == "41");
    CHECK(units::formatFixed(1.25, -3, false) == "1");  // precision clamped to 0 .. 17

    // Values that are not finite.
    CHECK(units::formatCents(-std::numeric_limits<double>::infinity()) == "-");
    CHECK(units::formatRatio(std::numeric_limits<double>::quiet_NaN()) == "-");
    CHECK(units::formatBpm(std::numeric_limits<double>::infinity()) == "-");

    // Semitones as "+1 st +19.4 c", with 9.1's rounding; a bare "+1 st" only when it is exact.
    CHECK(units::formatSemitonesAndCents(units::centsFromRatio(units::ratioFromBpmPair(140.0, 150.0))) ==
          "+1 st +19.4 c");
    CHECK(units::formatSemitonesAndCents(units::centsFromRatio(units::ratioFromBpmPair(128.0, 124.0))) ==
          "-1 st +45.0 c");
    CHECK(units::formatSemitonesAndCents(units::centsFromRatio(units::ratioFromBpmPair(174.0, 170.0))) ==
          "0 st -40.3 c");
    CHECK(units::formatSemitonesAndCents(units::centsFromRatio(units::ratioFromBpmPair(125.0, 140.0))) ==
          "+2 st -3.8 c");
    CHECK(units::formatSemitonesAndCents(units::centsFromRatio(units::ratioFromSemitones(1.0))) == "+1 st");
    CHECK(units::formatSemitonesAndCents(units::centsFromRatio(units::ratioFromSemitones(-12.0))) == "-12 st");
    CHECK(units::formatSemitonesAndCents(0.0) == "0 st");
    CHECK(units::formatSemitonesAndCents(-150.0) == "-1 st -50.0 c");
    CHECK(units::formatSemitonesAndCents(150.0) == "+2 st -50.0 c");
    CHECK(units::formatSemitonesAndCents(100.0004) == "+1 st +0.0 c");
    CHECK(units::formatSemitonesAndCents(99.9996) == "+1 st -0.0 c");

    // Latency in samples and milliseconds at the current rate (8.4: 70 samples is 1.46, 1.59, 0.73 ms).
    CHECK(units::formatLatency(70, 48000.0) == "70 smp 1.46 ms");
    CHECK(units::formatLatency(70, 44100.0) == "70 smp 1.59 ms");
    CHECK(units::formatLatency(70, 96000.0) == "70 smp 0.73 ms");
    CHECK(units::formatLatency(66, 48000.0) == "66 smp 1.38 ms");
    CHECK(units::formatLatency(66, 0.0) == "66 smp");
}
