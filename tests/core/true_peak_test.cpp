// The true-peak meter of a print's source (T1.08; DESIGN 6.8.2, 6.8.5): 4x oversampling, so the Print panel
// shows the inter-sample peaks a resample turns into sample peaks (4.4).

#include "alloc_counter.h"

#include "spool_core/TruePeak.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <stdexcept>
#include <vector>

using namespace spool;

namespace
{
    constexpr double kFs = 48000.0;
    constexpr double kTwoPi = 2.0 * std::numbers::pi;

    // A tone under 100 ms raised-cosine fades. A tone that starts or stops at full level has a band-limited
    // reconstruction that rings past its amplitude at the edges (Gibbs): a real true peak, but not the tone's.
    std::vector<float> tone(std::size_t frames, double hz, double amplitude, double phase)
    {
        constexpr std::size_t fade = 4800;
        std::vector<float> x(frames);
        for (std::size_t n = 0; n < frames; ++n)
        {
            const std::size_t edge = std::min(n, frames - 1 - n);
            const double gain = edge >= fade ? 1.0 : 0.5 - 0.5 * std::cos(std::numbers::pi * static_cast<double>(edge) / fade);
            x[n] = static_cast<float>(gain * amplitude * std::sin(kTwoPi * hz * static_cast<double>(n) / kFs + phase));
        }
        return x;
    }

    double db(double ratio)
    {
        return 20.0 * std::log10(ratio);
    }

    struct Peaks
    {
        double sample;
        double truePeak;
    };

    Peaks measure(const std::vector<float>& left, const std::vector<float>& right, int block)
    {
        TruePeakMeter meter(2);
        for (std::size_t at = 0; at < left.size(); at += static_cast<std::size_t>(block))
        {
            const auto n = static_cast<int>(std::min<std::size_t>(static_cast<std::size_t>(block), left.size() - at));
            const float* ch[2] = {left.data() + at, right.data() + at};
            meter.process(ch, n);
        }
        meter.finish();
        return {meter.samplePeak(), meter.truePeak()};
    }
}

TEST_CASE("True peak: a quarter-rate tone whose samples miss its crests", "[print]")
{
    // sin(pi n / 2 + pi / 4): every sample is +/-0.7071 of the amplitude; the crests fall half-way between.
    const auto x = tone(48000, kFs / 4.0, 0.5, std::numbers::pi / 4.0);
    const Peaks p = measure(x, x, 4096);
    CHECK(std::abs(p.sample - 0.5 * std::sqrt(0.5)) < 1e-6);

    // The same tone starting at full level: its reconstruction rings above 0.5 at the start, and the meter says so.
    std::vector<float> abrupt(4800);
    for (std::size_t n = 0; n < abrupt.size(); ++n)
        abrupt[n] = static_cast<float>(0.5 * std::sin(std::numbers::pi * static_cast<double>(n) / 2.0 + std::numbers::pi / 4.0));
    CHECK(measure(abrupt, abrupt, 4800).truePeak > 0.5 * 1.005);
    CAPTURE(db(p.truePeak / 0.5));
    CHECK(std::abs(db(p.truePeak / 0.5)) < 0.01);
}

TEST_CASE("True peak: tones across the band read within the 4x bound", "[print]")
{
    for (const double hz : {100.0, 997.0, 5000.0, 12000.0, 18000.0, 20000.0})
    {
        const auto x = tone(96000, hz, 0.8, 0.3);
        const Peaks p = measure(x, x, 1000);
        // A 4x grid can miss a crest by an eighth of a period of the oversampled rate: cos(pi f / (4 fs)).
        const double worst = db(std::cos(std::numbers::pi * hz / (4.0 * kFs)));
        CAPTURE(hz, db(p.truePeak / 0.8), worst);
        CHECK(db(p.truePeak / 0.8) <= 0.01);
        CHECK(db(p.truePeak / 0.8) >= worst - 0.01);
        CHECK(p.truePeak >= p.sample);
    }
}

TEST_CASE("True peak: the larger channel, whatever the block sizes", "[print]")
{
    const auto quiet = tone(20000, 1000.0, 0.25, 0.0);
    const auto loud = tone(20000, kFs / 4.0, 0.9, std::numbers::pi / 4.0);
    const Peaks whole = measure(quiet, loud, 20000);
    const Peaks single = measure(quiet, loud, 1);
    const Peaks odd = measure(quiet, loud, 37);
    CHECK(whole.sample == single.sample);
    CHECK(whole.truePeak == single.truePeak);
    CHECK(whole.truePeak == odd.truePeak);
    CHECK(std::abs(db(whole.truePeak / 0.9)) < 0.01);
}

TEST_CASE("True peak: a crest in the last frames is found by finish", "[print]")
{
    // Silence, then the last two samples of a quarter-rate crest: +0.6, +0.6, whose crest lies between them.
    std::vector<float> x(1000, 0.0f);
    x[998] = 0.6f;
    x[999] = 0.6f;
    const Peaks p = measure(x, x, 1000);
    CHECK(p.sample == static_cast<double>(0.6f));
    CHECK(p.truePeak > 0.6);
}

TEST_CASE("True peak: silence reads 0 and no channels is refused", "[print]")
{
    const std::vector<float> zeros(5000, 0.0f);
    const Peaks p = measure(zeros, zeros, 512);
    CHECK(p.sample == 0.0);
    CHECK(p.truePeak == 0.0);
    CHECK_THROWS_AS(TruePeakMeter(0), std::invalid_argument);
}

TEST_CASE("True peak: process, finish and reset allocate nothing after construction", "[print][realtime]")
{
    // TruePeak.h promises it: the meter's work buffer is sized when it is made, and longer blocks are taken in
    // pieces of 4096 frames, so no block size makes it grow. The blocks include one sample, odd sizes, both sides
    // of a piece, a decoder's 65,536 frames (PrintService's) and the whole source at once.
    const auto left = tone(200000, 997.0, 0.5, 0.2);
    const auto right = tone(200000, kFs / 4.0, 0.9, std::numbers::pi / 4.0);
    const Peaks reference = measure(left, right, 200000);

    TruePeakMeter meter(2);
    std::vector<Peaks> got;
    got.reserve(8);
    std::uint64_t allocations = 0;
    for (const int block : {1, 37, 4096, 4097, 65536, 200000})
    {
        spool::test::AllocationCounter counter;
        meter.reset();
        for (std::size_t at = 0; at < left.size(); at += static_cast<std::size_t>(block))
        {
            const auto n = static_cast<int>(std::min<std::size_t>(static_cast<std::size_t>(block), left.size() - at));
            const float* ch[2] = {left.data() + at, right.data() + at};
            meter.process(ch, n);
        }
        meter.finish();
        allocations += counter.allocations();
        got.push_back({meter.samplePeak(), meter.truePeak()});
    }
    CHECK(allocations == 0);
    // The pieces change nothing: every block size reads the same peaks, bit for bit.
    for (const Peaks& p : got)
    {
        CHECK(p.sample == reference.sample);
        CHECK(p.truePeak == reference.truePeak);
    }
}
