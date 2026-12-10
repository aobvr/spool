// Levels.h: levels and the residual in dB, peak and rms.

#include "spool_testaudio/Levels.h"
#include "spool_testaudio/Signals.h"

#include "TestHelpers.h"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <limits>
#include <vector>

namespace ta = spool::testaudio;
using spool::testaudio::test::add;
using spool::testaudio::test::scaled;

TEST_CASE("measureLevel gives the peak and the rms", "[levels]")
{
    // 0.5 sin over whole cycles: peak 0.5 at a quarter cycle, rms 0.5 / sqrt 2.
    const auto x = ta::sine(48000, 48000.0, 1000.0, 0.5);
    const ta::Level level = ta::measureLevel(x);
    CHECK(std::abs(level.peak - 0.5) < 1e-12);
    CHECK(std::abs(level.rms - 0.5 / std::sqrt(2.0)) < 1e-12);
    CHECK(level.peakIndex == 12);
    CHECK(level.range.begin == 0);
    CHECK(level.range.end == 48000);
    CHECK(std::abs(level.rmsDb() - (-9.030899869919436)) < 1e-9);

    const ta::Level part = ta::measureLevel(x, 100, 148);
    CHECK(part.range.size() == 48);
    CHECK(part.peakIndex == 108);

    const std::vector<double> silence(10, 0.0);
    CHECK(ta::measureLevel(silence).peakDb() == ta::negativeInfinity);
}

TEST_CASE("T1.02 check: the residual of identical signals is at the -inf floor", "[levels]")
{
    const auto x = ta::whiteNoise(10000, 0.8, 1);
    const auto copy = x;
    const ta::Residual r = ta::residual(x, copy);
    CHECK(r.exact());
    CHECK(r.peak == 0.0);
    CHECK(r.rms == 0.0);
    CHECK(r.peakDb() == -std::numeric_limits<double>::infinity());
    CHECK(r.rmsDb() == -std::numeric_limits<double>::infinity());
    CHECK(r.peakDbRelative() == -std::numeric_limits<double>::infinity());
    CHECK(r.rmsDbRelative() == -std::numeric_limits<double>::infinity());
    CHECK(r.range.size() == 10000);
}

TEST_CASE("the residual measures a known difference", "[levels]")
{
    const double fs = 48000.0;
    const auto reference = ta::sine(48000, fs, 440.0, 0.5);
    const auto error = ta::sine(48000, fs, 3000.0, 0.001);
    const auto test = add(reference, error);

    const ta::Residual r = ta::residual(reference, test);
    CHECK_FALSE(r.exact());
    CHECK(std::abs(r.rmsDb() - (-63.0102999566)) < 1e-6);   // 0.001 / sqrt 2
    CHECK(std::abs(r.peakDb() - (-60.0)) < 1e-6);
    CHECK(std::abs(r.rmsDbRelative() - (-63.0102999566 + 9.0308998699)) < 1e-6);
    CHECK(std::abs(r.peakDbRelative() - 20.0 * std::log10(0.001 / 0.5)) < 1e-4);
    CHECK(std::abs(r.referenceRms - 0.5 / std::sqrt(2.0)) < 1e-12);

    // A gain error of -6 dB leaves half the reference.
    const ta::Residual half = ta::residual(reference, scaled(reference, 0.5));
    CHECK(std::abs(half.rmsDbRelative() - 20.0 * std::log10(0.5)) < 1e-9);
}

TEST_CASE("the residual covers the asked range of the shorter signal", "[levels]")
{
    std::vector<double> a(100, 0.0);
    std::vector<double> b(80, 0.0);
    b[70] = 0.25;
    a[90] = 1.0; // beyond the shorter signal: ignored

    const ta::Residual all = ta::residual(a, b);
    CHECK(all.range.begin == 0);
    CHECK(all.range.end == 80);
    CHECK(all.peak == 0.25);
    CHECK(all.peakIndex == 70);

    const ta::Residual before = ta::residual(a, b, 10, 70);
    CHECK(before.exact());
    CHECK(before.range.size() == 60);

    const ta::Residual empty = ta::residual(a, b, 200, 300);
    CHECK(empty.range.size() == 0);
    CHECK(empty.exact());

    // A silent reference against a signal: +inf relative to the reference.
    const std::vector<double> silent(10, 0.0);
    std::vector<double> loud(10, 0.0);
    loud[3] = 0.5;
    CHECK(ta::residual(silent, loud).peakDbRelative() == std::numeric_limits<double>::infinity());
    CHECK(ta::residual(silent, loud).rmsDbRelative() == std::numeric_limits<double>::infinity());
}

TEST_CASE("channel residuals combine into one", "[levels]")
{
    const auto ref = ta::sine(4800, 48000.0, 1000.0, 0.5);
    const auto testL = add(ref, std::vector<double>(4800, 0.001));
    const auto testR = add(ref, std::vector<double>(4800, -0.003));
    const ta::Residual left = ta::residual(ref, testL);
    const ta::Residual right = ta::residual(ref, testR);
    const ta::Residual both[2] = {left, right};
    const ta::Residual overall = ta::combineResiduals(both);
    CHECK(std::abs(overall.peak - 0.003) < 1e-15);
    CHECK(std::abs(overall.rms - std::sqrt((0.001 * 0.001 + 0.003 * 0.003) / 2.0)) < 1e-15);
    CHECK(std::abs(overall.referenceRms - left.referenceRms) < 1e-15);
    CHECK(overall.range.size() == 4800);
}
