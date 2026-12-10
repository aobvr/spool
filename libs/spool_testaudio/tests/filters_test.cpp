// Filters.h: the 18 kHz measurement low-pass (DESIGN 13.3, 13.5), the high-pass, band-limited
// fractional delays and the convolution behind them.

#include "spool_testaudio/Filters.h"
#include "spool_testaudio/Levels.h"
#include "spool_testaudio/Signals.h"

#include "TestHelpers.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace ta = spool::testaudio;

namespace
{
    // The worst |gain| in dB over [fromHz, toHz] in steps of stepHz (both ends included).
    double worstGainDb(const ta::FirFilter& filter, double sampleRate, double fromHz, double toHz, double stepHz)
    {
        double worst = -1e300;
        for (double f = fromHz;; f += stepHz)
        {
            const double hz = std::min(f, toHz);
            worst = std::max(worst, ta::amplitudeToDb(filter.gainAt(hz, sampleRate)));
            if (hz >= toHz)
                break;
        }
        return worst;
    }

    double worstDeviationDb(const ta::FirFilter& filter, double sampleRate, double fromHz, double toHz, double stepHz)
    {
        double worst = 0.0;
        for (double f = fromHz;; f += stepHz)
        {
            const double hz = std::min(f, toHz);
            worst = std::max(worst, std::abs(ta::amplitudeToDb(filter.gainAt(hz, sampleRate))));
            if (hz >= toHz)
                break;
        }
        return worst;
    }
}

TEST_CASE("the measurement low-pass is flat to 18 kHz and at least 140 dB down from 20 kHz", "[filters]")
{
    const double fs = GENERATE(44100.0, 48000.0, 96000.0);
    CAPTURE(fs);
    const ta::FirFilter lp = ta::measurementLowpass(fs);

    REQUIRE(lp.taps.size() % 2 == 1);
    for (std::size_t k = 0; k < lp.taps.size(); ++k)
        REQUIRE(lp.taps[k] == lp.taps[lp.taps.size() - 1 - k]);

    CHECK(worstDeviationDb(lp, fs, 0.0, 18000.0, 25.0) < 1e-5);
    CHECK(worstGainDb(lp, fs, 20000.0, fs / 2, 5.0) <= -140.0);
    CHECK(std::abs(lp.gainAt(0.0, fs) - 1.0) < 1e-14);
}

TEST_CASE("a low-pass whose stopband edge is Nyquist still meets its attenuation", "[filters]")
{
    // At 44.1 kHz with a 4 kHz transition the stopband starts at Nyquist itself.
    const ta::FirFilter lp = ta::measurementLowpass(44100.0, {18000.0, 4050.0, 140.0});
    CHECK(worstGainDb(lp, 44100.0, 22050.0, 22050.0, 1.0) <= -140.0);
    CHECK(worstDeviationDb(lp, 44100.0, 0.0, 18000.0, 25.0) < 1e-5);
}

TEST_CASE("the measurement low-pass has no delay and removes what is above it", "[filters]")
{
    const double fs = 48000.0;
    const std::size_t n = 48000;
    const ta::FirFilter lp = ta::measurementLowpass(fs);
    const std::size_t edge = lp.halfLength();

    const std::vector<ta::Partial> inBand{{1000.0, 0.5, 0.3}, {17000.0, 0.25, 1.1}};
    const auto x = ta::partials(n, fs, inBand);
    const auto y = ta::applyFilter(lp, x);
    REQUIRE(y.size() == n);
    CHECK(ta::residual(x, y, edge, n - edge).peakDb() < -120.0);

    const auto above = ta::sine(n, fs, 21000.0, 0.9);
    CHECK(ta::measureLevel(ta::applyFilter(lp, above), edge, n - edge).peakDb() < -140.0);
}

TEST_CASE("a cutoff at or above Nyquist gives the identity filter", "[filters]")
{
    const ta::FirFilter identity = ta::measurementLowpass(32000.0, {18000.0, 2000.0, 140.0});
    REQUIRE(identity.isIdentity());
    const auto x = ta::whiteNoise(1000, 1.0, 3);
    CHECK(ta::applyFilter(identity, x) == x);
}

TEST_CASE("the high-pass removes everything below its stopband edge", "[filters]")
{
    const double fs = 48000.0;
    const ta::FirFilter hp = ta::designHighpass(fs, 16000.0, 18000.0, 140.0);
    REQUIRE(hp.taps.size() % 2 == 1);
    CHECK(hp.gainAt(0.0, fs) < 1e-13);
    CHECK(worstGainDb(hp, fs, 1.0, 16000.0, 5.0) <= -140.0);
    CHECK(worstDeviationDb(hp, fs, 18000.0, 24000.0, 5.0) < 1e-5);
}

TEST_CASE("delaySignal matches the analytic delay to 120 dB", "[filters]")
{
    const double fs = 48000.0;
    const std::size_t n = 20000;
    const double delay = GENERATE(0.37, -2.6, 100.25);
    const double hz = GENERATE(1000.0, 20000.0);
    CAPTURE(delay, hz);

    const auto x = ta::sine(n, fs, hz, 0.5, 0.4);
    const auto y = ta::delaySignal(x, delay);
    const auto expected = ta::sine(n, fs, hz, 0.5, 0.4, delay);
    const std::size_t edge = 64 + 101; // the kernel's reach plus the largest whole shift
    CHECK(ta::residual(expected, y, edge, n - edge).peakDb() < -120.0);
}

TEST_CASE("whole-sample delays copy samples exactly", "[filters]")
{
    const auto x = ta::whiteNoise(500, 1.0, 9);
    const auto later = ta::delaySignal(x, 3.0);
    const auto earlier = ta::delaySignal(x, -5.0);
    for (std::size_t i = 0; i < x.size(); ++i)
    {
        REQUIRE(later[i] == (i >= 3 ? x[i - 3] : 0.0));
        REQUIRE(earlier[i] == (i + 5 < x.size() ? x[i + 5] : 0.0));
    }
}

TEST_CASE("convolveSame's FFT path equals the direct sums", "[filters]")
{
    const auto x = ta::whiteNoise(30000, 1.0, 21);
    const auto taps = ta::whiteNoise(101, 1.0, 22); // long enough for the FFT path
    const std::ptrdiff_t offset = GENERATE(as<std::ptrdiff_t>{}, 0, 50, -20, 200, 40000);
    CAPTURE(offset);

    const auto y = ta::convolveSame(x, taps, offset);
    REQUIRE(y.size() == x.size());

    const auto n = static_cast<std::ptrdiff_t>(x.size());
    const auto k = static_cast<std::ptrdiff_t>(taps.size());
    double worst = 0.0;
    for (std::ptrdiff_t i = 0; i < n; ++i)
    {
        double acc = 0.0;
        for (std::ptrdiff_t j = 0; j < k; ++j)
        {
            const std::ptrdiff_t m = i + offset - j;
            if (m >= 0 && m < n)
                acc += taps[static_cast<std::size_t>(j)] * x[static_cast<std::size_t>(m)];
        }
        worst = std::max(worst, std::abs(acc - y[static_cast<std::size_t>(i)]));
    }
    CHECK(worst < 1e-12);
}
