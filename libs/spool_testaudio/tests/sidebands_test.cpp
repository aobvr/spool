// Sidebands.h: sidebands around a partial, measured on audio and predicted from a rate trajectory
// (the metric of DESIGN 7.3's table).

#include "spool_testaudio/Blocks.h"
#include "spool_testaudio/Sidebands.h"
#include "spool_testaudio/Signals.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <numbers>
#include <stdexcept>
#include <vector>

namespace ta = spool::testaudio;

namespace
{
    constexpr double kTwoPi = 2.0 * std::numbers::pi;

    // x[n] = amplitude sin(2 pi f0 n / fs + beta sin(2 pi fm n / fs)): sidebands of J1(beta) / J0(beta).
    std::vector<double> phaseModulated(std::size_t frames, double fs, double f0, double fm, double beta)
    {
        std::vector<double> x(frames);
        for (std::size_t n = 0; n < frames; ++n)
        {
            const double t = static_cast<double>(n) / fs;
            x[n] = 0.5 * std::sin(kTwoPi * f0 * t + beta * std::sin(kTwoPi * fm * t));
        }
        return x;
    }

    // The rate models and the scenario of the DSP review's c_pipeline_lp15.py (the source of DESIGN
    // 7.3's table), ported operation for operation so the trajectories match numpy's.
    namespace review
    {
        constexpr double fs = 48000.0;
        constexpr std::size_t total = 124800; // int(2.6 * fs)
        constexpr std::size_t ramp0 = 24000;  // the host tempo ramps 140 -> 150 BPM from 0.5 s...
        constexpr std::size_t ramp1 = 72000;  // ...to 1.5 s
        constexpr std::size_t windowBegin = 31200; // RAMP0 + 0.15 s
        constexpr std::size_t windowEnd = 69600;   // RAMP1 - 0.05 s

        double hostTempo(std::size_t n)
        {
            if (n <= ramp0)
                return 140.0;
            if (n >= ramp1)
                return 150.0;
            return 140.0 + 10.0 * static_cast<double>(n - ramp0) / static_cast<double>(ramp1 - ramp0);
        }

        struct Glide
        {
            double a;
            double y1;
            double y2;

            Glide(double glideSeconds, double start)
                : a(glideSeconds <= 0.0 ? 1.0 : 1.0 - std::exp(-6.0 / (glideSeconds * fs))), y1(start), y2(start)
            {
            }

            double next(double x)
            {
                if (std::abs(x - y1) < 1e-9 && std::abs(x - y2) < 1e-9)
                {
                    y1 = y2 = x;
                    return x;
                }
                y1 += a * (x - y1);
                y2 += a * (y1 - y2);
                return y2;
            }
        };

        // The tempo ratio held for each block.
        std::vector<double> rateHeld(const std::vector<std::size_t>& blocks)
        {
            std::vector<double> out;
            std::size_t n0 = 0;
            for (std::size_t size : blocks)
            {
                out.insert(out.end(), size, hostTempo(n0) / 140.0);
                n0 += size;
            }
            return out;
        }

        // v1's TEMPO path: a per-block linear ramp of the cents, then the two-pole glide.
        std::vector<double> rateBlockRamp(const std::vector<std::size_t>& blocks, double glide = 0.02)
        {
            Glide g(glide, 0.0);
            std::vector<double> out;
            double prev = 0.0;
            std::size_t n0 = 0;
            for (std::size_t size : blocks)
            {
                const double now = 1200.0 * std::log2(hostTempo(n0) / 140.0);
                for (std::size_t j = 0; j < size; ++j)
                {
                    const double tc = prev + (now - prev) * static_cast<double>(j + 1) / static_cast<double>(size);
                    out.push_back(std::pow(2.0, g.next(tc) / 1200.0));
                }
                prev = now;
                n0 += size;
            }
            return out;
        }

        // The offset automated as a dive, delivered as each block's start value, then the glide.
        std::vector<double> rateOffsetDive(const std::vector<std::size_t>& blocks, double diveCents, double glide = 0.02)
        {
            Glide g(glide, 0.0);
            std::vector<double> out;
            std::size_t n0 = 0;
            for (std::size_t size : blocks)
            {
                const double into = (static_cast<double>(n0) - static_cast<double>(ramp0))
                                    / static_cast<double>(ramp1 - ramp0);
                const double x = diveCents * std::min(1.0, std::max(0.0, into));
                for (std::size_t j = 0; j < size; ++j)
                    out.push_back(std::pow(2.0, g.next(x) / 1200.0));
                n0 += size;
            }
            return out;
        }

        std::vector<std::size_t> flBlocks()
        {
            return ta::flLikeBlocks(total, fs, hostTempo, 96, 512);
        }

        ta::RateSidebands measure(const std::vector<double>& rate, double partialHz = 1000.0)
        {
            ta::RateSidebandOptions options;
            options.begin = windowBegin;
            options.end = windowEnd;
            return ta::rateSidebands(rate, fs, partialHz, options);
        }
    }
}

TEST_CASE("sidebands of a phase-modulated partial are measured on audio", "[sidebands]")
{
    const double fs = 48000.0;
    const double beta = 2e-4;
    const auto x = phaseModulated(65536, fs, 1000.0, 93.75, beta);
    const double expected = 20.0 * std::log10(beta / 2.0); // J1 / J0 for a small index: -80 dBc

    ta::SidebandOptions options;
    options.maxOffsetHz = 500.0;
    const ta::SidebandMeasurement m = ta::measureSidebands(x, fs, 1000.0, options);
    CHECK(std::abs(m.partial.hz - 1000.0) <= m.binHz);
    CHECK(std::abs(m.partial.amplitude - 0.5) < 1e-6);
    CHECK(std::abs(m.lower.dbc - expected) < 0.05);
    CHECK(std::abs(m.upper.dbc - expected) < 0.05);
    CHECK(std::abs(m.lower.hz - (1000.0 - 93.75)) <= m.binHz);
    CHECK(std::abs(m.upper.hz - (1000.0 + 93.75)) <= m.binHz);
    CHECK(std::abs(m.strongestDbc - expected) < 0.05);
    CHECK(std::abs(m.totalDbc - (expected + 10.0 * std::log10(2.0))) < 0.1);
}

TEST_CASE("audio sidebands reach far below the partial", "[sidebands]")
{
    const double fs = 48000.0;
    ta::SidebandOptions options;
    options.maxOffsetHz = 500.0;

    const auto pure = ta::sine(65536, fs, 1000.0, 0.5);
    CHECK(ta::measureSidebands(pure, fs, 1000.0, options).strongestDbc < -180.0);

    const auto tiny = phaseModulated(65536, fs, 1000.0, 93.75, 2e-7); // -140 dBc
    CHECK(std::abs(ta::measureSidebands(tiny, fs, 1000.0, options).strongestDbc - (-140.0)) < 0.2);
}

TEST_CASE("amplitude modulation shows as sidebands too", "[sidebands]")
{
    const double fs = 48000.0;
    const double depth = 2e-3;
    std::vector<double> x(65536);
    for (std::size_t n = 0; n < x.size(); ++n)
    {
        const double t = static_cast<double>(n) / fs;
        x[n] = 0.5 * (1.0 + depth * std::cos(kTwoPi * 60.0 * t)) * std::sin(kTwoPi * 2000.0 * t);
    }
    const ta::SidebandMeasurement m = ta::measureSidebands(x, fs, 2000.0);
    CHECK(std::abs(m.lower.dbc - 20.0 * std::log10(depth / 2.0)) < 0.05);
    CHECK(std::abs(m.upper.dbc - 20.0 * std::log10(depth / 2.0)) < 0.05);
}

TEST_CASE("audio sidebands refuse too little signal", "[sidebands]")
{
    const auto x = ta::sine(100, 48000.0, 1000.0);
    CHECK_THROWS_AS(ta::measureSidebands(x, 48000.0, 1000.0), std::invalid_argument);
}

TEST_CASE("a sinusoidal rate modulation gives its ideal line", "[sidebands]")
{
    // rate = 1 + eps cos(2 pi fm n / fs): position amplitude eps / (2 pi fm / fs), a line of
    // 20 log10(k A / 2). The reference value is numpy's, from the same metric.
    const double eps = 1e-6;
    std::vector<double> rate(review::total);
    for (std::size_t n = 0; n < rate.size(); ++n)
        rate[n] = 1.0 + eps * std::cos(kTwoPi * 93.75 * static_cast<double>(n) / review::fs);
    const ta::RateSidebands s = review::measure(rate);
    CHECK(std::abs(s.lineDbc - (-105.460252)) < 1e-3);
    CHECK(std::abs(s.totalDbc - (-102.449595)) < 1e-3);
    CHECK(std::abs(s.lineHz - 93.75) < 1e-9);
}

TEST_CASE("rateSidebands reproduces the DSP review's figures behind DESIGN 7.3", "[sidebands]")
{
    // Reference values: numpy, with the review's own functions (scratch ref_rate_sidebands2.py).
    SECTION("value held per block, fixed 214-sample blocks: -74 / -60 dBc in the table")
    {
        const ta::RateSidebands s = review::measure(review::rateHeld(ta::fixedBlocks(review::total, 214)));
        CHECK(std::abs(s.lineDbc - (-73.992338668)) < 1e-3);
        CHECK(std::abs(s.totalDbc - (-69.562781756)) < 1e-3);
        CHECK(std::abs(s.lineHz - 223.75) < 1e-9);
        const ta::RateSidebands at5k =
            review::measure(review::rateHeld(ta::fixedBlocks(review::total, 214)), 5000.0);
        CHECK(std::abs(at5k.lineDbc - (-60.012938581)) < 1e-3);
        CHECK(std::abs(at5k.totalDbc - (-55.583381669)) < 1e-3);
    }
    SECTION("v1 block ramp and glide, fixed 512: -150 / -136 dBc in the table")
    {
        const ta::RateSidebands s = review::measure(review::rateBlockRamp(ta::fixedBlocks(review::total, 512)));
        CHECK(std::abs(s.lineDbc - (-150.144780612)) < 0.02);
        CHECK(std::abs(s.totalDbc - (-147.126284935)) < 0.02);
    }
    SECTION("value held per block, FL-like blocks: -75 / -61 dBc in the table")
    {
        const ta::RateSidebands s = review::measure(review::rateHeld(review::flBlocks()));
        CHECK(std::abs(s.lineDbc - (-74.687275712)) < 1e-3);
        CHECK(std::abs(s.totalDbc - (-65.796166935)) < 1e-3);
        CHECK(std::abs(s.lineHz - 93.75) < 1e-9);
    }
    SECTION("v1 block ramp and glide, FL-like blocks: -80 / -66 dBc in the table")
    {
        const ta::RateSidebands s = review::measure(review::rateBlockRamp(review::flBlocks()));
        CHECK(std::abs(s.lineDbc - (-80.053600005)) < 1e-3);
        CHECK(std::abs(s.totalDbc - (-76.393666038)) < 1e-3);
    }
    SECTION("v1 octave dive with a 20 ms glide, FL-like blocks: -66 / -52 dBc in the table")
    {
        const ta::RateSidebands s = review::measure(review::rateOffsetDive(review::flBlocks(), -1200.0));
        CHECK(std::abs(s.lineDbc - (-66.271999490)) < 1e-3);
        CHECK(std::abs(s.totalDbc - (-58.309232486)) < 1e-3);
        CHECK(std::abs(s.lineHz - 45.0) < 1e-9);
    }
}

TEST_CASE("rateSidebands refuses what it cannot measure", "[sidebands]")
{
    const std::vector<double> few(10, 1.0);
    CHECK_THROWS_AS(ta::rateSidebands(few, 48000.0, 1000.0), std::invalid_argument);
    const std::vector<double> enough(1000, 1.0);
    ta::RateSidebandOptions options;
    options.detrendOrder = 9;
    CHECK_THROWS_AS(ta::rateSidebands(enough, 48000.0, 1000.0, options), std::invalid_argument);
}
