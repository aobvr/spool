// DESIGN 9.3 steps 2 and 3 (T3.06): the short-time spectrum and its peaks. The FFT against a direct DFT; the frame
// sizes per rate; each peak's frequency within 0.1 c across the band at 44.1, 48 and 96 kHz (the power-scaled
// parabola; a parabola on the log magnitude is up to 1.6 c off at 110 Hz); the band edges, the 60 dB range and the
// floor.

#include "spool_core/Analysis.h"

#include "analysis_test_support.h"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <complex>
#include <format>
#include <limits>
#include <numbers>
#include <vector>

namespace
{
    namespace an = spool::analysis;
    namespace ta = spool::test::analysis;

    double centsBetween(double a, double b)
    {
        return 1200.0 * std::log2(a / b);
    }

    // The peak nearest to `hz`, or nothing.
    const an::Peak* nearestPeak(const std::vector<an::Peak>& peaks, double hz)
    {
        const an::Peak* best = nullptr;
        for (const auto& p : peaks)
            if (best == nullptr || std::abs(p.hz - hz) < std::abs(best->hz - hz))
                best = &p;
        return best;
    }

    std::vector<an::Peak> peaksOf(an::SpectrumAnalyser& analyser, const std::vector<float>& x)
    {
        std::vector<an::Peak> peaks;
        analyser.peaks(x.data(), peaks);
        return peaks;
    }
}

TEST_CASE("analysis: frame sizes per rate (9.3 step 2)", "[analysis]")
{
    const struct
    {
        double rate;
        int size;
        int hop;
    } cases[] = {
        {44100.0, 8192, 2048}, {48000.0, 8192, 2048}, {88200.0, 16384, 4096}, {96000.0, 16384, 4096},
        {176400.0, 32768, 8192}, {192000.0, 32768, 8192}, {22050.0, 4096, 1024}, {32000.0, 8192, 2048},
    };
    for (const auto& c : cases)
    {
        INFO(c.rate);
        const an::StftSetup s = an::stftSetupFor(c.rate);
        CHECK(s.fftSize == c.size);
        CHECK(s.hop == c.hop);
    }
    for (const double bad : {0.0, -48000.0, std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity()})
    {
        const an::StftSetup s = an::stftSetupFor(bad);
        CHECK(s.fftSize == 8192);
        CHECK(s.hop == 2048);
    }
}

TEST_CASE("analysis: the real FFT equals a direct DFT", "[analysis]")
{
    for (const int n : {4, 8, 64, 1024})
    {
        INFO(n);
        ta::Random random{static_cast<std::uint64_t>(n)};
        std::vector<double> x(static_cast<std::size_t>(n));
        for (auto& v : x)
            v = 2.0 * random.next() - 1.0;

        an::RealFft fft(n);
        REQUIRE(fft.size() == n);
        std::vector<std::complex<double>> bins(static_cast<std::size_t>(n / 2 + 1));
        fft.transform(x.data(), bins.data());

        double worst = 0.0;
        for (int k = 0; k <= n / 2; ++k)
        {
            std::complex<double> direct = 0.0;
            for (int t = 0; t < n; ++t)
                direct += x[static_cast<std::size_t>(t)] * std::polar(1.0, -2.0 * std::numbers::pi * k * t / n);
            worst = std::max(worst, std::abs(direct - bins[static_cast<std::size_t>(k)]));
        }
        CHECK(worst < 1e-11 * n);
    }
}

TEST_CASE("analysis: a sine's peak with its frequency and level (9.3 step 3)", "[analysis]")
{
    an::SpectrumAnalyser analyser(48000.0);
    REQUIRE(analyser.fftSize() == 8192);

    // A full-scale sine on a bin centre (bin 171) and half-way between two bins: level within 0.2 dB, one peak.
    for (const double hz : {48000.0 / 8192.0 * 171.0, 48000.0 / 8192.0 * 170.5})
    {
        INFO(hz);
        const auto x = ta::sine(48000.0, hz, 8192.0 / 48000.0, 1.0);
        const auto peaks = peaksOf(analyser, x);
        const an::Peak* p = nearestPeak(peaks, hz);
        REQUIRE(p != nullptr);
        CHECK(std::abs(centsBetween(p->hz, hz)) < 0.1);
        CHECK(std::abs(20.0 * std::log10(p->magnitude)) < 0.2);
        CHECK(peaks.size() == 1);
    }
}

TEST_CASE("analysis: peak frequencies within 0.1 c from 55 to 2000 Hz at 44.1 and 48 and 96 kHz", "[analysis]")
{
    for (const double fs : {44100.0, 48000.0, 96000.0})
    {
        an::SpectrumAnalyser analyser(fs);
        double worst = 0.0;
        double worstHz = 0.0;
        // Steps of 0.37 of a semitone, so every fraction of a bin is met, around 110 Hz in particular.
        for (double midi = 34.0; midi <= 95.0; midi += 0.37)
        {
            const double hz = ta::midiHz(midi);
            const auto x = ta::sine(fs, hz, analyser.fftSize() / fs, 0.5, 0.1 * midi);
            const auto peaks = peaksOf(analyser, x);
            const an::Peak* p = nearestPeak(peaks, hz);
            REQUIRE(p != nullptr);
            const double error = std::abs(centsBetween(p->hz, hz));
            if (error > worst)
            {
                worst = error;
                worstHz = hz;
            }
        }
        INFO(std::format("{} Hz: worst {:.4f} c at {:.2f} Hz", fs, worst, worstHz));
        CHECK(worst < 0.1);
    }
}

TEST_CASE("analysis: only peaks between 55 and 2000 Hz count", "[analysis]")
{
    an::SpectrumAnalyser analyser(48000.0);
    const double seconds = analyser.fftSize() / 48000.0;
    // Bins of 5.86 Hz: 54 and 2002 Hz have their largest bin inside the band's edge bins, so it is the refined
    // frequency that leaves them out.
    for (const double outside : {40.0, 50.0, 54.0, 2002.0, 2003.5, 2100.0, 3000.0})
    {
        INFO(outside);
        CHECK(peaksOf(analyser, ta::sine(48000.0, outside, seconds, 0.5)).empty());
    }
    for (const double inside : {56.0, 60.0, 1900.0, 1998.0})
    {
        INFO(inside);
        const auto peaks = peaksOf(analyser, ta::sine(48000.0, inside, seconds, 0.5));
        REQUIRE(peaks.size() == 1);
        CHECK(std::abs(centsBetween(peaks[0].hz, inside)) < 0.1);
    }
}

TEST_CASE("analysis: peaks within 60 dB of the frame's maximum and above the floor", "[analysis]")
{
    an::SpectrumAnalyser analyser(48000.0);
    const double seconds = analyser.fftSize() / 48000.0;
    const auto loud = ta::sine(48000.0, 1000.0, seconds, 1.0);

    // A second partial 50 dB down is a peak; 70 dB down it is not.
    for (const auto& [db, expected] : {std::pair{-50.0, std::size_t{2}}, std::pair{-70.0, std::size_t{1}}})
    {
        INFO(db);
        auto x = loud;
        const auto soft = ta::sine(48000.0, 500.0, seconds, std::pow(10.0, db / 20.0), 1.1);
        for (std::size_t i = 0; i < x.size(); ++i)
            x[i] += soft[i];
        CHECK(peaksOf(analyser, x).size() == expected);
    }

    // The largest bin of the whole spectrum sets the range, even outside the band: a 5 kHz tone 70 dB above a
    // 1 kHz one hides it.
    {
        auto x = ta::sine(48000.0, 5000.0, seconds, 1.0);
        const auto soft = ta::sine(48000.0, 1000.0, seconds, std::pow(10.0, -70.0 / 20.0));
        for (std::size_t i = 0; i < x.size(); ++i)
            x[i] += soft[i];
        CHECK(peaksOf(analyser, x).empty());
    }

    // Silence and a sine below -100 dBFS give nothing; at -90 dBFS the sine is found.
    CHECK(peaksOf(analyser, std::vector<float>(static_cast<std::size_t>(analyser.fftSize()), 0.0f)).empty());
    CHECK(peaksOf(analyser, ta::sine(48000.0, 440.0, seconds, std::pow(10.0, -110.0 / 20.0))).empty());
    CHECK(peaksOf(analyser, ta::sine(48000.0, 440.0, seconds, std::pow(10.0, -90.0 / 20.0))).size() == 1);
}
