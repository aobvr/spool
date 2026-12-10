// Align.h: sub-sample alignment by cross-correlation with a parabolic peak, refined.

#include "spool_testaudio/Align.h"
#include "spool_testaudio/Signals.h"

#include "TestHelpers.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <cmath>
#include <cstdint>
#include <span>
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
    y.resize(30000); // cut off mid-signal: the hard edge costs a little accuracy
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
