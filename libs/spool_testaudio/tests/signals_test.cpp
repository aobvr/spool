// Signals.h: the analytic test signals and the generators.

#include "spool_testaudio/Levels.h"
#include "spool_testaudio/Signals.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <vector>

namespace ta = spool::testaudio;

TEST_CASE("sine() samples the analytic sine", "[signals]")
{
    // A quarter of the sample rate: 0, 1, 0, -1.
    const auto quarter = ta::sine(4, 48000.0, 12000.0);
    REQUIRE(quarter.size() == 4);
    CHECK(std::abs(quarter[0]) < 1e-15);
    CHECK(std::abs(quarter[1] - 1.0) < 1e-15);
    CHECK(std::abs(quarter[2]) < 1e-15);
    CHECK(std::abs(quarter[3] + 1.0) < 1e-15);

    // Amplitude, phase and a fractional delay, against the formula, far into a long signal.
    const double fs = 44100.0;
    const auto x = ta::sine(2'000'000, fs, 997.3, 0.7, 0.25, 0.37);
    for (std::size_t n : {std::size_t{0}, std::size_t{12345}, std::size_t{1'999'999}})
    {
        const double expected =
            0.7 * std::sin(2.0 * std::numbers::pi * 997.3 * (static_cast<double>(n) - 0.37) / fs + 0.25);
        CHECK(std::abs(x[n] - expected) < 1e-9);
    }
}

TEST_CASE("a whole-sample delay shifts a signal exactly", "[signals]")
{
    const std::vector<ta::Partial> parts{{440.0, 0.5, 0.1}, {3001.0, 0.25, 2.0}};
    const ta::Gate gate{900.0, 100.0, 200.0};
    const auto x = ta::partials(1000, 48000.0, parts, 0.0, gate);
    const auto y = ta::partials(1000, 48000.0, parts, 7.0, gate);
    for (std::size_t n = 0; n < 1000; ++n)
        REQUIRE(y[n] == (n >= 7 ? x[n - 7] : 0.0));
}

TEST_CASE("the gate rises, holds and falls in continuous time", "[signals]")
{
    const ta::Gate gate{1000.0, 100.0, 200.0};
    CHECK(ta::gateGain(gate, -0.5) == 0.0);
    CHECK(ta::gateGain(gate, 0.0) == 0.0);
    CHECK(std::abs(ta::gateGain(gate, 50.0) - 0.5) < 1e-15);
    CHECK(ta::gateGain(gate, 100.0) == 1.0);
    CHECK(ta::gateGain(gate, 500.0) == 1.0);
    CHECK(std::abs(ta::gateGain(gate, 900.0) - 0.5) < 1e-15);
    CHECK(ta::gateGain(gate, 1000.0) == 0.0);
    CHECK(ta::gateGain(gate, 1000.5) == 0.0);
    CHECK(ta::gateGain(ta::Gate{}, -1e9) == 1.0); // length 0: no gate
}

TEST_CASE("randomPartials spreads its partials over the band at the asked rms", "[signals]")
{
    const auto parts = ta::randomPartials(64, 30.0, 18000.0, 0.3, 11);
    REQUIRE(parts.size() == 64);
    for (const auto& p : parts)
    {
        CHECK(p.hz >= 30.0);
        CHECK(p.hz <= 18000.0);
    }
    const auto x = ta::partials(480000, 48000.0, parts);
    CHECK(std::abs(ta::measureLevel(x).rms / 0.3 - 1.0) < 0.05);

    const auto again = ta::randomPartials(64, 30.0, 18000.0, 0.3, 11);
    CHECK(again.front().hz == parts.front().hz);
    CHECK(again.back().phaseRadians == parts.back().phaseRadians);
}

TEST_CASE("white noise is deterministic, bounded and flat", "[signals]")
{
    const auto a = ta::whiteNoise(100000, 0.5, 42);
    const auto b = ta::whiteNoise(100000, 0.5, 42);
    const auto c = ta::whiteNoise(100000, 0.5, 43);
    CHECK(a == b);
    CHECK(a != c);
    const auto [lo, hi] = std::minmax_element(a.begin(), a.end());
    CHECK(*lo >= -0.5);
    CHECK(*hi < 0.5);
    double mean = 0.0;
    for (double v : a)
        mean += v;
    mean /= static_cast<double>(a.size());
    CHECK(std::abs(mean) < 0.01);
    CHECK(std::abs(ta::measureLevel(a).rms - 0.5 / std::sqrt(3.0)) < 0.005);
}

TEST_CASE("applyFades fades the ends in place", "[signals]")
{
    std::vector<double> x(1000, 1.0);
    ta::applyFades(x, 100, 200);
    CHECK(x.front() == 0.0);
    CHECK(std::abs(x[50] - 0.5) < 1e-15);
    CHECK(x[100] == 1.0);
    CHECK(x[799] == 1.0);
    CHECK(x.back() < 1e-3);
    CHECK(x[899] < 0.51);
    CHECK(x[899] > 0.49);
}

TEST_CASE("nextUniform stays in [0, 1)", "[signals]")
{
    std::uint64_t state = 0;
    double lo = 1.0;
    double hi = 0.0;
    for (int i = 0; i < 100000; ++i)
    {
        const double u = ta::nextUniform(state);
        lo = std::min(lo, u);
        hi = std::max(hi, u);
    }
    CHECK(lo >= 0.0);
    CHECK(lo < 1e-3);
    CHECK(hi < 1.0);
    CHECK(hi > 0.999);
}
