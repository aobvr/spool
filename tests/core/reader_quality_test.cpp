// Reader tests, part 2 (T1.05): the quality rows of DESIGN 13.3 "Reader" for the 64-tap live and offline
// kernel at 48 kHz. Tones are read at exact 64.64 positions and compared with the same tone evaluated at
// those positions:
//   - the residual (everything that is not the wanted tone) at or below -100 dB for tones up to 20 kHz
//     at 150/140, with the passband flat;
//   - at 2x, content that would fold below 21 kHz rejected as in 7.2;
//   - below rate 0.8, the cutoff scale keeps images of 20 to 22 kHz content 100 dB down, 23 kHz 70 dB;
//   - with the rate (and so the cutoff) moving every sample, the error stays at the static floor.

#include "reader_test_support.h"

#include "spool_core/Fix.h"
#include "spool_core/SincReader.h"
#include "spool_core/SincTable.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <numbers>
#include <span>
#include <vector>

using namespace spool;
using namespace spool::test::reader;

namespace
{
    constexpr double kFs = 48000.0;

    struct ToneRead
    {
        std::vector<Fix> positions;
        std::vector<double> output;
    };

    // `count` outputs of a unit tone at `hz` (source Hz at 48 kHz), read at a constant rate from a
    // fractional start.
    ToneRead readTone(const SincReader& reader, double hz, double phase, double rate, std::size_t count, double start)
    {
        const auto frames = static_cast<std::size_t>(start + static_cast<double>(count) * rate) + 1000;
        const auto source = floatTone(frames, kFs, hz, phase);
        ToneRead r;
        r.positions = constantRatePositions(fromDouble(start), rate, count);
        r.output = readAt(reader, source, r.positions, rate);
        return r;
    }
}

TEST_CASE("Reader: residual at or below -100 dB for tones up to 20 kHz at 150/140", "[reader]")
{
    // 7.1: about -110 dB or better for tones up to 20 kHz at 48 kHz and r = 150/140 [R-dsp 1.3]. The
    // residual is what is left after the best fit of the wanted tone (gain and phase free), over all
    // frequencies; the gain itself must be flat.
    const SincReader reader(SincTable::live());
    const double tones[] = {100.0, 1000.0, 5000.0, 10000.0, 15000.0, 18000.0, 20000.0};
    for (const double rate : {150.0 / 140.0, 140.0 / 150.0})
        for (std::size_t i = 0; i < std::size(tones); ++i)
        {
            const double hz = tones[i];
            const double phase = 0.3 + 0.7 * static_cast<double>(i);
            const ToneRead r = readTone(reader, hz, phase, rate, 16384, 600.0 + 0.137 * static_cast<double>(i + 1));
            std::vector<std::vector<double>> regressors;
            appendToneRegressors(regressors, r.positions, kFs, hz, phase);
            const Fit fit = leastSquares(r.output, std::move(regressors));
            const double residualDb = powerDb(fit.residual);
            const double gainDb = amplitudeDb(amplitude(fit, 0));
            CAPTURE(rate, hz, residualDb, gainDb);
            CHECK(residualDb <= -100.0);
            CHECK(std::abs(gainDb) <= 0.001);
        }
}

TEST_CASE("Reader: the 128-tap print kernel through its 512-point table at 150/140", "[reader]")
{
    // Not a row of 13.3, but Print (T1.08) builds on it. 7.1 quotes about -136 dB for the 128-tap kernel,
    // which is the exact kernel's figure [R-dsp 1.3]. Read through the table of 6.12 (512 points per zero
    // crossing, linear interpolation) its floor is the table's: about -138 dB at 1 kHz, -127 dB at 10 kHz and
    // -120 dB at 15 to 20 kHz, still well past audibility. This pins that floor.
    const SincReader reader(SincTable::print());
    const double tones[] = {1000.0, 5000.0, 10000.0, 15000.0, 18000.0, 20000.0};
    for (const double rate : {150.0 / 140.0, 140.0 / 150.0})
        for (std::size_t i = 0; i < std::size(tones); ++i)
        {
            const double hz = tones[i];
            const double phase = 0.5 + 0.9 * static_cast<double>(i);
            const ToneRead r = readTone(reader, hz, phase, rate, 16384, 900.0 + 0.211 * static_cast<double>(i + 1));
            std::vector<std::vector<double>> regressors;
            appendToneRegressors(regressors, r.positions, kFs, hz, phase);
            const Fit fit = leastSquares(r.output, std::move(regressors));
            const double residualDb = powerDb(fit.residual);
            CAPTURE(rate, hz, residualDb);
            CHECK(residualDb <= -115.0);
            CHECK(std::abs(amplitudeDb(amplitude(fit, 0))) <= 0.0001);
        }
}

TEST_CASE("Reader: alias rejection at 2x as in 7.2", "[reader]")
{
    // At r = 2 the cutoff is half the source Nyquist. A source tone above 12 kHz cannot be represented: all
    // that comes out is what folds back, at |48 - 2 f| kHz.
    const SincReader reader(SincTable::live());
    constexpr double rate = 2.0;
    const auto foldedLevelDb = [&](double hz, double phase) {
        const ToneRead r = readTone(reader, hz, phase, rate, 8192, 700.31);
        return powerDb(r.output);
    };

    // Everything that would fold to 21 kHz or below is in the stopband: at least 100 dB down.
    double worst = -400.0;
    double worstHz = 0.0;
    int index = 0;
    for (double hz = 13500.0; hz < 24000.0; hz += 250.0, ++index)
    {
        const double level = foldedLevelDb(hz, 0.41 * index);
        if (level > worst)
        {
            worst = level;
            worstHz = hz;
        }
    }
    CAPTURE(worst, worstHz);
    CHECK(worst <= -100.0);

    // The transition-band aliases of 7.2: -112 dB for content landing at 21 kHz, -56 dB at 22 kHz.
    const double at21 = foldedLevelDb(13500.0, 1.1);
    const double at22 = foldedLevelDb(13000.0, 2.2);
    CAPTURE(at21, at22);
    CHECK(at21 <= -105.0);
    CHECK(at22 <= -50.0);

    // Content below the scaled cutoff still passes, flat and clean.
    for (const double hz : {100.0, 1000.0, 5000.0, 10000.0})
    {
        const ToneRead r = readTone(reader, hz, 0.9, rate, 8192, 700.31);
        std::vector<std::vector<double>> regressors;
        appendToneRegressors(regressors, r.positions, kFs, hz, 0.9);
        const Fit fit = leastSquares(r.output, std::move(regressors));
        CAPTURE(hz, powerDb(fit.residual), amplitudeDb(amplitude(fit, 0)));
        CHECK(powerDb(fit.residual) <= -100.0);
        CHECK(std::abs(amplitudeDb(amplitude(fit, 0))) <= 0.001);
    }
}

TEST_CASE("Reader: images of 20 to 22 kHz content are 100 dB down and of 23 kHz 70 dB down below rate 0.8", "[reader]")
{
    // A source component at f has its first image at fs - f, which lands at r (fs - f) in the output: in
    // the audible band below rate 0.8 for 21 to 23 kHz content at 48 kHz. With s = 0.95 the design gives
    // 130 / 104 / 102 / 74 dB for 20 / 21 / 22 / 23 kHz, with the passband flat to 20 kHz.
    const SincReader reader(SincTable::live());
    const double tones[] = {20000.0, 20500.0, 21000.0, 21500.0, 22000.0, 23000.0};
    for (const double rate : {0.79, 0.75, 0.5, 0.25})
        for (std::size_t i = 0; i < std::size(tones); ++i)
        {
            const double hz = tones[i];
            const double phase = 1.3 * static_cast<double>(i) + rate;
            const ToneRead r = readTone(reader, hz, phase, rate, 32768, 650.77);
            std::vector<std::vector<double>> regressors;
            appendToneRegressors(regressors, r.positions, kFs, hz, phase);
            appendToneRegressors(regressors, r.positions, kFs, kFs - hz);
            const Fit fit = leastSquares(r.output, std::move(regressors));
            const double wanted = amplitude(fit, 0);
            const double rejectionDb = -amplitudeDb(amplitude(fit, 2) / wanted);
            CAPTURE(rate, hz, rejectionDb, amplitudeDb(wanted));
            CHECK(rejectionDb >= (hz <= 22000.0 ? 100.0 : 70.0));
            if (hz <= 20000.0)
                CHECK(std::abs(amplitudeDb(wanted)) <= 0.001);
        }
}

TEST_CASE("Reader: the error stays at the static floor while the cutoff moves every sample", "[reader]")
{
    // Four tones up to 9 kHz, read along rate trajectories that move the cutoff every sample (through
    // unity, the 0.9 and 0.8 corners of the cutoff scale, near zero and backwards), against the same tones
    // evaluated at the integrated positions. The reader is stateless, so its error must be the static
    // error at the instantaneous rate: no worse than the worst static floor over the same rates [R-dsp 1.4].
    const SincReader reader(SincTable::live());
    const double hz[] = {220.0, 1000.0, 5000.0, 9000.0};
    const double phase[] = {0.4, 2.1, 4.4, 5.9};

    const auto errorDb = [&](std::span<const double> rates, double start) {
        const std::vector<Fix> positions = integratedPositions(fromDouble(start), rates);
        double lo = toDouble(positions[0]);
        double hi = lo;
        for (const Fix& p : positions)
        {
            lo = std::min(lo, toDouble(p));
            hi = std::max(hi, toDouble(p));
        }
        REQUIRE(lo > 200.0);
        std::vector<float> source(static_cast<std::size_t>(hi) + 400);
        for (std::size_t k = 0; k < source.size(); ++k)
        {
            double v = 0.0;
            for (int t = 0; t < 4; ++t)
                v += 0.25 * std::sin(kTwoPi * hz[t] * static_cast<double>(k) / kFs + phase[t]);
            source[k] = static_cast<float>(v);
        }
        const std::vector<double> y = readAlong(reader, source, positions, rates);
        std::vector<double> error(y.size());
        double idealPower = 0.0;
        for (std::size_t n = 0; n < y.size(); ++n)
        {
            double ideal = 0.0;
            for (int t = 0; t < 4; ++t)
                ideal += 0.25 * std::sin(kTwoPi * hz[t] * toDouble(positions[n]) / kFs + phase[t]);
            error[n] = y[n] - ideal;
            idealPower += ideal * ideal;
        }
        return powerDb(error, idealPower / static_cast<double>(y.size()));
    };

    constexpr std::size_t n = 48000;
    std::vector<double> rates(n);

    double floorDb = -400.0;
    for (const double r : {0.02, 0.25, 0.5, 0.79, 0.8, 0.85, 0.9, 0.95, 1.0, 150.0 / 140.0, 1.2, 1.5})
    {
        std::fill(rates.begin(), rates.end(), r);
        const double e = errorDb(rates, 5000.37);
        CAPTURE(r, e);
        CHECK(e <= -100.0);
        floorDb = std::max(floorDb, e);
    }

    struct Trajectory
    {
        const char* name;
        double (*rate)(double t);
        double start;
    };
    const Trajectory trajectories[] = {
        {"host tempo ramp 140 to 150 BPM in 1 s", [](double t) { return 1.0 + (10.0 / 140.0) * t; }, 5000.37},
        {"1.5 down to 0.25 in 1 s", [](double t) { return 1.5 - 1.25 * t; }, 5000.37},
        {"tape stop 150/140 to 0.02 in 1 s", [](double t) { return 150.0 / 140.0 * (1.0 - 0.98 * t); }, 5000.37},
        {"6 Hz wow of 6 %", [](double t) { return 1.0 + 0.06 * std::sin(kTwoPi * 6.0 * t); }, 5000.37},
        {"scratch through zero and backwards", [](double t) { return 1.2 * std::sin(kTwoPi * 2.0 * t); }, 30000.0},
    };
    for (const Trajectory& trajectory : trajectories)
    {
        for (std::size_t k = 0; k < n; ++k)
            rates[k] = trajectory.rate(static_cast<double>(k) / kFs);
        const double e = errorDb(rates, trajectory.start);
        CAPTURE(trajectory.name, e, floorDb);
        CHECK(e <= floorDb + 1.0);
    }
}
