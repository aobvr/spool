#pragma once

// Click detection (PLAN T1.02): the signal is high-passed by a linear-phase FIR (Filters.h) above the
// program's band, and every sample-to-sample step of the result at or above a threshold is a
// detection. Detections closer together than the merge distance are one click.
//
// A single-sample click of amplitude a under a 16 to 18 kHz high-pass at 48 kHz steps by about
// 0.55 a; a step of a in the waveform steps by about 0.29 a. The defaults therefore find a -60 dBFS
// click of either kind with more than 10 dB to spare, and see nothing of program content below
// 16 kHz (it is 140 dB down).

#include "spool_testaudio/Samples.h"

#include <cstddef>
#include <vector>

namespace spool::testaudio
{
    struct ClickOptions
    {
        double highpassHz = 18000.0;   // the high-pass's passband edge...
        double transitionHz = 2000.0;  // ...and its stopband edge this far below
        double attenuationDb = 140.0;
        double thresholdDb = -80.0;    // a step |y[n] - y[n - 1]| at or above this (dBFS) is a detection
        double mergeMs = 2.0;          // detections closer than this (or the filter's length) are one click
        std::size_t begin = 0;
        std::size_t end = kToEnd;
    };

    struct Click
    {
        std::size_t index = 0;    // the sample with the largest step in the click
        double step = 0.0;        // that step, |y[index] - y[index - 1]|
        std::size_t first = 0;    // the first and last detections merged into this click
        std::size_t last = 0;

        [[nodiscard]] double stepDb() const noexcept { return amplitudeToDb(step); }
    };

    // The clicks in [begin, end), in order. Throws std::invalid_argument if the high-pass does not
    // fit below Nyquist.
    [[nodiscard]] std::vector<Click> detectClicks(const Samples& x, double sampleRate, const ClickOptions& options = {});
}
