// The loop slip benchmark (T3.02; DESIGN 7.6), label bench: process() on FL's looping transport at 48 kHz, PRIMING for
// the first pass and then LOOP with checked splices. 7.6 budgets "Deck, TAPE: under 1 % of one core; two voices only
// during a crossfade; one correlation search per splice (about 0.6 M multiply-adds)". The fail line is LOOP at 15/14
// over a run, splices included. The longest single block is reported too: it holds a splice's placement and search,
// which happen at one sample. Figures from a busy machine are provisional, so the machine's load is reported beside them.

#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "loop_slip_support.h"

#include "spool_core/CorridorEngine.h"
#include "spool_core/SourceRing.h"
#include "spool_core/Units.h"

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
using namespace spool::test::slip;

namespace
{
    constexpr int kRuns = 5;

    std::uint64_t ticks(const FILETIME& t)
    {
        return (static_cast<std::uint64_t>(t.dwHighDateTime) << 32) | t.dwLowDateTime;
    }

    struct Figure
    {
        double bestPercent = 0.0;    // best run: wall time per second of audio, in % of one core
        double medianPercent = 0.0;
        double worstBlockUs = 0.0;   // the longest single block of the best run, in microseconds
        double machineBusyPercent = 0.0;
        std::uint64_t splices = 0;
    };

    volatile float gSink = 0.0f;

    Figure measure(double ratio, double audioSeconds)
    {
        LoopHost host;
        host.total = seconds(audioSeconds);
        const ClipAudio clip(host, 0.25, 51);
        const std::vector<spool::test::loop::Block> blocks = host.blocks();
        std::vector<float> input(static_cast<std::size_t>(host.total));
        for (std::int64_t n = 0; n < host.total; ++n)
            input[static_cast<std::size_t>(n)] = clip(n);
        std::vector<float> outLeft(static_cast<std::size_t>(host.total));
        std::vector<float> outRight(static_cast<std::size_t>(host.total));

        FILETIME idle0, kernel0, user0, idle1, kernel1, user1;
        GetSystemTimes(&idle0, &kernel0, &user0);
        std::vector<std::pair<double, double>> runs; // whole run, longest block
        std::uint64_t splices = 0;
        for (int run = 0; run < kRuns; ++run)
        {
            auto engine = std::make_unique<CorridorEngine>();
            engine->prepare(kFs, 1024);
            engine->ringMailbox().offer(std::make_unique<SourceRing>(CorridorEngine::ringFramesFor(60.0, kFs)));
            DeckControls controls;
            controls.speedCents = units::centsFromRatio(ratio);
            controls.tape = true;
            double longest = 0.0;
            const auto t0 = std::chrono::steady_clock::now();
            for (const spool::test::loop::Block& b : blocks)
            {
                const DeckTransport t = transportOf(b.host);
                const float* in = input.data() + b.w0;
                const auto s0 = std::chrono::steady_clock::now();
                engine->process(in, in, outLeft.data() + b.w0, outRight.data() + b.w0, b.frames, t, controls);
                longest = std::max(longest, std::chrono::duration<double>(std::chrono::steady_clock::now() - s0).count());
            }
            const auto t1 = std::chrono::steady_clock::now();
            gSink = gSink + outLeft[outLeft.size() / 2] + outRight.back();
            runs.emplace_back(std::chrono::duration<double>(t1 - t0).count(), longest);
            splices = engine->status().splices;
        }
        GetSystemTimes(&idle1, &kernel1, &user1);

        std::sort(runs.begin(), runs.end());
        Figure f;
        f.bestPercent = 100.0 * runs.front().first / audioSeconds;
        f.medianPercent = 100.0 * runs[runs.size() / 2].first / audioSeconds;
        f.worstBlockUs = 1e6 * runs.front().second;
        const double total = static_cast<double>((ticks(kernel1) - ticks(kernel0)) + (ticks(user1) - ticks(user0)));
        const double idle = static_cast<double>(ticks(idle1) - ticks(idle0));
        f.machineBusyPercent = total > 0.0 ? 100.0 * (total - idle) / total : 0.0;
        f.splices = splices;
        return f;
    }

    std::string describe(const char* what, const Figure& f)
    {
        char text[400];
        std::snprintf(text, sizeof text,
                      "Deck engine, %s: best %.3f %% of one core per stereo instance at 48 kHz (median %.3f %%), "
                      "%llu splices a run, longest block %.0f us; machine %.0f %% busy during the runs",
                      what, f.bestPercent, f.medianPercent, static_cast<unsigned long long>(f.splices), f.worstBlockUs,
                      f.machineBusyPercent);
        return text;
    }
}

TEST_CASE("Loop slip benchmark: LOOP under 1 percent of one core at 48 kHz", "[loopslip][bench]")
{
    const Figure up = measure(15.0 / 14.0, 52.0);
    const Figure fast = measure(2.0, 20.0);
    const Figure down = measure(14.0 / 15.0, 56.0);
    for (const auto& [what, figure] : {std::pair{"LOOP at 15/14, 1 bar at 140 BPM", up},
                                       std::pair{"LOOP at 2x, 1 bar at 140 BPM", fast},
                                       std::pair{"LOOP at 14/15, 1 bar at 140 BPM", down}})
    {
        const std::string text = describe(what, figure);
        std::printf("%s\n", text.c_str());
        WARN(text);
    }
    CHECK(up.splices >= 3);
    CHECK(up.bestPercent < 1.0);
}
