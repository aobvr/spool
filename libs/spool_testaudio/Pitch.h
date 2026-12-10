#pragma once

// Fundamental estimation by a sine fit (DESIGN 13.4 b, 13.7; PLAN T1.02).
//
// fitSine refines a frequency by weighted nonlinear least squares (Gauss-Newton on the frequency,
// with the amplitude, phase and DC solved linearly at each step). The weights are a Blackman-Harris
// window, so other partials further than about four bins away leak in at -92 dB or less.
// estimateFundamental finds the starting frequency itself, from the strongest spectral peak in a
// range, then fits.

#include "spool_testaudio/Samples.h"

#include <cstddef>

namespace spool::testaudio
{
    struct SineFit
    {
        double hz = 0.0;
        double amplitude = 0.0;
        // x[n] ~ amplitude sin(2 pi hz (n - range.begin) / sampleRate + phaseRadians) + dc.
        double phaseRadians = 0.0;
        double dc = 0.0;
        // The rms of what the fit leaves, relative to the fitted sine's rms (dB).
        double residualDb = 0.0;
        Range range;
        int iterations = 0;
        bool converged = false;
    };

    // Fits one sine over [begin, end), starting from guessHz. The guess must be within about a
    // quarter of sampleRate / (end - begin) of the answer, which a spectral peak gives.
    [[nodiscard]] SineFit fitSine(const Samples& x, double sampleRate, double guessHz, std::size_t begin = 0,
                                  std::size_t end = kToEnd);

    struct FundamentalOptions
    {
        // The strongest peak in [minHz, maxHz] is fitted...
        double minHz = 20.0;
        double maxHz = 20000.0;
        // ...unless expectedHz > 0: then the strongest peak within +/- searchCents of it.
        double expectedHz = 0.0;
        double searchCents = 300.0;
        std::size_t begin = 0;
        std::size_t end = kToEnd;
    };

    struct Fundamental
    {
        SineFit fit;
        double peakHz = 0.0;              // the spectral peak the fit started from
        double centsFromExpected = 0.0;   // when expectedHz > 0
    };

    // Throws std::invalid_argument if the range is shorter than 64 samples or the search range holds
    // no spectral bin.
    [[nodiscard]] Fundamental estimateFundamental(const Samples& x, double sampleRate,
                                                  const FundamentalOptions& options = {});
}
