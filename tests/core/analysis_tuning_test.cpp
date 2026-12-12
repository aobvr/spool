// DESIGN 9.4 (T3.06): the tuning offset, batch form. The circular mean on hand-made peaks, the mapping into
// [-50, +50), a confidence that does not depend on the level, the gate (confidence 0.5, beyond 10 c), and PLAN
// T3.06's check: the offset recovered within 1.5 c on synthetic tones at 0, +19 and +45 c, at 44.1, 48 and 96 kHz,
// from steady pure-sine triads and from chord progressions with harmonics.

#include "spool_core/Analysis.h"

#include "analysis_test_support.h"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <format>
#include <numbers>
#include <vector>

namespace
{
    namespace an = spool::analysis;
    namespace keys = spool::keys;
    namespace ta = spool::test::analysis;

    // Peaks at `cents` from the 12-TET grid of A4 = 440 on several notes, each with magnitude `level`.
    std::vector<an::Peak> peaksAt(double cents, double level = 1.0)
    {
        std::vector<an::Peak> peaks;
        for (const int midi : {45, 52, 57, 60, 64, 69, 76})
            peaks.push_back({ta::midiHz(midi, cents), level});
        return peaks;
    }

    // The signed distance between two offsets on the 100-cent circle.
    double circularError(double estimate, double truth)
    {
        double e = std::fmod(estimate - truth + 50.0, 100.0);
        if (e < 0.0)
            e += 100.0;
        return e - 50.0;
    }
}

TEST_CASE("analysis: tuning from peaks is their circular mean (9.4)", "[analysis]")
{
    for (const double cents : {0.0, 19.0, -19.0, 45.0, -45.0, 49.9, -49.9, 7.3})
    {
        INFO(cents);
        const an::Tuning t = an::estimateTuning(peaksAt(cents));
        CHECK(std::abs(t.cents - cents) < 1e-9);
        CHECK(std::abs(t.confidence - 1.0) < 1e-12);
    }

    // Two equal peaks at +10 and +30 c: the mean is +20 c and the resultant length cos(0.2 pi).
    const an::Peak two[] = {{ta::midiHz(69, 10.0), 1.0}, {ta::midiHz(64, 30.0), 1.0}};
    const an::Tuning t = an::estimateTuning(two);
    CHECK(std::abs(t.cents - 20.0) < 1e-9);
    CHECK(std::abs(t.confidence - std::cos(0.2 * std::numbers::pi)) < 1e-12);

    // Magnitude-weighted: three times as much at +30 c pulls the mean towards it.
    const an::Peak weighted[] = {{ta::midiHz(69, 10.0), 1.0}, {ta::midiHz(64, 30.0), 3.0}};
    const double expected = 100.0 / (2.0 * std::numbers::pi)
                          * std::atan2(std::sin(0.2 * std::numbers::pi) + 3.0 * std::sin(0.6 * std::numbers::pi),
                                       std::cos(0.2 * std::numbers::pi) + 3.0 * std::cos(0.6 * std::numbers::pi));
    CHECK(std::abs(an::estimateTuning(weighted).cents - expected) < 1e-9);

    // The accumulator gives the same as the function, peak by peak or all at once.
    an::TuningAccumulator byPeak;
    for (const auto& p : peaksAt(-19.0, 0.25))
        byPeak.add(p);
    an::TuningAccumulator atOnce;
    atOnce.add(peaksAt(-19.0, 0.25));
    CHECK(std::abs(byPeak.tuning().cents + 19.0) < 1e-9);
    CHECK(byPeak.tuning().cents == atOnce.tuning().cents);
    CHECK(std::abs(byPeak.weight() - 7 * 0.25) < 1e-12);
}

TEST_CASE("analysis: tuning offsets lie from -50 to below +50 so +50 c reads -50", "[analysis]")
{
    // +50 and -50 c are the same point on the circle: within rounding (1e-9 c) it reads -50, never +50.
    CHECK(std::abs(an::estimateTuning(peaksAt(50.0)).cents + 50.0) < 1e-6);
    CHECK(std::abs(an::estimateTuning(peaksAt(-50.0)).cents + 50.0) < 1e-6);
    for (const double cents : {-50.0, -49.999, 0.0, 49.999, 50.0})
    {
        INFO(cents);
        const double c = an::estimateTuning(peaksAt(cents)).cents;
        CHECK(c >= -50.0);
        CHECK(c < 50.0);
    }
}

TEST_CASE("analysis: tuning and its confidence do not depend on the level", "[analysis]")
{
    std::vector<an::Peak> mixed = peaksAt(15.0, 1.0);
    for (const auto& p : peaksAt(-30.0, 0.4))
        mixed.push_back(p);
    const an::Tuning full = an::estimateTuning(mixed);
    for (auto& p : mixed)
        p.magnitude *= 0.1;  // -20 dB
    const an::Tuning quiet = an::estimateTuning(mixed);
    CHECK(std::abs(full.cents - quiet.cents) < 1e-9);
    CHECK(std::abs(full.confidence - quiet.confidence) < 1e-12);
    CHECK(full.confidence > 0.3);
    CHECK(full.confidence < 0.9);
}

TEST_CASE("analysis: the tuning is applied only when confident and beyond 10 c (9.4)", "[analysis]")
{
    CHECK_FALSE(an::estimateTuning(peaksAt(0.0)).applied);
    CHECK_FALSE(an::estimateTuning(peaksAt(10.0)).applied);
    CHECK_FALSE(an::estimateTuning(peaksAt(-10.0)).applied);
    CHECK(an::estimateTuning(peaksAt(10.5)).applied);
    CHECK(an::estimateTuning(peaksAt(-10.5)).applied);
    CHECK(an::estimateTuning(peaksAt(19.0)).appliedCents() == an::estimateTuning(peaksAt(19.0)).cents);
    CHECK(an::estimateTuning(peaksAt(5.0)).appliedCents() == 0.0);

    // The confidence threshold: two equal groups d cents apart have |z| = cos(pi d / 100) and their mean between
    // them. 33 c apart (+30 and -3): |z| = 0.509, mean +13.5 c, applied. 34 c apart (+30 and -4): |z| = 0.482,
    // mean +13 c, not applied although beyond 10 c.
    auto twoGroups = [](double a, double b) {
        std::vector<an::Peak> peaks = peaksAt(a);
        for (const auto& p : peaksAt(b))
            peaks.push_back(p);
        return an::estimateTuning(peaks);
    };
    const an::Tuning above = twoGroups(30.0, -3.0);
    CHECK(std::abs(above.confidence - std::cos(0.33 * std::numbers::pi)) < 1e-9);
    CHECK(std::abs(above.cents - 13.5) < 1e-9);
    CHECK(above.applied);
    const an::Tuning below = twoGroups(30.0, -4.0);
    CHECK(std::abs(below.confidence - std::cos(0.34 * std::numbers::pi)) < 1e-9);
    CHECK(std::abs(below.cents - 13.0) < 1e-9);
    CHECK_FALSE(below.applied);
    CHECK(below.appliedCents() == 0.0);

    // Nothing at all: 0 c, no confidence.
    const an::Tuning none = an::estimateTuning({});
    CHECK(none.cents == 0.0);
    CHECK(none.confidence == 0.0);
    CHECK_FALSE(none.applied);
}

TEST_CASE("analysis: tuning recovered within 1.5 c on synthetic tones at 0 and +19 and +45 c (PLAN T3.06)", "[analysis]")
{
    const keys::Key aMinor{9, keys::Mode::Minor};
    const keys::Key eMajor{4, keys::Mode::Major};
    for (const double fs : {44100.0, 48000.0, 96000.0})
        for (const double cents : {0.0, 19.0, 45.0, -19.0, -45.0})
        {
            // Steady pure-sine triads with the root an octave below.
            for (const keys::Key key : {aMinor, eMajor})
            {
                const auto x = ta::steadyTriad(fs, key, cents, 6.0);
                const an::KeyResult r = an::analyseKey(x, fs);
                INFO(std::format("{} Hz, {} c, steady {}: estimate {:+.3f} c, confidence {:.3f}", fs, cents,
                                 keys::keyName(key), r.tuning.cents, r.tuning.confidence));
                CHECK(std::abs(circularError(r.tuning.cents, cents)) < 1.5);
                CHECK(r.tuning.confidence >= an::kTuningMinConfidence);
                CHECK(r.tuning.applied == (std::abs(cents) > an::kTuningMinCents));
            }

            // A chord progression with six harmonics per note: the 3rd, 5th and 6th harmonics sit off the
            // 12-TET grid (+2, -14, +2 c), which pulls the estimate by about -0.7 c, as in the research.
            ta::ProgressionOptions o;
            o.cents = cents;
            o.harmonics = 6;
            o.seed = 11;
            const auto x = ta::progression(fs, aMinor, o);
            const an::KeyResult r = an::analyseKey(x, fs);
            INFO(std::format("{} Hz, {} c, progression: estimate {:+.3f} c, confidence {:.3f}", fs, cents, r.tuning.cents,
                             r.tuning.confidence));
            CHECK(std::abs(circularError(r.tuning.cents, cents)) < 1.5);
            CHECK(r.tuning.confidence >= an::kTuningMinConfidence);
            CHECK(r.tuning.applied == (std::abs(cents) > an::kTuningMinCents));
            CHECK(r.tuning.appliedCents() == (r.tuning.applied ? r.tuning.cents : 0.0));
        }
}

TEST_CASE("analysis: tuning after varispeed (140 -> 150 BPM reads +19.44 c)", "[analysis]")
{
    // Resampling by 150 / 140 moves every frequency by +119.44 c: the offset is its residual, +19.44 c.
    const double shift = 1200.0 * std::log2(150.0 / 140.0);
    ta::ProgressionOptions o;
    o.cents = shift;
    o.harmonics = 4;
    const auto x = ta::progression(48000.0, keys::Key{9, keys::Mode::Minor}, o);
    const an::KeyResult r = an::analyseKey(x, 48000.0);
    CHECK(std::abs(r.tuning.cents - (shift - 100.0)) < 1.5);
    CHECK(r.tuning.applied);
    // The detected key is the varispeeded one: A minor moved up one semitone.
    CHECK(keys::keyName(r.best.key) == "Bb min");
}
