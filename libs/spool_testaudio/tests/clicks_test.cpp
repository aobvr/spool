// Clicks.h: click detection by a high-passed sample-to-sample step against a threshold.

#include "spool_testaudio/Clicks.h"
#include "spool_testaudio/Signals.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <cmath>
#include <vector>

namespace ta = spool::testaudio;

namespace
{
    // Loud program material below the high-pass: three tones up to 12 kHz, 0.85 peak together.
    std::vector<double> program(std::size_t frames, double fs)
    {
        const std::vector<ta::Partial> parts{{440.0, 0.5, 0.1}, {3000.0, 0.2, 0.7}, {12000.0, 0.15, 1.9}};
        return ta::partials(frames, fs, parts);
    }

    const double kMinus60 = ta::dbToAmplitude(-60.0);
}

TEST_CASE("T1.02 check: a planted click of -60 dBFS is found", "[clicks]")
{
    const double fs = GENERATE(48000.0, 44100.0);
    CAPTURE(fs);
    auto x = program(96000, fs);

    SECTION("a single-sample click")
    {
        x[30000] += kMinus60;
        const auto clicks = ta::detectClicks(x, fs);
        REQUIRE(clicks.size() == 1);
        CHECK(clicks[0].index >= 29999);
        CHECK(clicks[0].index <= 30001);
        CHECK(clicks[0].stepDb() > -75.0);
        CHECK(clicks[0].stepDb() < -60.0);
    }
    SECTION("a step in the waveform")
    {
        for (std::size_t n = 40000; n < x.size(); ++n)
            x[n] += kMinus60;
        const auto clicks = ta::detectClicks(x, fs);
        REQUIRE(clicks.size() == 1);
        CHECK(clicks[0].index >= 39999);
        CHECK(clicks[0].index <= 40001);
    }
    SECTION("two clicks apart")
    {
        x[20000] -= kMinus60;
        x[70000] += kMinus60;
        const auto clicks = ta::detectClicks(x, fs);
        REQUIRE(clicks.size() == 2);
        CHECK(clicks[0].index / 1000 == 20);
        CHECK(clicks[1].index / 1000 == 70);
    }
}

TEST_CASE("clean program material has no clicks", "[clicks]")
{
    const auto x = program(96000, 48000.0);
    CHECK(ta::detectClicks(x, 48000.0).empty());
}

TEST_CASE("a click below the threshold is not reported", "[clicks]")
{
    auto x = program(48000, 48000.0);
    x[10000] += ta::dbToAmplitude(-100.0);
    CHECK(ta::detectClicks(x, 48000.0).empty());

    ta::ClickOptions sensitive;
    sensitive.thresholdDb = -115.0;
    CHECK(ta::detectClicks(x, 48000.0, sensitive).size() == 1);
}

TEST_CASE("a loud click is one click, not its ringing", "[clicks]")
{
    auto x = program(48000, 48000.0);
    x[24000] += 0.5;
    const auto clicks = ta::detectClicks(x, 48000.0);
    REQUIRE(clicks.size() == 1);
    CHECK(clicks[0].index >= 23999);
    CHECK(clicks[0].index <= 24001);
    CHECK(clicks[0].first < clicks[0].index);
    CHECK(clicks[0].last > clicks[0].index);
}

TEST_CASE("the search range is honoured", "[clicks]")
{
    auto x = program(48000, 48000.0);
    x[5000] += kMinus60;
    x[40000] += kMinus60;
    ta::ClickOptions options;
    options.begin = 10000;
    const auto clicks = ta::detectClicks(x, 48000.0, options);
    REQUIRE(clicks.size() == 1);
    CHECK(clicks[0].index / 1000 == 40);
}
