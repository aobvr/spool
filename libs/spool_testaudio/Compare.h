#pragma once

// The band-limited comparison of DESIGN 13.3 and 13.5: low-pass both signals (optional), align the
// test to the reference (optional), and measure the residual where both are valid. This is what
// `spool_wavtool compare` runs.

#include "spool_testaudio/Align.h"
#include "spool_testaudio/Levels.h"
#include "spool_testaudio/Samples.h"
#include "spool_testaudio/Wav.h"

#include <cstddef>
#include <string>
#include <vector>

namespace spool::testaudio
{
    class JsonWriter;

    struct CompareOptions
    {
        // > 0: both signals pass the measurement low-pass (Filters.h) with this passband edge and the
        // transition and attenuation below. 0, or a cutoff at or above Nyquist: no low-pass.
        // A fractional lag is applied by a band-limited shift that is exact to about -130 dB below
        // 0.46 of the sample rate and poor above it, so subsample comparisons want the low-pass.
        double lowpassHz = 0.0;
        double lowpassTransitionHz = 2000.0;
        double lowpassAttenuationDb = 140.0;

        AlignMode align = AlignMode::None;
        std::ptrdiff_t maxLag = -1; // as AlignOptions::maxLag

        // Frames left out at the start and the end of the compared range, beyond those the filters
        // need (the low-pass's half length at each edge, and the fractional shift's reach).
        std::size_t skipStart = 0;
        std::size_t skipEnd = 0;

        std::ptrdiff_t expectedLag = 0; // as AlignOptions::expectedLag: the centre of a maxLag search

        // With subsample alignment, a lag within this of a whole number is also tried as that whole
        // number, which is kept (Comparison::wholeSampleShift) if its residual over the frames both
        // leave valid is no larger. The refined lag of a whole-sample delay can be a hair off on
        // material up to Nyquist; the whole shift then gives the exact null. 0 turns this off.
        double wholeSampleTolerance = 1e-3;
    };

    struct ChannelComparison
    {
        Residual residual;
        Level reference;  // over the compared range
        Level test;       // the aligned test, over the compared range
        double gainDb = 0.0; // the least-squares gain from the reference to the test (information)
    };

    struct Comparison
    {
        double sampleRate = 0.0;
        std::size_t referenceFrames = 0;
        std::size_t testFrames = 0;
        std::size_t lowpassTaps = 0; // 0 when no low-pass was applied
        Alignment alignment;          // all zero when the mode is None
        // The compared frames, in reference frames. The aligned test sample n is test(n + lag).
        Range range;
        std::vector<ChannelComparison> channels;
        Residual overall; // the channels together (combineResiduals)
        // compare() replaced the refined lag (alignment.refinedLag) by the whole number next to it
        // (alignment.lag), per CompareOptions::wholeSampleTolerance.
        bool wholeSampleShift = false;
    };

    // Throws std::invalid_argument when the sample rates or the channel counts differ, when either
    // has no channels, or when nothing is left to compare after the edges are excluded.
    [[nodiscard]] Comparison compare(const Audio& reference, const Audio& test, const CompareOptions& options = {});

    // One channel.
    [[nodiscard]] Comparison compare(const Samples& reference, const Samples& test, double sampleRate,
                                     const CompareOptions& options = {});

    // Writes the measurement part of the `spool_wavtool compare` report as JSON object members (the
    // caller opens and closes the object): "sample_rate", "frames", "lowpass", "alignment",
    // "compared", "residual" and "channels". dB values of an exact null are written as null, since
    // JSON has no -inf; "exact" says so explicitly. "alignment" holds "mode", "max_lag",
    // "expected_lag", "lag", "refined_lag", "whole_sample_shift", "integer_lag", "parabolic_lag",
    // "correlation", "newton_steps" and "windowed".
    void writeComparisonJson(JsonWriter& json, const Comparison& comparison, const CompareOptions& options);
}
