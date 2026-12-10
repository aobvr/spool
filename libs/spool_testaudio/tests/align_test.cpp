// Align.h: sub-sample alignment by cross-correlation with a parabolic peak, refined.

#include "spool_testaudio/Align.h"
#include "spool_testaudio/Signals.h"

#include "TestHelpers.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <vector>

namespace ta = spool::testaudio;
using spool::testaudio::test::add;

namespace
{
    constexpr double kRate = 48000.0;
    constexpr std::size_t kFrames = 65536;

    // Every signal starts kBase samples in, fades in and out over 4096 samples and lasts 50000, so
    // with delays up to +/-1000 samples it is silent at both ends and a delayed copy is a delayed
    // copy all the way to its edges.
    constexpr double kBase = 2000.0;
    const ta::Gate kGate{50000.0, 4096.0, 4096.0};

    std::vector<double> tone(double delay)
    {
        return ta::sine(kFrames, kRate, 440.0, 0.5, 0.3, kBase + delay, kGate);
    }

    // 48 partials from 30 Hz to 18 kHz: broadband, where a three-point parabola is badly biased.
    std::vector<double> broadband(double delay, std::uint64_t seed = 5)
    {
        const auto parts = ta::randomPartials(48, 30.0, 18000.0, 0.3, seed);
        return ta::partials(kFrames, kRate, parts, kBase + delay, kGate);
    }

    // A tone that runs through both file edges: no gate, so it is at full level from the first
    // sample to the last, and a delayed copy carries the tone's earlier content before its start,
    // as a plugin's output does.
    std::vector<double> edgeTone(double hz, std::size_t frames, double delay)
    {
        return ta::sine(frames, kRate, hz, 0.5, 0.3, delay);
    }

    // x delayed by whole samples with zeros shifted in: silence first, and x's last samples cut off.
    std::vector<double> zeroFilled(const std::vector<double>& x, std::size_t delay)
    {
        std::vector<double> y(x.size(), 0.0);
        std::copy(x.begin(), x.end() - static_cast<std::ptrdiff_t>(delay), y.begin() + static_cast<std::ptrdiff_t>(delay));
        return y;
    }
}

TEST_CASE("T1.02 check: a known 0.37-sample shift is recovered within 0.01 sample", "[align]")
{
    SECTION("a 440 Hz tone")
    {
        // A steady tone correlates as well one period (109 samples) away, so the search is bounded
        // to under half a period.
        const ta::Alignment a = ta::align(tone(0.0), tone(0.37), {ta::AlignMode::Subsample, 50});
        CHECK(a.integerLag == 0);
        CHECK(std::abs(a.lag - 0.37) < 0.01);
        CHECK(std::abs(a.lag - 0.37) < 1e-6); // what the null tests need
        CHECK(std::abs(a.lag - 0.37) <= std::abs(a.parabolicLag - 0.37));
        CHECK(a.correlation > 0.99);
    }
    SECTION("broadband material")
    {
        const ta::Alignment a = ta::align(broadband(0.0), broadband(0.37));
        CHECK(a.integerLag == 0);
        CHECK(std::abs(a.lag - 0.37) < 0.01);
        CHECK(std::abs(a.lag - 0.37) < 1e-6);
        // The plain parabola is off on broadband material; the refinement is not.
        CHECK(std::abs(a.lag - 0.37) < std::abs(a.parabolicLag - 0.37));
    }
}

TEST_CASE("alignment finds whole and fractional lags in both directions", "[align]")
{
    const double delay = GENERATE(-0.37, 12.25, -200.6, 1000.5, 3.0);
    CAPTURE(delay);
    const ta::Alignment a = ta::align(broadband(0.0), broadband(delay));
    CHECK(a.integerLag == static_cast<std::ptrdiff_t>(std::lround(delay)));
    CHECK(std::abs(a.lag - delay) < 1e-6);
}

TEST_CASE("a whole-sample lag and identical signals align exactly", "[align]")
{
    const auto x = broadband(0.0);
    const ta::Alignment same = ta::align(x, x);
    CHECK(same.lag == 0.0);
    CHECK(same.integerLag == 0);
    CHECK(std::abs(same.correlation - 1.0) < 1e-12);

    const ta::Alignment whole = ta::align(x, broadband(-17.0));
    CHECK(whole.lag == -17.0);
}

TEST_CASE("integer mode stops at the whole-sample peak and none does nothing", "[align]")
{
    const ta::Alignment integer = ta::align(broadband(0.0), broadband(12.25), {ta::AlignMode::Integer, -1});
    CHECK(integer.integerLag == 12);
    CHECK(integer.lag == 12.0);

    const ta::Alignment none = ta::align(broadband(0.0), broadband(12.25), {ta::AlignMode::None, -1});
    CHECK(none.lag == 0.0);
    CHECK(none.integerLag == 0);
}

TEST_CASE("maxLag limits the search", "[align]")
{
    const auto x = broadband(0.0);
    const auto y = broadband(300.0);
    const ta::Alignment wide = ta::align(x, y, {ta::AlignMode::Subsample, 400});
    CHECK(wide.lag == 300.0);
    const ta::Alignment narrow = ta::align(x, y, {ta::AlignMode::Subsample, 50});
    CHECK(std::abs(narrow.lag) <= 51.0);
}

TEST_CASE("alignment works through noise", "[align]")
{
    const auto noisy = add(broadband(0.37), ta::whiteNoise(kFrames, 0.001, 8)); // -60 dB of noise
    const ta::Alignment a = ta::align(broadband(0.0), noisy);
    CHECK(std::abs(a.lag - 0.37) < 0.01);
}

TEST_CASE("channels share one lag", "[align]")
{
    const auto refL = tone(0.0);
    const auto refR = broadband(0.0, 9);
    const auto testL = tone(7.8);
    const auto testR = broadband(7.8, 9);
    const std::span<const double> reference[2] = {refL, refR};
    const std::span<const double> test[2] = {testL, testR};
    const ta::Alignment a = ta::alignChannels(reference, test);
    CHECK(std::abs(a.lag - 7.8) < 1e-6);
}

TEST_CASE("signals of different lengths align", "[align]")
{
    const auto x = broadband(0.0);
    auto y = broadband(-40.3);
    y.resize(30000); // cut off mid-signal; "T1.02 #1" below checks this case to 1e-9
    const ta::Alignment a = ta::align(x, y);
    CHECK(std::abs(a.lag + 40.3) < 1e-3);

    auto shortReference = broadband(0.0);
    shortReference.resize(54000); // only silence removed
    const ta::Alignment b = ta::align(shortReference, broadband(25.5));
    CHECK(std::abs(b.lag - 25.5) < 1e-6);
}

TEST_CASE("align mode names parse and print", "[align]")
{
    CHECK(ta::parseAlignMode("subsample") == ta::AlignMode::Subsample);
    CHECK(ta::parseAlignMode("integer") == ta::AlignMode::Integer);
    CHECK(ta::parseAlignMode("none") == ta::AlignMode::None);
    CHECK_FALSE(ta::parseAlignMode("sub").has_value());
    CHECK(ta::alignModeName(ta::AlignMode::Subsample) == "subsample");
}

TEST_CASE("T1.02 #1: material running through both file edges aligns without bias", "[align]")
{
    // The full correlation's overlap shrinks away from its peak when the material is not silent at
    // the edges, which pulled the refined lag: 0.018 sample off for the 100 Hz tone, 0.14 for the
    // 60 Hz one, 9e-4 for the 66-sample delay.
    SECTION("a 0.37-sample shift of a 100 Hz tone, 1 s")
    {
        const ta::Alignment a = ta::align(edgeTone(100.0, 48000, 0.0), edgeTone(100.0, 48000, 0.37));
        CHECK(a.integerLag == 0);
        CHECK(std::abs(a.lag - 0.37) < 0.01); // the plan's tolerance
        CHECK(std::abs(a.lag - 0.37) < 1e-9);
        CHECK(a.windowed);
        CHECK(a.refinedLag == a.lag);
    }
    SECTION("a 0.37-sample shift of a 440 Hz tone (1 s) and of a 60 Hz tone (0.25 s)")
    {
        const ta::Alignment a440 =
            ta::align(edgeTone(440.0, 48000, 0.0), edgeTone(440.0, 48000, 0.37), {ta::AlignMode::Subsample, 50});
        CHECK(std::abs(a440.lag - 0.37) < 1e-9);
        const ta::Alignment a60 = ta::align(edgeTone(60.0, 12000, 0.0), edgeTone(60.0, 12000, 0.37));
        CHECK(std::abs(a60.lag - 0.37) < 1e-9);
    }
    SECTION("48 partials from 30 Hz to 18 kHz, ungated")
    {
        const auto parts = ta::randomPartials(48, 30.0, 18000.0, 0.3, 3);
        const ta::Alignment a = ta::align(ta::partials(48000, kRate, parts, 0.0), ta::partials(48000, kRate, parts, 0.37));
        CHECK(std::abs(a.lag - 0.37) < 1e-9);
    }
    SECTION("a whole-sample delay of 66 with zeros shifted in aligns exactly")
    {
        const auto x = edgeTone(440.0, 48000, 0.0);
        const ta::Alignment a = ta::align(x, zeroFilled(x, 66));
        CHECK(a.integerLag == 66);
        CHECK(a.lag == 66.0);
    }
    SECTION("a test cut off in the middle of the material")
    {
        auto y = broadband(-40.3);
        y.resize(30000);
        CHECK(std::abs(ta::align(broadband(0.0), y).lag + 40.3) < 1e-9);
    }
}

TEST_CASE("the refinement walks to the best whole sample when the correlation's peak is pulled away", "[align]")
{
    // A 20 Hz tone over 0.25 s: the full correlation's shrinking overlap puts its whole-sample peak
    // at 3 for a true lag of 5.37, so the refinement must look beyond the samples either side.
    const ta::Alignment a = ta::align(edgeTone(20.0, 12000, 0.0), edgeTone(20.0, 12000, 5.37));
    CHECK(a.integerLag == 3);
    CHECK(std::abs(a.lag - 5.37) < 1e-9);
}

TEST_CASE("material only outside the refinement's interior is refined on the full correlation", "[align]")
{
    // A 40-frame burst at the start of the reference, and silence or a -100 dBFS noise floor after
    // it: the tapered interior, which keeps 97 frames clear of the test's edges, holds less than
    // -60 dB of the reference's energy. The test carries a little noise throughout, so only the
    // reference shows that the interior cannot be used.
    const ta::Gate burst{40.0, 20.0, 20.0};
    const auto parts = ta::randomPartials(8, 1000.0, 8000.0, 0.3, 4);
    const auto x = ta::partials(4096, kRate, parts, 2.0, burst);
    const auto y = add(ta::partials(4096, kRate, parts, 2.0 + 10.37, burst), ta::whiteNoise(4096, 1e-4, 3));
    for (const auto& reference : {x, add(x, ta::whiteNoise(4096, 1e-5, 5))})
    {
        const ta::Alignment a = ta::align(reference, y);
        CHECK_FALSE(a.windowed);
        CHECK(a.integerLag == 10);
        CHECK(std::abs(a.lag - 10.37) < 0.01);
    }
}

TEST_CASE("T1.02 #2: an expected lag centres the search, so a steady tone aligns past half its period", "[align]")
{
    // The Deck's 66-sample latency on a steady 440 Hz tone, whose period is 109.09 samples.
    const auto x = edgeTone(440.0, 48000, 0.0);
    const auto y = edgeTone(440.0, 48000, 66.0);
    const double period = kRate / 440.0;

    SECTION("searched around 0, the tone aligns a period early")
    {
        const ta::Alignment a = ta::align(x, y, {ta::AlignMode::Subsample, 86});
        CHECK(std::abs(a.lag - (66.0 - period)) < 0.01);
    }
    SECTION("searched around 66, it aligns at 66, whole or fractional")
    {
        ta::AlignOptions options{ta::AlignMode::Subsample, 50};
        options.expectedLag = 66;
        const ta::Alignment a = ta::align(x, y, options);
        CHECK(a.integerLag == 66);
        CHECK(a.lag == 66.0);
        CHECK(std::abs(ta::align(x, edgeTone(440.0, 48000, 66.37), options).lag - 66.37) < 1e-9);
        options.mode = ta::AlignMode::Integer;
        CHECK(ta::align(x, y, options).lag == 66.0);
    }
    SECTION("searched a period later, it aligns a period later")
    {
        ta::AlignOptions options{ta::AlignMode::Subsample, 50};
        options.expectedLag = 175;
        CHECK(std::abs(ta::align(x, y, options).lag - (66.0 + period)) < 1e-6);
    }
    SECTION("an expected lag needs maxLag, and a range with no overlap is refused")
    {
        ta::AlignOptions options;
        options.expectedLag = 66;
        CHECK_THROWS_AS(ta::align(x, y, options), std::invalid_argument);
        options.maxLag = 10;
        options.expectedLag = 60000; // past the end of the test
        CHECK_THROWS_AS(ta::align(x, y, options), std::invalid_argument);
    }
}
