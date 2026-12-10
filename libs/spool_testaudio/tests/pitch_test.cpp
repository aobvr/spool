// Pitch.h: fundamental estimation by a sine fit.

#include "spool_testaudio/Pitch.h"
#include "spool_testaudio/Signals.h"

#include "TestHelpers.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <cmath>
#include <numbers>
#include <stdexcept>
#include <vector>

namespace ta = spool::testaudio;
using spool::testaudio::test::add;

TEST_CASE("T1.02 check: a 440 Hz sine is estimated within 0.01 cent", "[pitch]")
{
    const double fs = 48000.0;
    const auto x = ta::sine(48000, fs, 440.0, 0.5, 1.234);

    const ta::Fundamental f = ta::estimateFundamental(x, fs);
    CHECK(std::abs(ta::centsBetween(f.fit.hz, 440.0)) < 0.01);
    CHECK(std::abs(ta::centsBetween(f.fit.hz, 440.0)) < 1e-6);
    CHECK(f.fit.converged);
    CHECK(std::abs(f.fit.amplitude - 0.5) < 1e-9);
    CHECK(std::abs(f.peakHz - 440.0) < 1.0);

    // The same from float samples.
    const ta::Fundamental fromFloat = ta::estimateFundamental(ta::toFloat(x), fs);
    CHECK(std::abs(ta::centsBetween(fromFloat.fit.hz, 440.0)) < 0.01);
}

TEST_CASE("the fundamental is found under harmonics, decay, noise and float rounding", "[pitch]")
{
    const double fs = 48000.0;
    const std::vector<ta::Partial> parts{{440.0, 0.5, 0.2}, {880.0, 0.25, 1.0}, {1320.0, 0.125, 2.0}};
    auto x = add(ta::partials(36000, fs, parts), ta::whiteNoise(36000, 1e-4, 3));
    for (std::size_t n = 0; n < x.size(); ++n)
        x[n] *= std::exp(-static_cast<double>(n) / (0.3 * fs)); // a 300 ms decay
    const auto rounded = ta::toFloat(x);

    ta::FundamentalOptions options;
    options.minHz = 100.0;
    options.maxHz = 1000.0;
    const ta::Fundamental f = ta::estimateFundamental(rounded, fs, options);
    CHECK(std::abs(ta::centsBetween(f.fit.hz, 440.0)) < 0.01);
}

TEST_CASE("off-bin frequencies at other rates and short segments", "[pitch]")
{
    const double fs = GENERATE(44100.0, 96000.0);
    const double hz = 440.0 * std::exp2(119.44 / 1200.0);
    CAPTURE(fs);

    const auto x = ta::sine(static_cast<std::size_t>(fs), fs, hz, 0.3, 0.5);
    CHECK(std::abs(ta::centsBetween(ta::estimateFundamental(x, fs).fit.hz, hz)) < 0.01);

    ta::FundamentalOptions shortSegment;
    shortSegment.begin = 1000;
    shortSegment.end = 1000 + static_cast<std::size_t>(0.05 * fs); // about 24 cycles
    CHECK(std::abs(ta::centsBetween(ta::estimateFundamental(x, fs, shortSegment).fit.hz, hz)) < 0.01);
}

TEST_CASE("an expected frequency narrows the search", "[pitch]")
{
    const double fs = 48000.0;
    const std::vector<ta::Partial> parts{{220.0, 0.2, 0.0}, {440.0, 0.5, 0.0}};
    const auto x = ta::partials(48000, fs, parts);

    CHECK(std::abs(ta::centsBetween(ta::estimateFundamental(x, fs).fit.hz, 440.0)) < 0.01);

    ta::FundamentalOptions options;
    options.expectedHz = 220.0;
    options.searchCents = 300.0;
    const ta::Fundamental f = ta::estimateFundamental(x, fs, options);
    CHECK(std::abs(ta::centsBetween(f.fit.hz, 220.0)) < 0.01);
    CHECK(std::abs(f.centsFromExpected) < 0.01);
}

TEST_CASE("fitSine recovers frequency, amplitude, phase and DC", "[pitch]")
{
    const double fs = 48000.0;
    std::vector<double> x(24000);
    for (std::size_t n = 0; n < x.size(); ++n)
        x[n] = 0.3 * std::sin(2.0 * std::numbers::pi * 1000.0 * static_cast<double>(n) / fs + 0.7) + 0.01;

    const ta::SineFit fit = ta::fitSine(x, fs, 1000.5);
    CHECK(fit.converged);
    CHECK(std::abs(fit.hz - 1000.0) < 1e-9);
    CHECK(std::abs(fit.amplitude - 0.3) < 1e-12);
    CHECK(std::abs(fit.phaseRadians - 0.7) < 1e-9);
    CHECK(std::abs(fit.dc - 0.01) < 1e-12);
    CHECK(fit.residualDb < -200.0);

    // Over a later range the phase is that range's own.
    const ta::SineFit later = ta::fitSine(x, fs, 999.8, 100, 12100);
    const double expected = std::remainder(0.7 + 2.0 * std::numbers::pi * 1000.0 * 100.0 / fs, 2.0 * std::numbers::pi);
    CHECK(std::abs(std::remainder(later.phaseRadians - expected, 2.0 * std::numbers::pi)) < 1e-9);
    CHECK(later.range.begin == 100);
    CHECK(later.range.end == 12100);
}

TEST_CASE("estimateFundamental refuses what it cannot measure", "[pitch]")
{
    const auto x = ta::sine(48, 48000.0, 1000.0);
    CHECK_THROWS_AS(ta::estimateFundamental(x, 48000.0), std::invalid_argument);

    const auto y = ta::sine(4800, 48000.0, 1000.0);
    ta::FundamentalOptions nothing;
    nothing.minHz = 30000.0;
    nothing.maxHz = 40000.0;
    CHECK_THROWS_AS(ta::estimateFundamental(y, 48000.0, nothing), std::invalid_argument);
}
