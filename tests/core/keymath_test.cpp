// DESIGN 13.3 "Units, key maths", the key part (T1.04): Camelot shifts for all 24 keys; rounding at +/-50
// and +/-150 c; the "Reads as" column of 8.3; the 37/33 c hysteresis; the snaps of 8.5; the landing advice
// of 9.1. The expected figures are the design's, re-derived with exact rational arithmetic at 60 digits
// (Python fractions and decimal), never with this code.

#include "spool_core/KeyMath.h"
#include "spool_core/Units.h"

#include "decimal_text.h"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <format>
#include <limits>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <vector>

namespace Catch
{
    template <>
    struct StringMaker<spool::keys::Key>
    {
        static std::string convert(const spool::keys::Key& k)
        {
            return std::format("{{pc={}, {}}}", k.pitchClass, k.mode == spool::keys::Mode::Minor ? "minor" : "major");
        }
    };

    template <>
    struct StringMaker<spool::keys::Camelot>
    {
        static std::string convert(const spool::keys::Camelot& c)
        {
            return std::format("{}{}", c.number, c.letter);
        }
    };
}

namespace
{
    namespace keys = spool::keys;
    namespace units = spool::units;
    using keys::Camelot;
    using keys::Key;
    using keys::Mode;
    using spool::test::closeTo;
    using spool::test::decimalText;

    constexpr Key kAMinor{9, Mode::Minor};
    constexpr Key kGMinor{7, Mode::Minor};

    std::vector<Key> allKeys()
    {
        std::vector<Key> all;
        for (const Mode mode : {Mode::Minor, Mode::Major})
            for (int pc = 0; pc < 12; ++pc)
                all.push_back(Key{pc, mode});
        return all;
    }
}

TEST_CASE("KeyMath: the Camelot wheel of 9.1 for all 24 keys", "[keys]")
{
    // DESIGN 9.1's table, numbers 1 .. 12.
    const char* minorNames[] = {"Ab", "Eb", "Bb", "F", "C", "G", "D", "A", "E", "B", "F#", "Db"};
    const char* majorNames[] = {"B", "F#", "Db", "Ab", "Eb", "Bb", "F", "C", "G", "D", "A", "E"};

    for (int number = 1; number <= 12; ++number)
    {
        CAPTURE(number);
        const std::optional<Key> minor = keys::keyFromCamelot(Camelot{number, 'A'});
        const std::optional<Key> major = keys::keyFromCamelot(Camelot{number, 'B'});
        REQUIRE(minor.has_value());
        REQUIRE(major.has_value());
        CHECK(minor->mode == Mode::Minor);
        CHECK(major->mode == Mode::Major);
        CHECK(keys::pitchClassName(minor->pitchClass) == minorNames[number - 1]);
        CHECK(keys::pitchClassName(major->pitchClass) == majorNames[number - 1]);
        CHECK(keys::keyName(*minor) == std::string(minorNames[number - 1]) + " min");
        CHECK(keys::keyName(*major) == std::string(majorNames[number - 1]) + " maj");
        CHECK(keys::camelotOf(*minor) == Camelot{number, 'A'});
        CHECK(keys::camelotOf(*major) == Camelot{number, 'B'});
        CHECK(keys::camelotText(Camelot{number, 'A'}) == std::to_string(number) + "A");
        CHECK((minor->pitchClass + 3) % 12 == major->pitchClass);  // the relative major shares the number
    }

    // Every key has its own code.
    for (const Key& a : allKeys())
        for (const Key& b : allKeys())
            if (! (a == b))
                CHECK_FALSE(keys::camelotOf(a) == keys::camelotOf(b));

    CHECK(keys::keyFromCamelot(Camelot{8, 'a'}) == std::optional<Key>(kAMinor));
    CHECK_FALSE(keys::keyFromCamelot(Camelot{0, 'A'}).has_value());
    CHECK_FALSE(keys::keyFromCamelot(Camelot{13, 'B'}).has_value());
    CHECK_FALSE(keys::keyFromCamelot(Camelot{8, 'C'}).has_value());
}

TEST_CASE("KeyMath: Camelot shifts by 7 per semitone for all 24 keys", "[keys]")
{
    for (const Key& key : allKeys())
    {
        const Camelot code = keys::camelotOf(key);
        for (int n = -36; n <= 36; ++n)
        {
            const Key moved = keys::transpose(key, n);
            const Camelot shifted = keys::shiftCamelot(code, n);
            if (! (keys::camelotOf(moved) == shifted) || moved.mode != key.mode || shifted.letter != code.letter ||
                shifted.number < 1 || shifted.number > 12 || moved.pitchClass != ((key.pitchClass + n) % 12 + 12) % 12)
            {
                CAPTURE(key, n, moved, shifted);
                FAIL("a Camelot shift disagrees with the transposition");
            }
        }
        CHECK(keys::transpose(key, 12) == key);
        CHECK(keys::transpose(key, -24) == key);
        CHECK(keys::keyFromCamelot(code) == std::optional<Key>(key));
    }

    // The examples of 9.1 and 8.3: A minor (8A) up 1 is Bb minor (3A), down 3 is F# minor (11A).
    CHECK(keys::shiftCamelot(Camelot{8, 'A'}, 1) == Camelot{3, 'A'});
    CHECK(keys::shiftCamelot(Camelot{8, 'A'}, -3) == Camelot{11, 'A'});
    CHECK(keys::shiftCamelot(Camelot{6, 'A'}, -1) == Camelot{11, 'A'});  // G minor down 1: F# minor
    CHECK(keys::shiftCamelot(Camelot{5, 'B'}, 7) == Camelot{6, 'B'});     // Eb major up a fifth: Bb major
}

TEST_CASE("KeyMath: the transposition rounds at +/-50 and +/-150 c with ties going up", "[keys]")
{
    struct Case
    {
        double total;
        int n;
        double residual;
    };
    const Case cases[] = {
        {50.0, 1, -50.0},       {-50.0, 0, -50.0},      {150.0, 2, -50.0},      {-150.0, -1, -50.0},
        {250.0, 3, -50.0},      {-250.0, -2, -50.0},    {1150.0, 12, -50.0},    {-1150.0, -11, -50.0},
        {49.99, 0, 49.99},      {-49.99, 0, -49.99},    {50.01, 1, -49.99},     {-50.01, -1, 49.99},
        {149.99, 1, 49.99},     {-149.99, -1, -49.99},  {150.01, 2, -49.99},    {-150.01, -2, 49.99},
        {0.0, 0, 0.0},          {-0.0, 0, 0.0},         {119.44, 1, 19.44},     {-119.44, -1, -19.44},
        {2400.0, 24, 0.0},      {-2400.0, -24, 0.0},    {2350.0, 24, -50.0},    {-2350.0, -23, -50.0},
    };
    for (const Case& c : cases)
    {
        CAPTURE(c.total);
        CHECK(keys::nearestSemitone(c.total) == c.n);
        CHECK(std::abs(keys::residualOf(c.total) - c.residual) < 1e-9);
    }

    // At -150 c, std::round(-1.5) would give -2 and a residual of +50, outside [-50, +50) [rev-dsp F21].
    CHECK(keys::nearestSemitone(-150.0) == -1);
    CHECK(keys::residualOf(-150.0) == -50.0);

    // The doubles on either side of every boundary from -2350 to +2350 c.
    for (int k = -47; k <= 47; k += 2)
    {
        const double boundary = 50.0 * k;
        const double below = std::nextafter(boundary, -1e9);
        const double above = std::nextafter(boundary, 1e9);
        const int n = keys::nearestSemitone(boundary);
        CAPTURE(boundary);
        CHECK(keys::residualOf(boundary) == -50.0);
        CHECK(keys::nearestSemitone(above) == n);
        CHECK(keys::nearestSemitone(below) == n - 1);
        CHECK(keys::residualOf(below) < 50.0);
        CHECK(keys::residualOf(below) > 49.999999);
        CHECK(keys::residualOf(above) >= -50.0);
    }

    // Every total: the residual is in [-50, +50) and total = 100 n + residual.
    std::mt19937_64 rng(0x4E7u);
    std::uniform_real_distribution<double> totals(-4800.0, 4800.0);
    int misses = 0;
    for (int k = 0; k < 100000; ++k)
    {
        const double total = totals(rng);
        const int n = keys::nearestSemitone(total);
        const double residual = keys::residualOf(total);
        if (residual < -50.0 || residual >= 50.0 || ! closeTo(100.0 * n + residual, total, 1e-12) ||
            std::abs(total - 100.0 * n) > 50.0)
        {
            if (++misses <= 3)
            {
                CAPTURE(total, n, residual);
                FAIL_CHECK("residual out of range");
            }
        }
    }
    CHECK(misses == 0);

    // Totals that are not numbers, or absurd, give no transposition.
    CHECK(keys::nearestSemitone(std::numeric_limits<double>::quiet_NaN()) == 0);
    CHECK(keys::nearestSemitone(std::numeric_limits<double>::infinity()) == 0);
    CHECK(keys::nearestSemitone(-1e300) == 0);
}

TEST_CASE("KeyMath: the Reads as column of 8.3 from A minor at A4 = 440", "[keys]")
{
    struct Row
    {
        const char* name;
        double r;
        const char* key;       // the nearest key
        const char* camelot;
        const char* residual;  // 1 decimal; nullptr when exact
        const char* a4;        // 1 decimal
        bool both;             // both neighbours from a fresh readout (|residual| > 37 c)
        const char* text;      // the readout of 9.1
    };
    const Row rows[] = {
        {"140 -> 150 BPM", units::ratioFromBpmPair(140.0, 150.0), "Bb min", "3A", "+19.4", "445.0", false,
         "Bb min (3A) +19.4 c"},
        {"150 -> 140 BPM", units::ratioFromBpmPair(150.0, 140.0), "Ab min", "1A", "-19.4", "435.1", false,
         "Ab min (1A) -19.4 c"},
        {"125 -> 140 BPM", units::ratioFromBpmPair(125.0, 140.0), "B min", "10A", "-3.8", "439.0", false,
         "B min (10A) -3.8 c"},
        {"140 -> 130 BPM", units::ratioFromBpmPair(140.0, 130.0), "Ab min", "1A", "-28.3", "432.9", false,
         "Ab min (1A) -28.3 c"},
        {"128 -> 124 BPM", units::ratioFromBpmPair(128.0, 124.0), "Ab min", "1A", "+45.0", "451.6", true,
         "between Ab min (1A) +45.0 c and A min (8A) -55.0 c"},
        {"174 -> 170 BPM", units::ratioFromBpmPair(174.0, 170.0), "A min", "8A", "-40.3", "429.9", true,
         "between Ab min (1A) +59.7 c and A min (8A) -40.3 c"},
        {"+1 semitone", units::ratioFromSemitones(1.0), "Bb min", "3A", nullptr, "440.0", false, "Bb min (3A) exactly"},
        {"440 -> 432 Hz", units::ratioFromHzPair(440.0, 432.0), "A min", "8A", "-31.8", "432.0", false,
         "A min (8A) -31.8 c"},
        {"44.1k -> 48k", units::ratioFromHzPair(44100.0, 48000.0), "Bb min", "3A", "+46.7", "452.0", true,
         "between Bb min (3A) +46.7 c and B min (10A) -53.3 c"},
        {"33 1/3 -> 45 rpm", units::ratioFromTurntable(units::kRpm33, units::kRpm45), "D min", "7A", "+19.6", "445.0",
         false, "D min (7A) +19.6 c"},
        {"CDJ +6 %", units::ratioFromPercent(6.0), "Bb min", "3A", "+0.9", "440.2", false, "Bb min (3A) +0.9 c"},
        {"CDJ -6 %", units::ratioFromPercent(-6.0), "Ab min", "1A", "-7.1", "438.2", false, "Ab min (1A) -7.1 c"},
        {"CDJ +10 %", units::ratioFromPercent(10.0), "B min", "10A", "-35.0", "431.2", false, "B min (10A) -35.0 c"},
        {"CDJ -10 %", units::ratioFromPercent(-10.0), "G min", "6A", "+17.6", "444.5", false, "G min (6A) +17.6 c"},
        // 8.3's CDJ rows give the nearest key only; at -43.1 c the readout of 9.1 shows both neighbours.
        {"CDJ +16 %", units::ratioFromPercent(16.0), "C min", "5A", "-43.1", "429.2", true,
         "between B min (10A) +56.9 c and C min (5A) -43.1 c"},
        {"CDJ -16 %", units::ratioFromPercent(-16.0), "F# min", "11A", "-1.8", "439.5", false, "F# min (11A) -1.8 c"},
    };

    for (const Row& row : rows)
    {
        CAPTURE(row.name);
        const keys::KeyReading reading = keys::readKey(kAMinor, row.r);
        CHECK(keys::keyName(reading.key) == row.key);
        CHECK(keys::camelotText(keys::camelotOf(reading.key)) == row.camelot);
        if (row.residual != nullptr)
        {
            CHECK_FALSE(reading.exact());
            CHECK(decimalText(reading.residualCents, 1) == row.residual);
        }
        else
        {
            CHECK(reading.exact());
        }
        CHECK(decimalText(reading.a4EquivalentHz, 1, false) == row.a4);
        CHECK(keys::a4Text(reading.a4EquivalentHz) == std::string("A4 = ") + row.a4);
        const bool both = keys::showBothNeighbours(reading.residualCents, false);
        CHECK(both == row.both);
        CHECK(keys::readingText(reading, both) == row.text);
        CHECK(closeTo(reading.totalCents, units::centsFromRatio(row.r)));
        CHECK(reading.semitones == keys::nearestSemitone(reading.totalCents));
    }

    // MS1 checklist 2: at 140 with RESULT 150 and A min typed, the Deck reads this.
    const keys::KeyReading up = keys::readKey(kAMinor, units::ratioFromBpmPair(140.0, 150.0));
    CHECK(keys::readingText(up, false) + ", " + keys::a4Text(up.a4EquivalentHz) == "Bb min (3A) +19.4 c, A4 = 445.0");

    // 9.1: 128 -> 124 from G minor reads between F# minor and G minor; Camelot first, as in rekordbox.
    const keys::KeyReading fromG = keys::readKey(kGMinor, units::ratioFromBpmPair(128.0, 124.0));
    CHECK(keys::readingText(fromG, true) == "between F# min (11A) +45.0 c and G min (6A) -55.0 c");
    CHECK(keys::readingText(fromG, true, keys::Notation::CamelotFirst) ==
          "between 11A (F# min) +45.0 c and 6A (G min) -55.0 c");
    CHECK(keys::readingText(up, false, keys::Notation::CamelotFirst) == "3A (Bb min) +19.4 c");
    CHECK(fromG.semitones == -1);
    CHECK(fromG.otherSemitones() == 0);
    CHECK(fromG.otherKey() == kGMinor);
    CHECK(decimalText(fromG.otherResidualCents(), 2) == "-54.96");

    // 8.7's THRU calculator line: "+196.20 c: B min (10A) -3.8 c".
    const keys::KeyReading print = keys::readKey(kAMinor, units::ratioFromBpmPair(125.0, 140.0));
    CHECK(units::formatCents(print.totalCents) + " c: " + keys::readingText(print, false) == "+196.20 c: B min (10A) -3.8 c");
}

TEST_CASE("KeyMath: exact means a remainder below 1e-6 c and no more", "[keys]")
{
    // 8.4: rounding is never hidden. kExactCents absorbs only the round-trip noise of typed and snapped values (about
    // 1e-14 c); a remainder of 3e-6 c or more is not exact, though it shows as 0.0 c, and the advice to land stays.
    // Totals just outside and just inside the threshold, on both sides of +1 st from A minor.
    CHECK(keys::kExactCents == 1e-6);

    struct Case
    {
        double total;      // cents
        bool exact;
        const char* text;  // the readout of 9.1
    };
    const Case cases[] = {
        {100.0004, false, "Bb min (3A) +0.0 c"},    {99.9996, false, "Bb min (3A) -0.0 c"},
        {100.000003, false, "Bb min (3A) +0.0 c"},  {99.999997, false, "Bb min (3A) -0.0 c"},
        {100.0000003, true, "Bb min (3A) exactly"}, {99.9999997, true, "Bb min (3A) exactly"},
        {100.0000001, true, "Bb min (3A) exactly"}, {99.9999999, true, "Bb min (3A) exactly"},
    };
    for (const Case& c : cases)
    {
        CAPTURE(c.total);
        const keys::KeyReading reading = keys::readKey(kAMinor, units::ratioFromCents(c.total));
        CHECK(reading.semitones == 1);
        CHECK(reading.key == Key{10, Mode::Minor});
        CHECK(reading.exact() == c.exact);
        CHECK(keys::readingText(reading, false) == c.text);

        // The Deck at that speed: FL at the original tempo (SOURCE 140), and FL at the new tempo (both at 128).
        const keys::SpeedSetting original{keys::Setting::DeckOriginalTempo, c.total, 140.0, 140.0, 0.0};
        CHECK(keys::landingAdvice(original, kAMinor) == (c.exact ? "" : "exact +1 st at RESULT 148.325"));
        const keys::SpeedSetting atNewTempo{keys::Setting::DeckNewTempo, c.total, 128.0, 128.0, 0.0};
        CHECK(keys::keepTempoAdvice(atNewTempo).empty() == c.exact);
    }
}

TEST_CASE("KeyMath: the source tuning offset moves the reading", "[keys]")
{
    // A source at A4 = 437.2 Hz, varispeeded by 440 / 437.2, lands exactly in tune.
    const double d0 = units::tuningCentsFromA4Hz(437.2);
    CHECK(decimalText(d0, 2) == "-11.05");
    const keys::KeyReading inTune = keys::readKey(kAMinor, units::ratioFromHzPair(437.2, 440.0), d0);
    CHECK(inTune.exact());
    CHECK(inTune.key == kAMinor);
    CHECK(closeTo(inTune.a4EquivalentHz, 440.0));
    CHECK(keys::readingText(inTune, false) == "A min (8A) exactly");

    // d0 = +30 c at unity: the same key, 30 c sharp.
    const keys::KeyReading sharp = keys::readKey(kAMinor, 1.0, 30.0);
    CHECK(sharp.key == kAMinor);
    CHECK(sharp.semitones == 0);
    CHECK(closeTo(sharp.residualCents, 30.0));
    CHECK(keys::a4Text(sharp.a4EquivalentHz) == "A4 = 447.7");
    CHECK(closeTo(keys::totalCentsFor(units::ratioFromCents(100.0), 30.0), 130.0));
}

TEST_CASE("KeyMath: a ratio that is not a speed reads as nothing", "[keys]")
{
    // A ratio of 0 (a BPM of 0 before one is declared) has no key and no landing; the text says so plainly.
    const keys::KeyReading none = keys::readKey(kAMinor, 0.0);
    CHECK(keys::readingText(none, false) == "-");
    CHECK(keys::readingText(none, true) == "-");
    CHECK(keys::readingText(keys::readKey(kAMinor, std::numeric_limits<double>::quiet_NaN()), false) == "-");

    const keys::SpeedSetting noProjectTempo{keys::Setting::DeckNewTempo, 0.0, 0.0, 128.0, 0.0};
    CHECK(keys::landingAdvice(noProjectTempo, kGMinor).empty());
    CHECK(keys::keepTempoAdvice(noProjectTempo).empty());
    const keys::SpeedSetting noSource{keys::Setting::HostTempoLock, 0.0, 140.0, 0.0, 0.0};
    CHECK(keys::landingAdvice(noSource, kAMinor).empty());
}

TEST_CASE("KeyMath: the 37/33 c hysteresis of the two-neighbour readout", "[keys]")
{
    CHECK(keys::kBothNeighboursAboveCents == 37.0);
    CHECK(keys::kOneKeyBelowCents == 33.0);

    CHECK_FALSE(keys::showBothNeighbours(36.99, false));
    CHECK_FALSE(keys::showBothNeighbours(37.0, false));  // "beyond 37 cents"
    CHECK(keys::showBothNeighbours(37.01, false));
    CHECK(keys::showBothNeighbours(-37.01, false));
    CHECK(keys::showBothNeighbours(-50.0, false));
    CHECK(keys::showBothNeighbours(49.99, false));
    CHECK_FALSE(keys::showBothNeighbours(35.0, false));
    CHECK(keys::showBothNeighbours(35.0, true));
    CHECK(keys::showBothNeighbours(33.0, true));  // "below 33 cents"
    CHECK(keys::showBothNeighbours(-33.0, true));
    CHECK_FALSE(keys::showBothNeighbours(32.99, true));
    CHECK_FALSE(keys::showBothNeighbours(-32.99, true));
    CHECK_FALSE(keys::showBothNeighbours(0.0, true));

    // A fader riding the old 35 c line: the readout changes twice, once each way, not on every wobble.
    const double ride[] = {30.0, 34.0, 36.0, 35.0, 37.5, 36.0, 34.0, 36.0, 34.0, 33.5, 32.5, 34.0, 36.0, 34.0, 36.9, 30.0};
    bool both = false;
    int changes = 0;
    for (const double residual : ride)
    {
        const bool next = keys::showBothNeighbours(residual, both);
        changes += next != both ? 1 : 0;
        both = next;
    }
    CHECK(changes == 2);
    CHECK_FALSE(both);
}

TEST_CASE("KeyMath: SEMITONE and KEY snap land exactly (8.5)", "[keys]")
{
    // SEMITONE: the total becomes the nearest whole number of semitones; the tuning offset plays no part.
    CHECK(closeTo(units::semitonesFromRatio(keys::semitoneSnapRatio(units::ratioFromBpmPair(140.0, 150.0))), 1.0));
    CHECK(closeTo(units::semitonesFromRatio(keys::semitoneSnapRatio(units::ratioFromBpmPair(128.0, 124.0))), -1.0));
    CHECK(closeTo(units::semitonesFromRatio(keys::semitoneSnapRatio(units::ratioFromBpmPair(125.0, 140.0))), 2.0));
    CHECK(keys::semitoneSnapRatio(1.0) == 1.0);

    // KEY: r = 2^((100 n - d0) / 1200) with n the nearest semitone of d0 + 1200 * log2(r).
    struct Case
    {
        double d0;
        double r;
        double snappedCents;
    };
    const Case cases[] = {
        {30.0, 1.0, -30.0},
        {-20.0, 15.0 / 14.0, 120.0},
        {0.0, 124.0 / 128.0, -100.0},
        {45.04, 1.0, -45.04},
        {0.0, 28.0 / 25.0, 200.0},
    };
    for (const Case& c : cases)
    {
        CAPTURE(c.d0, c.r);
        const double snapped = keys::keySnapRatio(c.r, c.d0);
        CHECK(std::abs(units::centsFromRatio(snapped) - c.snappedCents) < 1e-9);
        CHECK(keys::readKey(kAMinor, snapped, c.d0).exact());
    }
    CHECK(closeTo(keys::landingRatio(2), std::exp2(2.0 / 12.0)));
    CHECK(closeTo(keys::landingRatio(-1, 30.0), std::exp2(-130.0 / 1200.0)));

    // Any ratio and tuning: the snap is exact and moves the total by at most 50 c.
    std::mt19937_64 rng(0x5AA9u);
    std::uniform_real_distribution<double> octaves(-2.0, 2.0);
    std::uniform_real_distribution<double> tuning(-50.0, 50.0);
    int misses = 0;
    for (int k = 0; k < 20000; ++k)
    {
        const double r = std::exp2(octaves(rng));
        const double d0 = tuning(rng);
        const double keySnapped = keys::keySnapRatio(r, d0);
        const double semitoneSnapped = keys::semitoneSnapRatio(r);
        const bool ok = keys::readKey(kAMinor, keySnapped, d0).exact() &&
                        std::abs(units::centsFromRatio(keySnapped) - units::centsFromRatio(r)) <= 50.0 + 1e-9 &&
                        keys::readKey(kAMinor, semitoneSnapped).exact() &&
                        std::abs(units::centsFromRatio(semitoneSnapped) - units::centsFromRatio(r)) <= 50.0 + 1e-9;
        if (! ok && ++misses <= 3)
        {
            CAPTURE(r, d0, keySnapped, semitoneSnapped);
            FAIL_CHECK("a snap missed");
        }
    }
    CHECK(misses == 0);
}

TEST_CASE("KeyMath: the next landing above and below moves a whole step from a landing (8.5 steps)", "[keys]")
{
    const auto near = [](double got, double want) { return std::abs(got - want) < 1e-9; };
    const double t = units::centsFromRatio(150.0 / 140.0);  // +119.44 c: RESULT 150 at SOURCE 140

    // d0 = 0: the whole semitones of the total (SEMITONE's grid). Off the grid, the first step lands on it; on it, a
    // step moves a whole semitone.
    CHECK(keys::nextLandingCents(t, 0.0, +1) == 200.0);
    CHECK(keys::nextLandingCents(t, 0.0, -1) == 100.0);
    CHECK(keys::nextLandingCents(200.0, 0.0, +1) == 300.0);
    CHECK(keys::nextLandingCents(200.0, 0.0, -1) == 100.0);
    CHECK(keys::nextLandingCents(100.0, 0.0, -1) == 0.0);
    CHECK(keys::nextLandingCents(0.0, 0.0, -1) == -100.0);
    CHECK(keys::nextLandingCents(-2300.0, 0.0, -1) == -2400.0);
    // Within 1e-6 c of a landing is on it (a typed "+1 st" is 100.00000000000001 c); 0.01 c away is not.
    CHECK(keys::nextLandingCents(199.9999999, 0.0, +1) == 300.0);
    CHECK(keys::nextLandingCents(200.0000001, 0.0, -1) == 100.0);
    CHECK(keys::nextLandingCents(units::centsFromRatio(units::ratioFromSemitones(1.0)), 0.0, +1) == 200.0);
    CHECK(keys::nextLandingCents(199.99, 0.0, +1) == 200.0);
    CHECK(keys::nextLandingCents(200.01, 0.0, -1) == 200.0);

    // d0 = +7.85 c (A4 = 442): the landings 100 n - 7.85, each exactly in tune.
    CHECK(near(keys::nextLandingCents(t, 7.85, +1), 192.15));
    CHECK(near(keys::nextLandingCents(t, 7.85, -1), 92.15));
    CHECK(near(keys::nextLandingCents(92.15, 7.85, +1), 192.15));
    CHECK(near(keys::nextLandingCents(92.15, 7.85, -1), -7.85));
    CHECK(near(keys::nextLandingCents(199.99, 7.85, +1), 292.15));
    CHECK(near(keys::nextLandingCents(-2300.0, 7.85, -1), -2307.85));
    CHECK(near(keys::nextLandingCents(-2307.85, 7.85, -1), -2407.85));
    CHECK(keys::readKey(kAMinor, units::ratioFromCents(keys::nextLandingCents(t, 7.85, +1)), 7.85).exact());
    CHECK(keys::readKey(kAMinor, units::ratioFromCents(keys::nextLandingCents(t, 7.85, -1)), 7.85).exact());

    // d0 = -20 c: the first step from a total near a landing is short (0.56 c here), and lands on it.
    CHECK(near(keys::nextLandingCents(t, -20.0, +1), 120.0));
    CHECK(near(keys::nextLandingCents(t, -20.0, -1), 20.0));
    CHECK(near(keys::nextLandingCents(0.0, -20.0, +1), 20.0));
    CHECK(near(keys::nextLandingCents(0.0, -20.0, -1), -80.0));

    // Nothing for a total that is not finite, or no direction.
    CHECK(std::isnan(keys::nextLandingCents(std::numeric_limits<double>::quiet_NaN(), 0.0, +1)));
    CHECK(std::isnan(keys::nextLandingCents(std::numeric_limits<double>::infinity(), 0.0, -1)));
    CHECK(std::isnan(keys::nextLandingCents(t, 0.0, 0)));

    // Any total and tuning: the step lands exactly on a landing, beyond the total in its direction, and passes none.
    std::mt19937_64 rng(0x57E9u);
    std::uniform_real_distribution<double> totals(-2400.0, 2400.0);
    std::uniform_real_distribution<double> tuning(-50.0, 50.0);
    int misses = 0;
    for (int k = 0; k < 20000; ++k)
    {
        const double total = totals(rng);
        const double d0 = tuning(rng);
        for (const int direction : {-1, 1})
        {
            const double landing = keys::nextLandingCents(total, d0, direction);
            const double moved = (landing - total) * direction;
            const bool ok = keys::readKey(kAMinor, units::ratioFromCents(landing), d0).exact() && moved > 0.0 &&
                            moved <= 100.0 + 1e-6;
            if (! ok && ++misses <= 3)
            {
                CAPTURE(total, d0, direction, landing);
                FAIL_CHECK("a step missed");
            }
        }
    }
    CHECK(misses == 0);
}

TEST_CASE("KeyMath: the landing advice of 9.1 for each setting", "[keys]")
{
    using keys::Setting;
    using keys::SpeedSetting;

    // Host, TEMPO lock, SOURCE 125 and HOST 140 at offset 0 (the 8.6 window).
    const SpeedSetting host{Setting::HostTempoLock, 0.0, 140.0, 125.0, 0.0};
    CHECK(closeTo(keys::totalRatio(host), 1.12));
    CHECK(keys::landingAdvice(host, kAMinor) == "exact +2 st at SOURCE 124.726");
    CHECK(units::formatBpm(keys::landingValue(host, 2)) == "124.726");

    // Deck, FL at the original tempo: SOURCE 128, RESULT 124.
    const SpeedSetting deck{Setting::DeckOriginalTempo, units::speedForResultBpm(124.0, 128.0), 140.0, 128.0, 0.0};
    CHECK(closeTo(keys::totalRatio(deck), 124.0 / 128.0));
    CHECK(keys::landingAdvice(deck, kGMinor) == "exact -1 st at RESULT 120.816");
    CHECK(keys::landingAdvice(deck, std::nullopt) == "exact -1 st at RESULT 120.816");

    // Deck, FL at the new tempo: ORIGINAL 128, the project at 124, speed 0, from G minor.
    const SpeedSetting deckNew{Setting::DeckNewTempo, 0.0, 124.0, 128.0, 0.0};
    CHECK(closeTo(keys::totalRatio(deckNew), 124.0 / 128.0));
    CHECK(keys::landingAdvice(deckNew, kGMinor) == "F# min exactly with the project at 120.816; G min at 128.000");
    CHECK(keys::landingAdvice(deckNew, std::nullopt) == "-1 st exactly with the project at 120.816; 0 st at 128.000");
    CHECK(keys::keepTempoAdvice(deckNew) ==
          "keep 124.000: shift the vocal -45.04 c (no longer pure varispeed), or retune the beat +45.04 c (the Hosts' "
          "offset)");

    // With a tuning offset, a speed and the FIXED lock.
    const SpeedSetting hostTuned{Setting::HostTempoLock, 0.0, 140.0, 125.0, 30.0};
    CHECK(keys::landingAdvice(hostTuned, kAMinor) == "exact +2 st at SOURCE 126.906");
    const SpeedSetting deckTuned{Setting::DeckOriginalTempo, units::speedForResultBpm(150.0, 140.0), 140.0, 140.0, -20.0};
    CHECK(keys::landingAdvice(deckTuned, kAMinor) == "exact +1 st at RESULT 150.048");
    const SpeedSetting deckNewSpeed{Setting::DeckNewTempo, 20.0, 124.0, 128.0, 0.0};
    CHECK(keys::landingAdvice(deckNewSpeed, kGMinor) == "G min exactly with the project at 126.530; F# min at 119.428");
    CHECK(keys::keepTempoAdvice(deckNewSpeed) ==
          "keep 124.000: shift the vocal +34.96 c (no longer pure varispeed), or retune the beat -34.96 c (the Hosts' "
          "offset)");
    const SpeedSetting hostFixed{Setting::HostFixed, 130.0, 140.0, 125.0, -12.0};
    CHECK(closeTo(keys::totalRatio(hostFixed), units::ratioFromCents(130.0)));
    CHECK(keys::landingAdvice(hostFixed, kAMinor) == "exact +1 st at offset +112.00 c");
    CHECK(closeTo(keys::landingValue(hostFixed, 1), 112.0));

    // Landing values put the total exactly on the key.
    for (const SpeedSetting& s : {host, deck, deckNew, hostTuned, deckTuned, deckNewSpeed, hostFixed})
    {
        for (int n = -3; n <= 3; ++n)
        {
            SpeedSetting landed = s;
            const double value = keys::landingValue(s, n);
            switch (s.setting)
            {
            case Setting::HostTempoLock: landed.declaredBpm = value; break;
            case Setting::HostFixed: landed.cents = value; break;
            case Setting::DeckOriginalTempo: landed.cents = units::speedForResultBpm(value, s.declaredBpm); break;
            case Setting::DeckNewTempo: landed.hostBpm = value; break;
            }
            CAPTURE(static_cast<int>(s.setting), n, value);
            const keys::KeyReading reading = keys::readKey(kAMinor, keys::totalRatio(landed), s.tuningCents);
            CHECK(reading.exact());
            CHECK(reading.semitones == n);
        }
    }

    // Nothing to advise once a reading is exact, and "keep" belongs to the new-tempo Deck only.
    const SpeedSetting exactDeck{Setting::DeckOriginalTempo, units::centsFromRatio(units::ratioFromSemitones(1.0)), 140.0,
                                 140.0, 0.0};
    CHECK(keys::landingAdvice(exactDeck, kAMinor).empty());
    const SpeedSetting exactNew{Setting::DeckNewTempo, 0.0, 128.0, 128.0, 0.0};
    CHECK(keys::landingAdvice(exactNew, kGMinor).empty());
    CHECK(keys::keepTempoAdvice(exactNew).empty());
    CHECK(keys::keepTempoAdvice(host).empty());
    CHECK(keys::keepTempoAdvice(deck).empty());
}

TEST_CASE("KeyMath: key names and typed keys (9.2)", "[keys]")
{
    const char* names[] = {"C", "Db", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B"};
    for (int pc = 0; pc < 12; ++pc)
        CHECK(keys::pitchClassName(pc) == names[pc]);
    CHECK(keys::pitchClassName(12) == "C");
    CHECK(keys::pitchClassName(-1) == "B");
    CHECK(keys::keyName(Key{10, Mode::Minor}) == "Bb min");
    CHECK(keys::keyName(Key{0, Mode::Major}) == "C maj");
    CHECK(keys::keyText(Key{10, Mode::Minor}) == "Bb min (3A)");
    CHECK(keys::keyText(Key{10, Mode::Minor}, keys::Notation::CamelotFirst) == "3A (Bb min)");
    CHECK(keys::keyText(Key{4, Mode::Major}) == "E maj (12B)");

    struct Typed
    {
        std::string_view text;
        Key key;
    };
    const Typed typed[] = {
        {"A min", {9, Mode::Minor}},   {"Am", {9, Mode::Minor}},        {"a minor", {9, Mode::Minor}},
        {"A MINOR", {9, Mode::Minor}}, {"  Am  ", {9, Mode::Minor}},    {"A", {9, Mode::Major}},
        {"A maj", {9, Mode::Major}},   {"A major", {9, Mode::Major}},   {"Bb", {10, Mode::Major}},
        {"bbm", {10, Mode::Minor}},    {"A#m", {10, Mode::Minor}},      {"F#m", {6, Mode::Minor}},
        {"Gb min", {6, Mode::Minor}},  {"C#", {1, Mode::Major}},        {"Db m", {1, Mode::Minor}},
        {"E#", {5, Mode::Major}},      {"Cb", {11, Mode::Major}},       {"B#m", {0, Mode::Minor}},
        {"Ebmin", {3, Mode::Minor}},   {"8A", {9, Mode::Minor}},        {"8a", {9, Mode::Minor}},
        {"12B", {4, Mode::Major}},     {"1A", {8, Mode::Minor}},        {"3 A", {10, Mode::Minor}},
        {" 10A ", {11, Mode::Minor}},  {"B\xE2\x99\xADm", {10, Mode::Minor}},  // B, U+266D flat, m
        {"F\xE2\x99\xAF", {6, Mode::Major}},                                     // F, U+266F sharp
    };
    for (const Typed& t : typed)
    {
        CAPTURE(t.text);
        CHECK(keys::parseKey(t.text) == std::optional<Key>(t.key));
    }

    const std::string_view rejected[] = {"", " ", "H", "13A", "0A", "8C", "A mi", "A minorx", "#", "Am7", "A b", "8", "A##", "m"};
    for (const std::string_view text : rejected)
    {
        CAPTURE(text);
        CHECK_FALSE(keys::parseKey(text).has_value());
    }

    // Every key survives its own name and its own code.
    for (const Key& key : allKeys())
    {
        CAPTURE(key);
        CHECK(keys::parseKey(keys::keyName(key)) == std::optional<Key>(key));
        CHECK(keys::parseKey(keys::camelotText(keys::camelotOf(key))) == std::optional<Key>(key));
    }
}
