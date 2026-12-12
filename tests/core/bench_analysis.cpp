// The key analysis benchmark (T3.06; DESIGN 9.7), label bench: a 3:00 stereo file at 48 kHz analysed as a worker
// meets it, in pieces of 65,536 frames mixed to mono, and the same at 96 kHz. The analysis of an export capture runs
// beside the print writer and must not fall behind it for long: the print of 3:00 takes 1.25 to 1.63 s of one core
// (T1.08), about 110 to 145 times real time. The fail line is 30 times real time (6 s of the thread's CPU); the
// figure is the best of three runs, with the machine's busy share beside it, because figures from a busy machine
// are provisional.

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "analysis_test_support.h"

#include "spool_core/Analysis.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdint>
#include <vector>

namespace
{
    namespace an = spool::analysis;
    namespace keys = spool::keys;
    namespace ta = spool::test::analysis;

    constexpr int kPiece = 65536;
    constexpr int kRuns = 3;

    std::uint64_t ticks(const FILETIME& t)
    {
        return (static_cast<std::uint64_t>(t.dwHighDateTime) << 32) | t.dwLowDateTime;
    }

    double threadSeconds()
    {
        FILETIME created{};
        FILETIME exited{};
        FILETIME kernel{};
        FILETIME user{};
        GetThreadTimes(GetCurrentThread(), &created, &exited, &kernel, &user);
        return static_cast<double>(ticks(kernel) + ticks(user)) * 1e-7;
    }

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

    // 3:00 of a chord progression in A minor, both channels the same (made once, outside the timed part).
    std::vector<float> threeMinutes(double fs)
    {
        ta::ProgressionOptions o;
        o.bars = 90;  // 90 bars of 2 s
        o.harmonics = 6;
        auto x = ta::progression(fs, keys::Key{9, keys::Mode::Minor}, o);
        x.resize(static_cast<std::size_t>(180.0 * fs));
        return x;
    }
}

TEST_CASE("Analysis benchmark: the key of a 3:00 stereo file", "[analysis]")
{
    for (const double fs : {48000.0, 96000.0})
    {
        const std::vector<float> x = threeMinutes(fs);
        double best = 1e9;
        double busy = 0.0;
        for (int run = 0; run < kRuns; ++run)
        {
            const Load before = Load::now();
            const double cpu0 = threadSeconds();
            an::KeyAnalyzer analyzer(fs);
            for (std::size_t at = 0; at < x.size(); at += kPiece)
            {
                const auto n = std::min<std::size_t>(kPiece, x.size() - at);
                const float* lr[2] = {x.data() + at, x.data() + at};
                analyzer.push(lr, 2, n);
            }
            const an::KeyResult r = analyzer.result();
            const double cpu = threadSeconds() - cpu0;
            busy = std::max(busy, Load::now().busySince(before));
            best = std::min(best, cpu);
            CHECK(r.best.key == keys::Key{9, keys::Mode::Minor});
        }
        WARN("key analysis of 3:00 stereo at " << fs << " Hz: " << best << " s of the thread's CPU, " << 180.0 / best
                                                << "x real time (machine up to " << busy * 100.0 << " % busy during the runs)");
        CHECK(best < 6.0);
    }
}
