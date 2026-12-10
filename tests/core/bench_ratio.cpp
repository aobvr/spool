// The ratio pipeline benchmark (T1.06; DESIGN 7.6), label bench: the per-sample cost of the control knots, the
// glide and the rate, which both plugins pay on every sample. The Host engine as a whole has 1 % of one core
// per instance at 48 kHz (7.6); the pipeline must stay a small part of it, so a quarter of that budget is the
// fail line here. The figures are reported beside the machine's load, because figures from a busy machine
// are provisional.
//
// Three cases, 10 s of output per run, best of several runs:
//   - gliding: a tempo ramp on FL-like blocks, so every sample interpolates, glides and computes 2^(c / 1200).
//     This is the case with the fail line;
//   - settled: a constant control, where the rate of the settled c is reused;
//   - one-sample blocks: a knot added on every sample (the most knots the pipeline ever sees). This one also
//     times a call per block, so it is reported for information only.

#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "spool_core/RatioPipeline.h"
#include "spool_testaudio/Blocks.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <span>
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
        double bestPercent = 0.0; // best run: CPU time per second of audio, in % of one core
        double medianPercent = 0.0;
        double nanosecondsPerSample = 0.0;
        double machineBusyPercent = 0.0;
    };

    volatile double gSink = 0.0;

    // Runs the pipeline over the blocks, a knot of valueAt(first sample) per block, kRuns times.
    Figure measure(const std::vector<std::size_t>& blocks, const std::function<double(std::size_t)>& valueAt)
    {
        // The knot values are computed before the clock starts: the benchmark is the pipeline, not std::log2.
        std::vector<double> knots;
        knots.reserve(blocks.size());
        std::size_t n0 = 0;
        for (const std::size_t size : blocks)
        {
            knots.push_back(valueAt(n0));
            n0 += size;
        }
        std::vector<double> rates(kOutputs);

        FILETIME idle0, kernel0, user0, idle1, kernel1, user1;
        GetSystemTimes(&idle0, &kernel0, &user0);
        std::vector<double> seconds;
        for (int run = 0; run < kRuns; ++run)
        {
            RatioPipeline pipeline;
            pipeline.prepare(kFs, 512);
            const auto t0 = std::chrono::steady_clock::now();
            std::size_t at = 0;
            for (std::size_t b = 0; b < blocks.size(); ++b)
            {
                pipeline.addKnot(knots[b]);
                pipeline.process(std::span<double>(rates.data() + at, blocks[b]));
                at += blocks[b];
            }
            const auto t1 = std::chrono::steady_clock::now();
            double sum = 0.0;
            for (const double r : rates)
                sum += r;
            gSink = gSink + sum;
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
                      "ratio pipeline, %s: best %.4f %% of one core at 48 kHz (median %.4f %%), %.1f ns per sample; "
                      "machine %.0f %% busy during the runs",
                      what, f.bestPercent, f.medianPercent, f.nanosecondsPerSample, f.machineBusyPercent);
        return text;
    }

    double rampCents(std::size_t n)
    {
        // 140 -> 150 BPM over the 10 s, in TEMPO lock against 140.
        return 1200.0 * std::log2(1.0 + (10.0 / 140.0) * static_cast<double>(n) / static_cast<double>(kOutputs));
    }

    double rampTempo(std::size_t n)
    {
        return 140.0 + 10.0 * static_cast<double>(n) / static_cast<double>(kOutputs);
    }
}

TEST_CASE("Ratio pipeline benchmark: under a quarter of the Host engine's 1 percent at 48 kHz", "[ratio][bench]")
{
    const Figure gliding = measure(testaudio::flLikeBlocks(kOutputs, kFs, rampTempo, 96, 512), rampCents);
    const Figure settled = measure(testaudio::flLikeBlocks(kOutputs, kFs, rampTempo, 96, 512),
                                   [](std::size_t) { return 119.44; });
    const Figure oneSample = measure(testaudio::fixedBlocks(kOutputs, 1), rampCents);
    for (const auto& [what, figure] : {std::pair{"gliding on FL-like blocks", gliding},
                                       std::pair{"settled", settled},
                                       std::pair{"one-sample blocks", oneSample}})
    {
        const std::string text = describe(what, figure);
        std::printf("%s\n", text.c_str());
        WARN(text);
    }
    CHECK(gliding.bestPercent < 0.25);
}
