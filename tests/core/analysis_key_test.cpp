// DESIGN 9.3 steps 5 to 7 (T3.06): chroma, the key profiles and the result. Pearson's r; the profile tables as
// listed in the research; every rotation of every profile found again from its own shape; the chroma with the
// tuning applied; PLAN T3.06's check: the key of synthetic triad progressions found in all 24 keys, with each
// profile, in tune and at +19, +45 and -45 c; the result's validity; pieces of any size; the stereo mixdown; and
// the source key behind varispeeded input.

#include "spool_core/Analysis.h"

#include "analysis_test_support.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <format>
#include <numbers>
#include <numeric>
#include <span>
#include <string>
#include <vector>

namespace
{
    namespace an = spool::analysis;
    namespace keys = spool::keys;
    namespace ta = spool::test::analysis;

    std::vector<keys::Key> allKeys()
    {
        std::vector<keys::Key> all;
        for (const keys::Mode mode : {keys::Mode::Major, keys::Mode::Minor})
            for (int pc = 0; pc < 12; ++pc)
                all.push_back({pc, mode});
        return all;
    }

    std::string describe(const an::KeyResult& r)
    {
        return std::format("{} r={:.4f}, then {} r={:.4f}, margin {:.4f}, tuning {:+.2f} c ({:.2f}{}), {} frames",
                           keys::keyName(r.best.key), r.best.correlation, keys::keyName(r.second.key), r.second.correlation,
                           r.margin, r.tuning.cents, r.tuning.confidence, r.tuning.applied ? ", applied" : "", r.frames);
    }

    an::Chroma rotatedProfile(an::Profile profile, keys::Key key)
    {
        const auto& v = an::profileValues(profile);
        const auto& p = key.mode == keys::Mode::Major ? v.major : v.minor;
        an::Chroma c{};
        for (int pc = 0; pc < 12; ++pc)
            c[static_cast<std::size_t>(pc)] = p[static_cast<std::size_t>((pc - key.pitchClass + 12) % 12)];
        return c;
    }
}

TEST_CASE("analysis: Pearson's r", "[analysis]")
{
    const double a[] = {1.0, 2.0, 3.0, 4.0};
    const double b[] = {2.0, 4.0, 6.0, 8.0};
    const double c[] = {-1.0, -2.0, -3.0, -4.0};
    const double flat[] = {5.0, 5.0, 5.0, 5.0};
    const double d[] = {1.0, 3.0, 2.0, 4.0};
    CHECK(std::abs(an::pearson(a, b) - 1.0) < 1e-15);
    CHECK(std::abs(an::pearson(a, c) + 1.0) < 1e-15);
    CHECK(an::pearson(a, flat) == 0.0);
    CHECK(an::pearson(std::span<const double>(a, 3), b) == 0.0);
    CHECK(std::abs(an::pearson(a, d) - 0.8) < 1e-15);
}

TEST_CASE("analysis: the key profiles are the research's tables (9.3 step 6)", "[analysis]")
{
    CHECK(an::kDefaultProfile == an::Profile::Edma);
    const auto& edma = an::profileValues(an::Profile::Edma);
    CHECK(edma.major == std::array<double, 12>{1.00, 0.29, 0.50, 0.40, 0.60, 0.56, 0.32, 0.80, 0.31, 0.45, 0.42, 0.39});
    CHECK(edma.minor == std::array<double, 12>{1.00, 0.31, 0.44, 0.58, 0.33, 0.49, 0.29, 0.78, 0.43, 0.29, 0.53, 0.32});
    const auto& bgate = an::profileValues(an::Profile::Bgate);
    CHECK(bgate.major == std::array<double, 12>{1.00, 0.0, 0.42, 0.0, 0.53, 0.37, 0.0, 0.77, 0.0, 0.38, 0.21, 0.30});
    CHECK(bgate.minor == std::array<double, 12>{1.00, 0.0, 0.36, 0.39, 0.0, 0.38, 0.0, 0.74, 0.27, 0.0, 0.42, 0.23});
    const auto& kk = an::profileValues(an::Profile::KrumhanslKessler);
    CHECK(kk.major == std::array<double, 12>{6.35, 2.23, 3.48, 2.33, 4.38, 4.09, 2.52, 5.19, 2.39, 3.66, 2.29, 2.88});
    CHECK(kk.minor == std::array<double, 12>{6.33, 2.68, 3.52, 5.38, 2.60, 3.53, 2.54, 4.75, 3.98, 2.69, 3.34, 3.17});
    CHECK(an::profileName(an::Profile::Edma) == "EDMA");
    CHECK(an::profileName(an::Profile::Bgate) == "bgate");
    CHECK(an::profileName(an::Profile::KrumhanslKessler) == "Krumhansl");
}

TEST_CASE("analysis: each profile's own rotation scores its key first with r = 1", "[analysis]")
{
    for (const an::Profile profile : an::kProfiles)
        for (const keys::Key key : allKeys())
        {
            INFO(std::format("{} {}", an::profileName(profile), keys::keyName(key)));
            const auto scores = an::scoreKeys(rotatedProfile(profile, key), profile);
            CHECK(scores[0].key == key);
            CHECK(std::abs(scores[0].correlation - 1.0) < 1e-12);
            CHECK(scores[1].correlation < scores[0].correlation);
            for (std::size_t i = 1; i < scores.size(); ++i)
                CHECK(scores[i].correlation <= scores[i - 1].correlation);
        }
}

TEST_CASE("analysis: chroma puts each peak in its pitch class with a cos^2 weight (9.3 step 5)", "[analysis]")
{
    // A on the grid: all its weight in class 9. A quarter-tone up: cos^2(pi / 4) = 0.5 of it, still in class 9
    // below +50 c; at +60 c it belongs to Bb with cos^2(0.4 pi).
    const an::Peak onA[] = {{440.0, 2.0}};
    an::Chroma c = an::chromaOf(onA, 0.0);
    CHECK(c[9] == 2.0);
    CHECK(std::accumulate(c.begin(), c.end(), 0.0) == 2.0);

    const an::Peak quarter[] = {{ta::midiHz(69, 25.0), 1.0}};
    c = an::chromaOf(quarter, 0.0);
    CHECK(std::abs(c[9] - 0.5) < 1e-12);

    const an::Peak sixty[] = {{ta::midiHz(69, 60.0), 1.0}};
    c = an::chromaOf(sixty, 0.0);
    CHECK(c[9] == 0.0);
    CHECK(std::abs(c[10] - std::pow(std::cos(0.4 * std::numbers::pi), 2)) < 1e-12);

    // The reference moves the grid: at a reference of +60 c the same peak is a clean A.
    c = an::chromaOf(sixty, 60.0);
    CHECK(std::abs(c[9] - 1.0) < 1e-12);

    // Octaves fold together; C is class 0.
    const an::Peak cs[] = {{ta::midiHz(48), 1.0}, {ta::midiHz(60), 1.0}, {ta::midiHz(84), 1.0}};
    c = an::chromaOf(cs, 0.0);
    CHECK(std::abs(c[0] - 3.0) < 1e-12);

    // The whole-file histogram gives the same chroma within its 0.05 c binning.
    an::PitchHistogram histogram;
    std::vector<an::Peak> many;
    ta::Random random{3};
    for (int i = 0; i < 500; ++i)
        many.push_back({ta::midiHz(40.0 + 50.0 * random.next()), 0.1 + random.next()});
    for (const auto& p : many)
        histogram.add(p);
    for (const double reference : {0.0, 19.0, -45.0})
    {
        const an::Chroma direct = an::chromaOf(many, reference);
        const an::Chroma binned = histogram.chroma(reference);
        for (std::size_t pc = 0; pc < 12; ++pc)
            CHECK(std::abs(direct[pc] - binned[pc]) < 2e-3 * std::max(1.0, direct[pc]));
    }
    double total = 0.0;
    for (const auto& p : many)
        total += p.magnitude;
    CHECK(std::abs(histogram.total() - total) < 1e-9);
    histogram.clear();
    CHECK(histogram.total() == 0.0);
    CHECK(histogram.chroma(0.0) == an::Chroma{});
}

TEST_CASE("analysis: keys found in all 24 keys on synthetic triad progressions (PLAN T3.06)", "[analysis]")
{
    // I - IV - V - I and i - iv - V - i with a bass line, four harmonics per note, in tune and detuned; every
    // profile must name the key, with a margin over the runner-up.
    for (const double cents : {0.0, 19.0, 45.0, -45.0})
        for (const keys::Key key : allKeys())
        {
            ta::ProgressionOptions o;
            o.cents = cents;
            o.harmonics = 4;
            o.seed = static_cast<std::uint64_t>(100 + 2 * key.pitchClass + (key.mode == keys::Mode::Minor ? 1 : 0));
            const auto x = ta::progression(48000.0, key, o);
            an::KeyAnalyzer analyzer(48000.0);
            analyzer.push(x);
            for (const an::Profile profile : an::kProfiles)
            {
                const an::KeyResult r = analyzer.resultFor(profile);
                INFO(std::format("{} c, {} with {}: {}", cents, keys::keyName(key), an::profileName(profile), describe(r)));
                REQUIRE(r.valid);
                CHECK(r.profile == profile);
                CHECK(r.best.key == key);
                CHECK(r.margin > 0.0);
                CHECK(std::abs(r.margin - (r.best.correlation - r.second.correlation)) < 1e-15);
                CHECK(r.tuning.applied == (cents != 0.0));
            }
            CHECK(analyzer.result().best.key == analyzer.resultFor(an::kDefaultProfile).best.key);
        }
}

TEST_CASE("analysis: the default profile on progressions with six harmonics at 44.1 and 96 kHz", "[analysis]")
{
    for (const double fs : {44100.0, 96000.0})
        for (const double cents : {0.0, 45.0})
            for (const keys::Key key : allKeys())
            {
                ta::ProgressionOptions o;
                o.cents = cents;
                o.harmonics = 6;
                o.seed = static_cast<std::uint64_t>(7 + 2 * key.pitchClass + (key.mode == keys::Mode::Minor ? 1 : 0));
                const an::KeyResult r = an::analyseKey(ta::progression(fs, key, o), fs);
                INFO(std::format("{} Hz, {} c, {}: {}", fs, cents, keys::keyName(key), describe(r)));
                CHECK(r.best.key == key);
                CHECK(r.margin > 0.0);
            }
}

TEST_CASE("analysis: the tuning is applied to the chroma (9.4)", "[analysis]")
{
    // The same progression in tune and 45 c flat: with the estimated reference the chroma is the same within 0.004
    // per bin (it sums to 1). Without the reference every peak would sit near a class edge and the shape would change.
    const keys::Key aMinor{9, keys::Mode::Minor};
    ta::ProgressionOptions o;
    o.harmonics = 4;
    o.seed = 11;
    const an::KeyResult inTune = an::analyseKey(ta::progression(48000.0, aMinor, o), 48000.0);
    for (const double cents : {-45.0, 19.0})
    {
        o.cents = cents;
        const an::KeyResult detuned = an::analyseKey(ta::progression(48000.0, aMinor, o), 48000.0);
        INFO(std::format("{} c: {}", cents, describe(detuned)));
        REQUIRE(detuned.tuning.applied);
        double sum = 0.0;
        for (std::size_t pc = 0; pc < 12; ++pc)
        {
            CHECK(std::abs(detuned.chroma[pc] - inTune.chroma[pc]) < 0.004);
            sum += detuned.chroma[pc];
        }
        CHECK(std::abs(sum - 1.0) < 1e-12);
    }
}

TEST_CASE("analysis: no answer from silence or from less than one frame", "[analysis]")
{
    const an::KeyResult silence = an::analyseKey(std::vector<float>(48000 * 3, 0.0f), 48000.0);
    CHECK_FALSE(silence.valid);
    CHECK(silence.peaks == 0);
    CHECK(silence.frames > 0);
    CHECK(std::abs(silence.seconds - 3.0) < 1e-12);

    ta::ProgressionOptions o;
    const auto x = ta::progression(48000.0, keys::Key{0, keys::Mode::Major}, o);
    const an::KeyResult tooShort = an::analyseKey(std::span<const float>(x).first(8191), 48000.0);
    CHECK_FALSE(tooShort.valid);
    CHECK(tooShort.frames == 0);

    // One whole frame is enough to give an answer.
    const an::KeyResult oneFrame = an::analyseKey(std::span<const float>(x).subspan(24000, 8192), 48000.0);
    CHECK(oneFrame.frames == 1);
    CHECK(oneFrame.valid);
}

TEST_CASE("analysis: pieces of any size give the same result", "[analysis]")
{
    ta::ProgressionOptions o;
    o.cents = 19.0;
    const auto x = ta::progression(44100.0, keys::Key{2, keys::Mode::Minor}, o);
    const an::KeyResult whole = an::analyseKey(x, 44100.0);
    for (const std::size_t piece : {std::size_t{1}, std::size_t{100}, std::size_t{2047}, std::size_t{4096}, std::size_t{65536}})
    {
        INFO(piece);
        an::KeyAnalyzer analyzer(44100.0);
        for (std::size_t at = 0; at < x.size(); at += piece)
            analyzer.push(std::span<const float>(x).subspan(at, std::min(piece, x.size() - at)));
        const an::KeyResult r = analyzer.result();
        CHECK(analyzer.samplesPushed() == static_cast<std::int64_t>(x.size()));
        CHECK(r.frames == whole.frames);
        CHECK(r.peaks == whole.peaks);
        CHECK(r.tuning.cents == whole.tuning.cents);
        CHECK(r.chroma == whole.chroma);
        CHECK(r.best.key == whole.best.key);
    }
    // 2 s per hop of 2048 at 44.1 kHz: frames = floor((N - 8192) / 2048) + 1.
    CHECK(whole.frames == static_cast<std::int64_t>((x.size() - 8192) / 2048 + 1));
}

TEST_CASE("analysis: stereo is mixed to mono first (9.3 step 1)", "[analysis]")
{
    ta::ProgressionOptions o;
    const auto x = ta::progression(48000.0, keys::Key{7, keys::Mode::Major}, o);
    const an::KeyResult mono = an::analyseKey(x, 48000.0);

    an::KeyAnalyzer both(48000.0);
    const float* lr[2] = {x.data(), x.data()};
    both.push(lr, 2, x.size());
    const an::KeyResult r = both.result();
    CHECK(r.chroma == mono.chroma);
    CHECK(r.tuning.cents == mono.tuning.cents);
    CHECK(r.best.key == mono.best.key);

    // A silent (null) right channel halves the level: the same key and tuning, half the magnitudes.
    an::KeyAnalyzer half(48000.0);
    const float* leftOnly[2] = {x.data(), nullptr};
    half.push(leftOnly, 2, x.size());
    const an::KeyResult h = half.result();
    CHECK(h.best.key == mono.best.key);
    CHECK(std::abs(h.tuning.cents - mono.tuning.cents) < 1e-6);
    for (std::size_t pc = 0; pc < 12; ++pc)
        CHECK(std::abs(h.chroma[pc] - mono.chroma[pc]) < 1e-6);

    // The mixdown itself: (l + r) / 2 for two channels, the mean for more, silence for none.
    const float l[] = {1.0f, -0.5f, 0.25f};
    const float r2[] = {0.5f, 0.5f, -0.75f};
    const float c3[] = {0.3f, 0.0f, 3.0f};
    float out[3] = {9.0f, 9.0f, 9.0f};
    const float* two[] = {l, r2};
    an::mixToMono(two, 2, 3, out);
    CHECK(out[0] == 0.75f);
    CHECK(out[1] == 0.0f);
    CHECK(out[2] == -0.25f);
    const float* three[] = {l, r2, c3};
    an::mixToMono(three, 3, 3, out);
    CHECK(out[0] == (1.0f + 0.5f + 0.3f) / 3.0f);
    CHECK(out[2] == (0.25f - 0.75f + 3.0f) / 3.0f);
    an::mixToMono(nullptr, 2, 3, out);
    CHECK(out[0] == 0.0f);
    CHECK(out[2] == 0.0f);
}

TEST_CASE("analysis: the source key behind varispeeded input (9.3)", "[analysis]")
{
    // 8.3: A minor at 440, played 125 -> 140 (+196.20 c), reads B min -3.8 c. Removing the +196.20 c gives A min
    // at 0 c again.
    const double applied = 1200.0 * std::log2(140.0 / 125.0);
    const keys::KeyReading heard = keys::readKey(keys::Key{9, keys::Mode::Minor}, 140.0 / 125.0);
    REQUIRE(keys::keyName(heard.key) == "B min");
    const an::SourceKey source = an::removeVarispeed(heard.key, heard.residualCents, applied);
    CHECK(keys::keyName(source.key) == "A min");
    CHECK(std::abs(source.tuningCents) < 1e-9);

    // 140 -> 150 heard as Bb min +19.44 c; and a source that was itself 10 c sharp comes back 10 c sharp.
    const double up = 1200.0 * std::log2(150.0 / 140.0);
    const an::SourceKey a = an::removeVarispeed(keys::Key{10, keys::Mode::Minor}, up - 100.0, up);
    CHECK(keys::keyName(a.key) == "A min");
    CHECK(std::abs(a.tuningCents) < 1e-9);
    const an::SourceKey sharp = an::removeVarispeed(keys::Key{10, keys::Mode::Minor}, up - 100.0 + 10.0, up);
    CHECK(keys::keyName(sharp.key) == "A min");
    CHECK(std::abs(sharp.tuningCents - 10.0) < 1e-9);

    // The residual stays in [-50, +50): 45 c heard after -55 c applied is a source at +100 c, one semitone up.
    const an::SourceKey over = an::removeVarispeed(keys::Key{9, keys::Mode::Major}, 45.0, -55.0);
    CHECK(keys::keyName(over.key) == "Bb maj");
    CHECK(std::abs(over.tuningCents) < 1e-9);
    // Nothing applied: unchanged.
    const an::SourceKey same = an::removeVarispeed(keys::Key{4, keys::Mode::Minor}, -12.5, 0.0);
    CHECK(keys::keyName(same.key) == "E min");
    CHECK(std::abs(same.tuningCents + 12.5) < 1e-12);
}
