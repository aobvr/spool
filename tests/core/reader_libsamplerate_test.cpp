// Reader tests, part 3 (T1.05): the band-limited comparison against libsamplerate's best converter
// (DESIGN 13.3 "Reader", rev-dsp F4). Two good converters with different transition bands do not null on
// broadband content, so the comparison is made in the two band-limited forms 13.3 allows:
//   - tones up to 16 kHz with attacks of at least 2 ms (here 24 partials from 100 Hz to 16 kHz under a
//     50 ms raised-cosine attack and release), compared as they are;
//   - broadband content (white noise under the same gate) with both outputs low-passed at 18 kHz by the
//     measurement low-pass of spool_testaudio, the compare of `spool_wavtool compare`.
// libsamplerate (BSD-2-Clause) is the golden reference in tests only; it is never shipped.
//
// The thresholds were recorded from the first run, as PLAN T1.05 asks. The plan expected about -90 dB rms
// and -75 dB peak (from the DSP review's model of the converter); the first run measured, relative to the
// reference's own rms and peak:
//   tones:                        rms -111.1 to -112.1 dB, peak -109.6 to -111.4 dB
//   noise, both low-passed at 18k: rms -110.4 to -111.2 dB, peak -105.9 to -108.7 dB
// over the rates 15/14, 14/15, 6/5 and 28/25. The thresholds sit about 5 dB above the worst of each, so a
// change that costs the reader 5 dB fails here.

#include "reader_test_support.h"

#include "spool_core/Fix.h"
#include "spool_core/SincReader.h"
#include "spool_core/SincTable.h"
#include "spool_testaudio/Align.h"
#include "spool_testaudio/Compare.h"
#include "spool_testaudio/Levels.h"
#include "spool_testaudio/Samples.h"
#include "spool_testaudio/Signals.h"

#include <catch2/catch_test_macros.hpp>

#include <samplerate.h>

#include <cmath>
#include <cstddef>
#include <vector>

using namespace spool;
using namespace spool::test::reader;

namespace
{
    constexpr double kFs = 48000.0;

    // Recorded from the first run on 2026-12-10 (see the top of the file).
    constexpr double kTonesMaxRmsDb = -106.0;
    constexpr double kTonesMaxPeakDb = -104.0;
    constexpr double kNoiseMaxRmsDb = -105.0;
    constexpr double kNoiseMaxPeakDb = -100.0;

    const double kRates[] = {15.0 / 14.0, 14.0 / 15.0, 6.0 / 5.0, 28.0 / 25.0};

    // Two seconds of content between 100 ms of silence at each end, under a 50 ms attack and release.
    constexpr std::size_t kLead = 4800;
    constexpr std::size_t kBody = 96000;
    const testaudio::Gate kGate{static_cast<double>(kBody), 2400.0, 2400.0};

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

    // Output n of both converters is input position n * rate.
    std::vector<double> ours(const std::vector<float>& input, double rate, std::size_t count)
    {
        const SincReader reader(SincTable::live());
        const auto positions = constantRatePositions(Fix{}, rate, count);
        return readAt(reader, input, positions, rate);
    }
}

TEST_CASE("Reader: band-limited comparison against libsamplerate best on tones up to 16 kHz", "[reader]")
{
    const auto parts = testaudio::randomPartials(24, 100.0, 16000.0, 0.25, 2026);
    const std::vector<float> input = testaudio::toFloat(
        testaudio::partials(kLead + kBody + kLead, kFs, parts, static_cast<double>(kLead), kGate));

    for (const double rate : kRates)
    {
        const std::vector<double> golden = libsamplerateBest(input, rate);
        const std::vector<double> test = ours(input, rate, golden.size());

        const testaudio::Residual r = testaudio::residual(golden, test);
        const testaudio::Alignment alignment = testaudio::align(golden, test, {testaudio::AlignMode::Subsample, 8});
        const double rmsDb = r.rmsDbRelative();
        const double peakDb = r.peakDbRelative();
        WARN("tones, rate " << rate << ": against libsamplerate best, rms " << rmsDb << " dB, peak " << peakDb
                            << " dB (relative to the reference), alignment lag " << alignment.lag << " samples");
        CAPTURE(rate, rmsDb, peakDb, alignment.lag);
        CHECK(std::abs(alignment.lag) <= 0.001);
        CHECK(rmsDb <= kTonesMaxRmsDb);
        CHECK(peakDb <= kTonesMaxPeakDb);
    }
}

TEST_CASE("Reader: band-limited comparison against libsamplerate best on noise low-passed at 18 kHz", "[reader]")
{
    const std::vector<double> noise = testaudio::whiteNoise(kLead + kBody + kLead, 0.5, 2027);
    std::vector<float> input(noise.size());
    for (std::size_t n = 0; n < noise.size(); ++n)
        input[n] = static_cast<float>(noise[n] * testaudio::gateGain(kGate, static_cast<double>(n) - static_cast<double>(kLead)));

    testaudio::CompareOptions options;
    options.lowpassHz = 18000.0;
    options.align = testaudio::AlignMode::None;
    for (const double rate : kRates)
    {
        const std::vector<double> golden = libsamplerateBest(input, rate);
        const std::vector<double> test = ours(input, rate, golden.size());

        const testaudio::Comparison c = testaudio::compare(golden, test, kFs, options);
        const double rmsDb = c.overall.rmsDbRelative();
        const double peakDb = c.overall.peakDbRelative();
        WARN("noise at 18 kHz, rate " << rate << ": against libsamplerate best, rms " << rmsDb << " dB, peak "
                                      << peakDb << " dB (relative to the reference) over " << c.range.size()
                                      << " frames");
        CAPTURE(rate, rmsDb, peakDb);
        CHECK(rmsDb <= kNoiseMaxRmsDb);
        CHECK(peakDb <= kNoiseMaxPeakDb);
    }
}
