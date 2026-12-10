// The reader benchmark (T1.05; DESIGN 7.6 and 13.3 "Benchmark"), label bench: the 64-tap reader must use
// under 1 % of one core per stereo voice at 48 kHz at r = 1.12, and fails otherwise. The other rates, the
// 128-tap print kernel (through its 4000-point table) and the time and memory each table takes to build are
// reported for information.
//
// One stereo voice is one read per output sample at its own 64.64 position, through the pointer interface
// a ring uses, with the position advanced by an exact 64.64 add per sample as a time map does. Each figure
// is the best of several runs of 10 s of output, as CPU time per second of audio: the best run is the one
// least disturbed by other work. The machine's load during the runs is reported beside the figures,
// because figures from a busy machine are provisional.

#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "spool_core/Fix.h"
#include "spool_core/SincReader.h"
#include "spool_core/SincTable.h"
#include "spool_testaudio/Samples.h"
#include "spool_testaudio/Signals.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

using namespace spool;

namespace
{
    constexpr double kFs = 48000.0;
    constexpr std::size_t kOutputs = 480000; // 10 s at 48 kHz per run
    constexpr int kRuns = 9;
    constexpr std::size_t kSourceFrames = std::size_t{1} << 20;
    constexpr double kStart = 300.37; // a fractional start: every read is a real interpolation

    struct Source
    {
        std::vector<float> left;
        std::vector<float> right;
    };

    const Source& noise()
    {
        static const Source source = [] {
            Source s;
            const auto l = testaudio::whiteNoise(kSourceFrames, 0.5, 1);
            const auto r = testaudio::whiteNoise(kSourceFrames, 0.5, 2);
            s.left = testaudio::toFloat(l);
            s.right = testaudio::toFloat(r);
            return s;
        }();
        return source;
    }

    std::uint64_t ticks(const FILETIME& t)
    {
        return (static_cast<std::uint64_t>(t.dwHighDateTime) << 32) | t.dwLowDateTime;
    }

    struct Figure
    {
        double bestPercent = 0.0;   // best run: CPU time per second of audio, in % of one core
        double medianPercent = 0.0;
        double threadPercent = 0.0; // the thread's own CPU time over all runs (GetThreadTimes)
        double machineBusyPercent = 0.0;
    };

    volatile double gSink = 0.0;

    Figure measure(const SincReader& reader, double rate)
    {
        const Source& source = noise();
        REQUIRE(kStart + static_cast<double>(kOutputs) * rate + reader.maxHalfWidth() + 2.0
                < static_cast<double>(kSourceFrames));
        const Fix step = fromDouble(rate);

        FILETIME idle0, kernel0, user0, idle1, kernel1, user1;
        FILETIME created, exited, threadKernel0, threadUser0, threadKernel1, threadUser1;
        GetSystemTimes(&idle0, &kernel0, &user0);
        GetThreadTimes(GetCurrentThread(), &created, &exited, &threadKernel0, &threadUser0);

        std::vector<double> seconds;
        for (int run = 0; run < kRuns; ++run)
        {
            Fix p = fromDouble(kStart);
            double sum = 0.0;
            const auto t0 = std::chrono::steady_clock::now();
            for (std::size_t n = 0; n < kOutputs; ++n)
            {
                const auto at = static_cast<std::size_t>(p.i);
                const StereoFrame frame = reader.read(source.left.data() + at, source.right.data() + at, p.f, rate);
                sum += static_cast<double>(frame.left) + static_cast<double>(frame.right);
                p = add(p, step);
            }
            const auto t1 = std::chrono::steady_clock::now();
            gSink = gSink + sum;
            seconds.push_back(std::chrono::duration<double>(t1 - t0).count());
        }

        GetThreadTimes(GetCurrentThread(), &created, &exited, &threadKernel1, &threadUser1);
        GetSystemTimes(&idle1, &kernel1, &user1);

        const double audioSeconds = static_cast<double>(kOutputs) / kFs;
        std::sort(seconds.begin(), seconds.end());
        Figure f;
        f.bestPercent = 100.0 * seconds.front() / audioSeconds;
        f.medianPercent = 100.0 * seconds[seconds.size() / 2] / audioSeconds;
        const double threadSeconds = 1e-7 * static_cast<double>((ticks(threadKernel1) - ticks(threadKernel0))
                                                                + (ticks(threadUser1) - ticks(threadUser0)));
        f.threadPercent = 100.0 * threadSeconds / (audioSeconds * kRuns);
        const double total = static_cast<double>((ticks(kernel1) - ticks(kernel0)) + (ticks(user1) - ticks(user0)));
        const double idle = static_cast<double>(ticks(idle1) - ticks(idle0));
        f.machineBusyPercent = total > 0.0 ? 100.0 * (total - idle) / total : 0.0;
        return f;
    }

    std::string describe(const char* what, double rate, const Figure& f)
    {
        char text[320];
        std::snprintf(text, sizeof text,
                      "%s at r = %.4f: best %.3f %% of one core per stereo voice at 48 kHz (median %.3f %%, "
                      "thread CPU %.3f %%), %.0fx real time; machine %.0f %% busy during the runs",
                      what, rate, f.bestPercent, f.medianPercent, f.threadPercent, 100.0 / f.bestPercent,
                      f.machineBusyPercent);
        return text;
    }
}

TEST_CASE("Reader benchmark: the 64-tap reader under 1 percent of one core per stereo voice at 48 kHz at rate 1.12", "[reader][bench]")
{
    const SincReader live(SincTable::live());
    const Figure f = measure(live, 1.12);
    const std::string text = describe("64-tap reader", 1.12, f);
    std::printf("%s\n", text.c_str());
    WARN(text);
    CHECK(f.bestPercent < 1.0);
}

TEST_CASE("Reader benchmark: other rates and the 128-tap print kernel", "[reader][bench]")
{
    const SincReader live(SincTable::live());
    for (const double rate : {150.0 / 140.0, 1.0, 140.0 / 150.0, 0.75, 2.0})
    {
        const std::string text = describe("64-tap reader", rate, measure(live, rate));
        std::printf("%s\n", text.c_str());
        WARN(text);
    }

    // Print: a 3:00 stereo master at 48 kHz is 8,640,000 source frames, so ceil(N / rho) outputs.
    const SincReader print(SincTable::print());
    for (const double rate : {15.0 / 14.0, 14.0 / 15.0})
    {
        const Figure f = measure(print, rate);
        const double outputs = 8640000.0 / rate;
        const double printSeconds = f.bestPercent / 100.0 * outputs / kFs;
        char text[160];
        std::snprintf(text, sizeof text, "; a 3:00 print at this rate takes %.2f s of one core", printSeconds);
        const std::string line = describe("128-tap print kernel", rate, f) + text;
        std::printf("%s\n", line.c_str());
        WARN(line);
        CHECK(printSeconds > 0.0);
    }
}

TEST_CASE("Reader benchmark: building the live and the print table", "[reader][bench]")
{
    // SincTable::live() and print() build their tables on first use, which is never on an audio thread
    // (SincTable.h): the Deck's engine fetches live() in its constructor, and a print resampler fetches print()
    // on the print worker. Fresh tables of the same two kernels are timed here, best of 5, with the memory each
    // holds. The fail line, a quarter of a second, only catches a build gone badly wrong.
    struct Kernel
    {
        const char* name;
        int zeroCrossings;
        double attenuationDb;
        int points;
    };
    for (const Kernel& k : {Kernel{"live", 32, 100.0, SincTable::kLivePointsPerZeroCrossing},
                            Kernel{"print", 64, 120.0, SincTable::kPrintPointsPerZeroCrossing}})
    {
        double best = 1e9;
        std::size_t bytes = 0;
        for (int run = 0; run < 5; ++run)
        {
            const auto t0 = std::chrono::steady_clock::now();
            const SincTable table(k.zeroCrossings, k.attenuationDb, k.points);
            const auto t1 = std::chrono::steady_clock::now();
            best = std::min(best, std::chrono::duration<double>(t1 - t0).count());
            bytes = table.size() * sizeof(float);
        }
        char text[240];
        std::snprintf(text, sizeof text,
                      "%s table (%d taps, %d points per zero crossing): built in %.1f ms (best of 5), holds %zu bytes "
                      "(%.2f MiB)",
                      k.name, 2 * k.zeroCrossings, k.points, 1000.0 * best, bytes,
                      static_cast<double>(bytes) / 1048576.0);
        std::printf("%s\n", text);
        WARN(text);
        CHECK(best < 0.25);
    }
}
