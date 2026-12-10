// The Deck engine benchmark (T1.07; DESIGN 7.6), label bench: process() per second of stereo audio at 48 kHz on
// FL-like blocks. 7.6 budgets "Deck, TAPE: under 1 % of one core; two voices only during a crossfade", so the
// varispeed case (BEHIND at 14/15: ring writes, the ratio pipeline and one 64-tap reader voice) is the fail line.
// The other cases are for information: LOCKED (the reader's copy path), THRU, and Returns every 100 ms (a second
// voice for 12 ms in every 100). The figures are reported beside the machine's load, because figures from a busy
// machine are provisional.

#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "spool_core/CorridorEngine.h"
#include "spool_core/SourceRing.h"
#include "spool_core/Units.h"

#include "spool_testaudio/Blocks.h"
#include "spool_testaudio/Samples.h"
#include "spool_testaudio/Signals.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <utility>
#include <vector>

using namespace spool;

namespace
{
    constexpr double kFs = 48000.0;
    constexpr std::size_t kOutputs = 480000; // 10 s at 48 kHz per run
    constexpr int kRuns = 9;

    std::uint64_t ticks(const FILETIME& t)
    {
        return (static_cast<std::uint64_t>(t.dwHighDateTime) << 32) | t.dwLowDateTime;
    }

    struct Figure
    {
        double bestPercent = 0.0; // best run: wall time per second of audio, in % of one core
        double medianPercent = 0.0;
        double nanosecondsPerSample = 0.0;
        double machineBusyPercent = 0.0;
    };

    volatile float gSink = 0.0f;

    struct Case
    {
        double speedCents = 0.0;
        bool tape = true;
        std::size_t returnEvery = 0; // a Return at the first block start after every multiple of this, 0: none
    };

    Figure measure(const Case& c)
    {
        const std::vector<float> left = testaudio::toFloat(testaudio::whiteNoise(kOutputs, 0.5, 41));
        const std::vector<float> right = testaudio::toFloat(testaudio::whiteNoise(kOutputs, 0.5, 42));
        std::vector<float> outLeft(kOutputs);
        std::vector<float> outRight(kOutputs);
        const auto blocks = testaudio::flLikeBlocks(kOutputs, kFs, [](std::size_t) { return 140.0; }, 96, 512);

        FILETIME idle0, kernel0, user0, idle1, kernel1, user1;
        GetSystemTimes(&idle0, &kernel0, &user0);
        std::vector<double> seconds;
        for (int run = 0; run < kRuns; ++run)
        {
            auto engine = std::make_unique<CorridorEngine>();
            engine->prepare(kFs, 512);
            engine->ringMailbox().offer(std::make_unique<SourceRing>(CorridorEngine::ringFramesFor(60.0, kFs)));
            DeckTransport t;
            t.playing = true;
            t.hasTempo = true;
            t.bpm = 140.0;
            t.hasPpq = true;
            DeckControls controls;
            controls.speedCents = c.speedCents;
            controls.tape = c.tape;
            std::size_t nextReturn = c.returnEvery;

            const auto t0 = std::chrono::steady_clock::now();
            std::size_t at = 0;
            for (const std::size_t size : blocks)
            {
                t.ppq = static_cast<double>(at) * 140.0 / (60.0 * kFs);
                controls.returnToRest = c.returnEvery > 0 && at >= nextReturn;
                if (controls.returnToRest)
                    nextReturn += c.returnEvery;
                engine->process(left.data() + at, right.data() + at, outLeft.data() + at, outRight.data() + at,
                                static_cast<int>(size), t, controls);
                at += size;
            }
            const auto t1 = std::chrono::steady_clock::now();
            gSink = gSink + outLeft[kOutputs / 2] + outRight[kOutputs - 1];
            seconds.push_back(std::chrono::duration<double>(t1 - t0).count());
        }
        GetSystemTimes(&idle1, &kernel1, &user1);

        const double audioSeconds = static_cast<double>(kOutputs) / kFs;
        std::sort(seconds.begin(), seconds.end());
        Figure f;
        f.bestPercent = 100.0 * seconds.front() / audioSeconds;
        f.medianPercent = 100.0 * seconds[seconds.size() / 2] / audioSeconds;
        f.nanosecondsPerSample = 1e9 * seconds.front() / static_cast<double>(kOutputs);
        const double total = static_cast<double>((ticks(kernel1) - ticks(kernel0)) + (ticks(user1) - ticks(user0)));
        const double idle = static_cast<double>(ticks(idle1) - ticks(idle0));
        f.machineBusyPercent = total > 0.0 ? 100.0 * (total - idle) / total : 0.0;
        return f;
    }

    std::string describe(const char* what, const Figure& f)
    {
        char text[320];
        std::snprintf(text, sizeof text,
                      "Deck engine, %s: best %.3f %% of one core per stereo instance at 48 kHz (median %.3f %%), "
                      "%.1f ns per sample; machine %.0f %% busy during the runs",
                      what, f.bestPercent, f.medianPercent, f.nanosecondsPerSample, f.machineBusyPercent);
        return text;
    }
}

TEST_CASE("Corridor benchmark: TAPE under 1 percent of one core at 48 kHz", "[corridor][bench]")
{
    const Figure behind = measure({units::centsFromRatio(14.0 / 15.0), true, 0});
    const Figure locked = measure({0.0, true, 0});
    const Figure thru = measure({0.0, false, 0});
    const Figure returns = measure({units::centsFromRatio(14.0 / 15.0), true, 4800});
    for (const auto& [what, figure] : {std::pair{"TAPE BEHIND at 14/15", behind}, std::pair{"TAPE LOCKED", locked},
                                       std::pair{"THRU", thru},
                                       std::pair{"TAPE at 14/15 with a Return every 100 ms", returns}})
    {
        const std::string text = describe(what, figure);
        std::printf("%s\n", text.c_str());
        WARN(text);
    }
    CHECK(behind.bestPercent < 1.0);
}
