#pragma once

// Click detection (PLAN T1.02): the signal is high-passed by a linear-phase FIR (Filters.h) above the
// program's band, and every sample-to-sample step of the result at or above a threshold is a
// detection. Detections closer together than the merge distance are one click.
//
// Under the default 16 to 18 kHz high-pass, a single-sample click of amplitude a steps by 0.54 a at
// 48 kHz (0.44 a at 44.1 kHz, 0.93 a at 96 kHz), and a step of a in the waveform by 0.29 a (0.23 a,
// 0.65 a). Against the default -80 dBFS threshold, a -60 dBFS fault is therefore found with these
// margins (measured; tests/clicks_test.cpp checks them):
//
//                          44.1 kHz    48 kHz    96 kHz
//   single-sample click     12.8 dB   14.7 dB   19.4 dB
//   step in the waveform     7.2 dB    9.3 dB   16.2 dB
//
// The step is the harder case: a -67 dBFS step at 44.1 kHz is about where the defaults stop seeing
// it. Program content below 16 kHz is not seen (it is 140 dB down).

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
