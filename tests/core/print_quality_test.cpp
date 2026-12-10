// Print quality (T1.08; DESIGN 7.1, 13.3 "Print", 13.4 #13): the 128-tap print against two references, on
// band-limited content only, as 13.3 asks (two good converters with different transition bands do not null on
// broadband content):
//   - libsamplerate's best converter (the golden reference of the tests, never shipped), on tones up to 16 kHz
//     under 50 ms raised-cosine gates, and on gated white noise with both outputs low-passed at 18 kHz;
//   - the real-time reader (the 64-tap kernel the Deck plays live), at the same positions, with both low-passed
//     at 18 kHz: "equals the real-time reader below 18 kHz".
// Output n of all three is the source at position n * rate, with no latency.
//
// "Band-limited" holds on both sides of the ratio. A speed-up moves source content up, so the tones stay below
// 16 kHz / rate in the source (16 kHz in the output too). A slow-down moves it down, so the low-pass sits at
// 18 kHz * rate in the output, which is source content below 18 kHz: at half speed an output low-pass at 18 kHz
// would pass source content up to 36 kHz, including the band above 0.95 of the source Nyquist that 7.1's
// cutoff scale removes on purpose (s = 0.95 below rate 0.8) and libsamplerate keeps.
//
// The thresholds were set from measured runs (see the constants).

#include "print_test_support.h"
#include "reader_test_support.h"

#include "spool_core/Fix.h"
#include "spool_core/PrintWriter.h"
#include "spool_core/SincReader.h"
#include "spool_core/SincTable.h"
#include "spool_testaudio/Compare.h"
#include "spool_testaudio/Levels.h"
#include "spool_testaudio/Samples.h"
#include "spool_testaudio/Signals.h"

#include <catch2/catch_test_macros.hpp>

#include <samplerate.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

using namespace spool;
using namespace spool::print;
using namespace spool::test::print;

namespace
{
    constexpr double kFs = 48000.0;

    // Measured on 2026-12-10, relative to the reference's own rms and peak, over the rates 15/14, 14/15, 6/5,
    // 28/25, 1/2 and 2, with the print kernel's 4000-point table:
    //   libsamplerate, tones:              rms -133.9 to -136.3 dB, peak -131.3 to -135.0 dB
    //   libsamplerate, noise below 18 kHz:  rms -132.1 to -134.4 dB, peak -128.5 to -132.9 dB
    //   the 64-tap reader, tones and noise: rms -110.6 to -115.7 dB, peak -107.9 to -115.9 dB
    //   the exact band-limited signal:      rms -134.2 to -136.7 dB, peak -132.1 to -136.7 dB
    // and with the 512-point table it had before (T1.08's first run):
    //   libsamplerate, tones:              rms -120.0 to -136.3 dB, peak -119.7 to -135.0 dB (worst at 1/2)
    //   libsamplerate, noise below 18 kHz:  rms -114.6 to -134.4 dB, peak -113.0 to -132.9 dB (worst at 1/2, 6/5)
    //   the 64-tap reader, tones and noise: rms -110.6 to -115.7 dB, peak -107.2 to -115.9 dB
    //   the exact band-limited signal:      rms -119.9 to -136.6 dB, peak -119.6 to -136.6 dB
    // Against the exact signal and against libsamplerate the print's own floor is what is measured (the two agree
    // within about 2 dB); each of those limits is the worst measured value plus 1 dB, to the tenth above. The
    // comparison with the 64-tap reader measures the live kernel's own floor near the top of the band (T1.05:
    // about -107 to -110 dB), not the print's, and the finer table left it where it was: its limits keep their
    // first-run margin.
    constexpr double kTonesVsLsrMaxRmsDb = -132.9;
    constexpr double kTonesVsLsrMaxPeakDb = -130.3;
    constexpr double kNoiseVsLsrMaxRmsDb = -131.0;
    constexpr double kNoiseVsLsrMaxPeakDb = -127.5;
    constexpr double kVsLiveMaxRmsDb = -105.0;
    constexpr double kVsLiveMaxPeakDb = -102.0;
    constexpr double kVsExactMaxRmsDb = -133.1;
    constexpr double kVsExactMaxPeakDb = -131.1;

    const double kRates[] = {15.0 / 14.0, 14.0 / 15.0, 6.0 / 5.0, 28.0 / 25.0, 0.5, 2.0};

    constexpr std::size_t kLead = 4800;
    constexpr std::size_t kBody = 96000;
    const testaudio::Gate kGate{static_cast<double>(kBody), 2400.0, 2400.0};

    // Tones up to 16 kHz in the source and in the output.
    std::vector<float> gatedTones(double rate)
    {
        const double maxHz = 16000.0 * std::min(1.0, 1.0 / rate);
        const auto parts = testaudio::randomPartials(24, 100.0, maxHz, 0.25, 2026);
        return testaudio::toFloat(testaudio::partials(kLead + kBody + kLead, kFs, parts, static_cast<double>(kLead), kGate));
    }

    // The output low-pass that keeps source content below 18 kHz: its passband edge and its transition band (the
    // 2 kHz of spool_wavtool's compare) both scale with the rate, so its stopband edge stays at source 20 kHz.
    testaudio::CompareOptions lowpassFor(double rate)
    {
        testaudio::CompareOptions options;
        options.lowpassHz = 18000.0 * std::min(1.0, rate);
        options.lowpassTransitionHz = 2000.0 * std::min(1.0, rate);
        options.align = testaudio::AlignMode::None;
        return options;
    }

    std::vector<float> gatedNoise()
    {
        const std::vector<double> noise = testaudio::whiteNoise(kLead + kBody + kLead, 0.5, 2027);
        std::vector<float> x(noise.size());
        for (std::size_t n = 0; n < noise.size(); ++n)
            x[n] = static_cast<float>(noise[n] * testaudio::gateGain(kGate, static_cast<double>(n) - static_cast<double>(kLead)));
        return x;
    }

    // libsamplerate's src_ratio is output rate over input rate: the inverse of the reader's rate.
    std::vector<double> libsamplerateBest(const std::vector<float>& input, double rate)
    {
        std::vector<float> output(static_cast<std::size_t>(static_cast<double>(input.size()) / rate) + 64);
        SRC_DATA data{};
        data.data_in = input.data();
        data.data_out = output.data();
        data.input_frames = static_cast<long>(input.size());
        data.output_frames = static_cast<long>(output.size());
        data.end_of_input = 1;
        data.src_ratio = 1.0 / rate;
        const int error = src_simple(&data, SRC_SINC_BEST_QUALITY, 1);
        REQUIRE(error == 0);
        return std::vector<double>(output.begin(), output.begin() + data.output_frames_gen);
    }

    std::vector<double> printed(const std::vector<float>& input, double rate)
    {
        const MemoryPrint p = printInMemory(input, input, rate);
        return std::vector<double>(p.left.begin(), p.left.end());
    }

    std::vector<double> live(const std::vector<float>& input, double rate, std::size_t count)
    {
        const SincReader reader(SincTable::live());
        const auto positions = spool::test::reader::constantRatePositions(Fix{}, rate, count);
        return spool::test::reader::readAt(reader, input, positions, rate);
    }

    std::vector<double> head(const std::vector<double>& x, std::size_t n)
    {
        return std::vector<double>(x.begin(), x.begin() + static_cast<std::ptrdiff_t>(std::min(n, x.size())));
    }
}

TEST_CASE("Print quality: against libsamplerate best on tones up to 16 kHz", "[print]")
{
    for (const double rate : kRates)
    {
        const auto input = gatedTones(rate);
        const std::vector<double> golden = libsamplerateBest(input, rate);
        const std::vector<double> test = printed(input, rate);
        const std::size_t n = std::min(golden.size(), test.size());
        const testaudio::Residual r = testaudio::residual(head(golden, n), head(test, n));
        WARN("print vs libsamplerate, tones, rate " << rate << ": rms " << r.rmsDbRelative() << " dB, peak "
                                                     << r.peakDbRelative() << " dB");
        CAPTURE(rate, r.rmsDbRelative(), r.peakDbRelative());
        CHECK(r.rmsDbRelative() <= kTonesVsLsrMaxRmsDb);
        CHECK(r.peakDbRelative() <= kTonesVsLsrMaxPeakDb);
    }
}

TEST_CASE("Print quality: against libsamplerate best on noise low-passed at 18 kHz", "[print]")
{
    const auto input = gatedNoise();
    for (const double rate : kRates)
    {
        const std::vector<double> golden = libsamplerateBest(input, rate);
        const std::vector<double> test = printed(input, rate);
        const std::size_t n = std::min(golden.size(), test.size());
        const testaudio::Comparison c = testaudio::compare(head(golden, n), head(test, n), kFs, lowpassFor(rate));
        WARN("print vs libsamplerate, noise at 18 kHz, rate " << rate << ": rms " << c.overall.rmsDbRelative()
                                                               << " dB, peak " << c.overall.peakDbRelative() << " dB");
        CAPTURE(rate, c.overall.rmsDbRelative(), c.overall.peakDbRelative());
        CHECK(c.overall.rmsDbRelative() <= kNoiseVsLsrMaxRmsDb);
        CHECK(c.overall.peakDbRelative() <= kNoiseVsLsrMaxPeakDb);
    }
}

TEST_CASE("Print quality: against the exact band-limited signal", "[print]")
{
    // The source is the float rounding of partials up to 16 kHz under 50 ms gates, so the ideal print is known
    // exactly: the continuous signal at the print's own positions m * fromDouble(rate). No second converter
    // stands in between; this is the reference the fake-host scenario of 13.4 #13 uses too.
    for (const double rate : kRates)
    {
        const double maxHz = 16000.0 * std::min(1.0, 1.0 / rate);
        const auto parts = testaudio::randomPartials(24, 100.0, maxHz, 0.25, 2026);
        const auto input = gatedTones(rate);
        const std::vector<double> test = printed(input, rate);
        const auto positions = spool::test::reader::constantRatePositions(Fix{}, rate, test.size());
        std::vector<double> ideal(test.size());
        for (std::size_t m = 0; m < test.size(); ++m)
            ideal[m] = testaudio::partials(1, kFs, parts, static_cast<double>(kLead) - toDouble(positions[m]), kGate)[0];
        const testaudio::Residual r = testaudio::residual(ideal, test);
        WARN("print vs the exact signal, rate " << rate << ": rms " << r.rmsDbRelative() << " dB, peak "
                                                << r.peakDbRelative() << " dB");
        CAPTURE(rate, r.rmsDbRelative(), r.peakDbRelative());
        CHECK(r.rmsDbRelative() <= kVsExactMaxRmsDb);
        CHECK(r.peakDbRelative() <= kVsExactMaxPeakDb);
    }
}

TEST_CASE("Print quality: equals the real-time reader below 18 kHz", "[print]")
{
    for (const bool noise : {false, true})
    {
        for (const double rate : kRates)
        {
            const auto input = noise ? gatedNoise() : gatedTones(rate);
            const std::vector<double> test = printed(input, rate);
            const std::vector<double> reference = live(input, rate, test.size());
            const testaudio::Comparison c = testaudio::compare(reference, test, kFs, lowpassFor(rate));
            WARN("print vs the 64-tap real-time reader below 18 kHz, " << (noise ? "noise" : "tones") << ", rate "
                                                                       << rate << ": rms " << c.overall.rmsDbRelative()
                                                                       << " dB, peak " << c.overall.peakDbRelative() << " dB");
            CAPTURE(noise, rate, c.overall.rmsDbRelative(), c.overall.peakDbRelative());
            CHECK(c.overall.rmsDbRelative() <= kVsLiveMaxRmsDb);
            CHECK(c.overall.peakDbRelative() <= kVsLiveMaxPeakDb);
        }
    }
}
