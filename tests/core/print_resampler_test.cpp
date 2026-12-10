// The streaming print resampler (T1.08; DESIGN 6.8.1, 7.1, 13.3 "Print"):
//   - output frame m is the 128-tap kernel's read at m * fromDouble(rate), bit for bit the reader's own read of
//     the whole source, the source reading as zeros outside itself;
//   - the output does not depend on how the source is cut into pushes;
//   - a print of N frames has exactly outputFrames(N, rate) = ceil(N / rate) frames;
//   - unity gain (X8: never limited or normalised), DC exact;
//   - its peak is reported;
//   - speed 0 (rate exactly 1) and rates outside the parameter's range are refused.

#include "print_test_support.h"
#include "reader_test_support.h"

#include "spool_core/Fix.h"
#include "spool_core/PrintWriter.h"
#include "spool_core/SincReader.h"
#include "spool_core/SincTable.h"
#include "spool_core/Units.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <span>
#include <stdexcept>
#include <vector>

using namespace spool;
using namespace spool::print;
using namespace spool::test::print;
using spool::test::reader::amplitude;
using spool::test::reader::amplitudeDb;
using spool::test::reader::appendToneRegressors;
using spool::test::reader::constantRatePositions;
using spool::test::reader::floatTone;
using spool::test::reader::leastSquares;

namespace
{
    constexpr double kFs = 48000.0;

    const double kRates[] = {0.25, 0.5, 0.75, 0.8, 0.85, 14.0 / 15.0, 0.9, 0.999, 1.001, 15.0 / 14.0, 6.0 / 5.0,
                             28.0 / 25.0, 1.5, 2.0, 3.0, 4.0};

    // The reference: every output frame read directly from the whole source with the zero-padded span read.
    void directRead(const std::vector<float>& left, const std::vector<float>& right, double rate, std::int64_t frames,
                    std::vector<float>& outLeft, std::vector<float>& outRight)
    {
        const SincReader reader(SincTable::print());
        const StereoSpan span{left.data(), right.data(), static_cast<std::int64_t>(left.size())};
        const Fix step = fromDouble(rate);
        Fix p{};
        outLeft.resize(static_cast<std::size_t>(frames));
        outRight.resize(static_cast<std::size_t>(frames));
        for (std::int64_t m = 0; m < frames; ++m)
        {
            const StereoFrame y = reader.read(span, p, rate);
            outLeft[static_cast<std::size_t>(m)] = y.left;
            outRight[static_cast<std::size_t>(m)] = y.right;
            p = add(p, step);
        }
    }

    bool bitwiseEqual(const std::vector<float>& a, const std::vector<float>& b)
    {
        return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](float x, float y) {
                   return std::bit_cast<std::uint32_t>(x) == std::bit_cast<std::uint32_t>(y);
               });
    }
}

TEST_CASE("Print resampler: every frame is the 128-tap read of the whole source", "[print]")
{
    const auto left = floatNoise(3000, 0.5, 11);
    const auto right = floatNoise(3000, 0.5, 12);
    for (const double rate : kRates)
    {
        CAPTURE(rate);
        const MemoryPrint p = printInMemory(left, right, rate);
        std::vector<float> refLeft;
        std::vector<float> refRight;
        directRead(left, right, rate, outputFrames(3000, rate), refLeft, refRight);
        CHECK(bitwiseEqual(p.left, refLeft));
        CHECK(bitwiseEqual(p.right, refRight));
    }
}

TEST_CASE("Print resampler: the output does not depend on how the source is pushed", "[print]")
{
    const auto left = floatNoise(20000, 0.5, 21);
    const auto right = floatNoise(20000, 0.5, 22);
    const int ones[] = {1};
    const int primes[] = {7, 13, 1, 509, 2, 4099};
    const int chunks[] = {Resampler::kChunkFrames, 3, Resampler::kChunkFrames + 1};
    for (const double rate : {0.25, 14.0 / 15.0, 15.0 / 14.0, 4.0})
    {
        CAPTURE(rate);
        const MemoryPrint whole = printInMemory(left, right, rate);
        for (const auto& pieces : {std::span<const int>(ones), std::span<const int>(primes), std::span<const int>(chunks)})
        {
            const MemoryPrint cut = printInMemory(left, right, rate, pieces);
            CHECK(bitwiseEqual(cut.left, whole.left));
            CHECK(bitwiseEqual(cut.right, whole.right));
        }
    }
}

TEST_CASE("Print resampler: a print of N frames has ceil(N / rate) frames", "[print]")
{
    for (const std::int64_t n : {0, 1, 2, 63, 64, 65, 129, 1000, 4096, 48001})
    {
        const auto left = floatNoise(static_cast<std::size_t>(n), 0.5, 31);
        for (const double rate : kRates)
        {
            CAPTURE(n, rate);
            const MemoryPrint p = printInMemory(left, left, rate);
            CHECK(static_cast<std::int64_t>(p.left.size()) == outputFrames(n, rate));
            CHECK(static_cast<std::int64_t>(p.left.size())
                  == static_cast<std::int64_t>(std::ceil(static_cast<double>(n) / rate - 1e-9)));
        }
    }
}

TEST_CASE("Print resampler: unity gain for tones across the band", "[print]")
{
    const std::size_t frames = 24000;
    for (const double hz : {100.0, 1000.0, 5000.0, 10000.0})
    {
        const auto x = floatTone(frames, kFs, hz, 0.4, 0.5);
        for (const double rate : {0.5, 14.0 / 15.0, 15.0 / 14.0, 6.0 / 5.0, 2.0})
        {
            CAPTURE(hz, rate);
            const MemoryPrint p = printInMemory(x, x, rate);
            // Away from the edges, where the kernel reads the zeros around the source.
            const std::size_t margin = 600;
            const std::size_t count = p.left.size() - 2 * margin;
            std::vector<double> y(p.left.begin() + static_cast<std::ptrdiff_t>(margin),
                                  p.left.begin() + static_cast<std::ptrdiff_t>(margin + count));
            // Output m sits at m * fromDouble(rate), the positions a constant-rate map makes.
            const auto all = constantRatePositions(Fix{}, rate, margin + count);
            const std::vector<Fix> positions(all.begin() + static_cast<std::ptrdiff_t>(margin), all.end());
            std::vector<std::vector<double>> regressors;
            appendToneRegressors(regressors, positions, kFs, hz, 0.4);
            const auto fit = leastSquares(y, std::move(regressors));
            const double gainDb = amplitudeDb(amplitude(fit, 0) / 0.5);
            CAPTURE(gainDb);
            CHECK(std::abs(gainDb) < 0.001);
        }
    }
}

TEST_CASE("Print resampler: DC passes exactly", "[print]")
{
    const std::vector<float> dc(5000, 0.25f);
    for (const double rate : kRates)
    {
        CAPTURE(rate);
        const MemoryPrint p = printInMemory(dc, dc, rate);
        const auto margin = static_cast<std::size_t>(std::ceil(300.0 / rate));
        REQUIRE(p.left.size() > 2 * margin);
        for (std::size_t m = margin; m + margin < p.left.size(); ++m)
            REQUIRE(p.left[m] == 0.25f);
    }
}

TEST_CASE("Print resampler: the peak and extremes are reported", "[print]")
{
    auto left = floatNoise(10000, 0.5, 41);
    auto right = floatNoise(10000, 0.25, 42);
    left[5000] = 1.4f;   // a spike, rung by the kernel
    right[7000] = -1.3f;
    for (const double rate : {14.0 / 15.0, 15.0 / 14.0})
    {
        const MemoryPrint p = printInMemory(left, right, rate);
        float hi = 0.0f;
        float lo = 0.0f;
        for (const auto* channel : {&p.left, &p.right})
            for (const float v : *channel)
            {
                hi = std::max(hi, v);
                lo = std::min(lo, v);
            }
        CHECK(p.maxSample == hi);
        CHECK(p.minSample == lo);
        CHECK(p.peak == std::max(static_cast<double>(hi), -static_cast<double>(lo)));
        CHECK(p.peak > 1.0);
    }
}

TEST_CASE("Print resampler: mono equals one channel of the same stereo print", "[print]")
{
    const auto x = floatNoise(9000, 0.5, 51);
    const int whole[] = {9000};
    for (const double rate : {0.5, 15.0 / 14.0, 3.0})
    {
        const MemoryPrint stereo = printInMemory(x, x, rate, whole, 2);
        const MemoryPrint mono = printInMemory(x, x, rate, whole, 1);
        CHECK(bitwiseEqual(mono.left, stereo.left));
        CHECK(mono.right.empty());
        CHECK(mono.peak == stereo.peak);
    }
}

TEST_CASE("Print resampler: blocks reach the sink whole until the end, and flush hands over the rest", "[print]")
{
    const auto x = floatNoise(30000, 0.5, 61);
    Resampler resampler(15.0 / 14.0, 2, 1000);
    CollectSink sink(2);
    const float* ch[2] = {x.data(), x.data()};
    REQUIRE(resampler.push(ch, 10000, sink));
    CHECK(sink.out[0].size() % 1000 == 0);
    const auto beforeFlush = sink.out[0].size();
    REQUIRE(resampler.flush(sink));
    CHECK(sink.out[0].size() > beforeFlush);
    CHECK(static_cast<std::int64_t>(sink.out[0].size()) == resampler.framesWritten());
    const float* rest[2] = {x.data() + 10000, x.data() + 10000};
    REQUIRE(resampler.push(rest, 20000, sink));
    REQUIRE(resampler.finish(sink));
    CHECK(sink.largestWrite <= 1000);
    CHECK(resampler.finished());
    CHECK(resampler.sourceFrames() == 30000);
    CHECK(resampler.framesWritten() == outputFrames(30000, 15.0 / 14.0));

    const MemoryPrint whole = printInMemory(x, x, 15.0 / 14.0);
    CHECK(bitwiseEqual(sink.out[0], whole.left));
}

TEST_CASE("Print resampler: a sink that refuses stops the job", "[print]")
{
    class Refuse final : public FrameSink
    {
    public:
        bool write(const float* const*, int) override { return false; }
    } refuse;
    const auto x = floatNoise(50000, 0.5, 71);
    Resampler resampler(14.0 / 15.0, 2, 512);
    const float* ch[2] = {x.data(), x.data()};
    CHECK_FALSE(resampler.push(ch, 50000, refuse));
}

TEST_CASE("Print resampler: speed 0 and rates outside the range are refused", "[print]")
{
    // A speed of exactly 0 c is the rate 1 exactly: "nothing to print at 1.00x" (6.8.2 step 3).
    CHECK(units::ratioFromCents(0.0) == 1.0);
    CHECK(checkRate(units::ratioFromCents(0.0)) == RateCheck::Unity);
    CHECK(checkRate(1.0) == RateCheck::Unity);
    CHECK(checkRate(units::ratioFromCents(0.01)) == RateCheck::Ok);
    CHECK(checkRate(units::ratioFromCents(-2400.0)) == RateCheck::Ok);
    CHECK(checkRate(units::ratioFromCents(2400.0)) == RateCheck::Ok);
    CHECK(checkRate(0.25) == RateCheck::Ok);
    CHECK(checkRate(4.0) == RateCheck::Ok);
    CHECK(checkRate(std::nextafter(0.25, 0.0)) == RateCheck::OutOfRange);
    CHECK(checkRate(std::nextafter(4.0, 5.0)) == RateCheck::OutOfRange);
    CHECK(checkRate(0.0) == RateCheck::OutOfRange);
    CHECK(checkRate(-1.0) == RateCheck::OutOfRange);
    CHECK(checkRate(std::numeric_limits<double>::quiet_NaN()) == RateCheck::OutOfRange);
    CHECK(checkRate(std::numeric_limits<double>::infinity()) == RateCheck::OutOfRange);

    CHECK_THROWS_AS(Resampler(1.0, 2), std::invalid_argument);
    CHECK_THROWS_AS(Resampler(0.2, 2), std::invalid_argument);
    CHECK_THROWS_AS(Resampler(std::numeric_limits<double>::quiet_NaN(), 2), std::invalid_argument);
    CHECK_THROWS_AS(Resampler(15.0 / 14.0, 0), std::invalid_argument);
    CHECK_THROWS_AS(Resampler(15.0 / 14.0, 3), std::invalid_argument);
    CHECK_THROWS_AS(Resampler(15.0 / 14.0, 2, 0), std::invalid_argument);
}

TEST_CASE("Print resampler: the kernel's reach at the print's rates", "[print]")
{
    // W = Z max(1, rate) / s with Z = 64 (7.1), and a guard of ceil(W) + 1 each side.
    CHECK(Resampler(14.0 / 15.0, 2).halfWidth() == 64.0);
    CHECK(Resampler(14.0 / 15.0, 2).reach() == 65);
    CHECK(Resampler(0.5, 2).reach() == static_cast<int>(std::ceil(64.0 / 0.95)) + 1);
    CHECK(Resampler(2.0, 2).reach() == 129);
    CHECK(Resampler(4.0, 2).reach() == 257);
}
