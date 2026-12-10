// The print benchmark (T1.08; DESIGN 7.6 "Print", 13.3 "Benchmark: print speed"), label bench: a 3:00 stereo
// print at 48 kHz streamed through the 128-tap resampler into a float32 file, at 15/14 and at 14/15, and the
// true-peak pass a file costs when it is loaded. 7.6 counts 2.21 G and 2.37 G multiply-adds for the two prints,
// "a few seconds of one worker"; the fail line is 10 s of the thread's CPU time for one print. The figures are the
// best of three runs, as CPU time on the print thread and as a multiple of real time, with the machine's busy
// share beside them, because figures from a busy machine are provisional.

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "print_test_support.h"

#include "spool_core/PrintWriter.h"
#include "spool_core/TruePeak.h"
#include "spool_core/Units.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <vector>

using namespace spool;
using namespace spool::print;
using namespace spool::test::print;

namespace
{
    constexpr std::int64_t kFrames = 180 * 48000;
    constexpr int kPiece = 65536;
    constexpr int kRuns = 3;

    std::uint64_t ticks(const FILETIME& t)
    {
        return (static_cast<std::uint64_t>(t.dwHighDateTime) << 32) | t.dwLowDateTime;
    }

    // This thread's CPU time in seconds.
    double threadSeconds()
    {
        FILETIME created{};
        FILETIME exited{};
        FILETIME kernel{};
        FILETIME user{};
        GetThreadTimes(GetCurrentThread(), &created, &exited, &kernel, &user);
        return static_cast<double>(ticks(kernel) + ticks(user)) * 1e-7;
    }

    // The machine's busy share between two GetSystemTimes samples.
    struct Load
    {
        std::uint64_t idle = 0;
        std::uint64_t total = 0;

        static Load now()
        {
            FILETIME idle{};
            FILETIME kernel{};
            FILETIME user{};
            GetSystemTimes(&idle, &kernel, &user);
            return {ticks(idle), ticks(kernel) + ticks(user)};
        }

        double busySince(const Load& before) const
        {
            const double total0 = static_cast<double>(total - before.total);
            return total0 > 0.0 ? 1.0 - static_cast<double>(idle - before.idle) / total0 : 0.0;
        }
    };

    struct Pieces
    {
        std::vector<std::vector<float>> left;
        std::vector<std::vector<float>> right;
    };

    // 3:00 of noise, as the pieces a decoder would hand over (made once, outside the timed part).
    const Pieces& source()
    {
        static const Pieces pieces = [] {
            Pieces p;
            std::uint64_t seed = 1;
            for (std::int64_t at = 0; at < kFrames; at += kPiece)
            {
                const auto n = static_cast<std::size_t>(std::min<std::int64_t>(kPiece, kFrames - at));
                p.left.push_back(floatNoise(n, 0.5, seed++));
                p.right.push_back(floatNoise(n, 0.5, seed++));
            }
            return p;
        }();
        return pieces;
    }
}

TEST_CASE("Print benchmark: a 3:00 stereo print in each direction", "[print]")
{
    const auto dir = freshScratch("bench");
    const Pieces& pieces = source();
    for (const double cents : {units::centsFromRatio(15.0 / 14.0), units::centsFromRatio(14.0 / 15.0)})
    {
        const double rate = units::ratioFromCents(cents);
        double best = 1e9;
        double busy = 0.0;
        for (int run = 0; run < kRuns; ++run)
        {
            const Load before = Load::now();
            const double cpu0 = threadSeconds();
            Resampler resampler(rate, 2);
            PrintFile file;
            REQUIRE(file.open(dir, "bench", {48000, 2, SampleFormat::Float32, 1.0}));
            for (std::size_t i = 0; i < pieces.left.size(); ++i)
            {
                const float* ch[2] = {pieces.left[i].data(), pieces.right[i].data()};
                REQUIRE(resampler.push(ch, static_cast<int>(pieces.left[i].size()), file));
            }
            REQUIRE(resampler.finish(file));
            REQUIRE(file.finish());
            const double cpu = threadSeconds() - cpu0;
            busy = std::max(busy, Load::now().busySince(before));
            if (cpu < best)
                best = cpu;
            std::filesystem::remove(file.finalPath());
        }
        WARN("print of 3:00 stereo at 48 kHz, rate " << rate << ": " << best << " s of the thread's CPU, "
                                                      << 180.0 / best << "x real time (machine up to " << busy * 100.0
                                                      << " % busy during the runs)");
        CHECK(best < 10.0);
    }
}

TEST_CASE("Print benchmark: the true-peak pass of a 3:00 stereo file", "[print]")
{
    const Pieces& pieces = source();
    double best = 1e9;
    for (int run = 0; run < kRuns; ++run)
    {
        const double cpu0 = threadSeconds();
        TruePeakMeter meter(2);
        for (std::size_t i = 0; i < pieces.left.size(); ++i)
        {
            const float* ch[2] = {pieces.left[i].data(), pieces.right[i].data()};
            meter.process(ch, static_cast<int>(pieces.left[i].size()));
        }
        meter.finish();
        best = std::min(best, threadSeconds() - cpu0);
        CHECK(meter.truePeak() >= meter.samplePeak());
    }
    WARN("true-peak pass of 3:00 stereo at 48 kHz: " << best << " s of the thread's CPU");
    CHECK(best < 10.0);
}
