#pragma once

// Sideband measurement around a partial (PLAN T1.02), two ways.
//
// measureSidebands works on audio: a Kaiser-windowed (beta 25, sidelobes near -196 dB) spectrum, the
// partial's line found near the given frequency, and the strongest line on each side of it within
// an offset band, all as main-lobe energies, so neither depends on where a line falls between bins.
//
// rateSidebands works on a rate trajectory (source samples advanced per output sample, one value
// per output sample) and gives the sidebands that trajectory would put on a partial. It is the
// metric that produced DESIGN 7.3's sideband table (the DSP review's c_pipeline_lp15.py), ported
// line for line, and it is the one to use for 13.3 "Ratio pipeline": audio cannot show lines at
// -165 dBc.

#include "spool_testaudio/Samples.h"

#include <cstddef>
#include <span>

namespace spool::testaudio
{
    struct SidebandOptions
    {
        // Lines nearer to the partial than this are not sidebands; 0 means "just outside the
        // partial's main lobe" (about 8 bins).
        double minOffsetHz = 0.0;
        double maxOffsetHz = 1000.0;
        // The partial's line is the strongest within this distance of the given frequency;
        // 0 means 1 % of it, and at least two main lobes.
        double partialSearchHz = 0.0;
        std::size_t begin = 0;
        std::size_t end = kToEnd;
    };

    struct SpectralLine
    {
        double hz = 0.0;        // the peak bin's frequency
        double amplitude = 0.0; // peak amplitude of the sine this line is
        double dbc = 0.0;       // relative to the partial (for the partial itself: dBFS)
    };

    struct SidebandMeasurement
    {
        SpectralLine partial;
        SpectralLine lower;     // the strongest line below the partial in the offset band
        SpectralLine upper;     // and above it
        double strongestDbc = 0.0; // the larger of the two
        double totalDbc = 0.0;  // all power in both offset bands, relative to the partial
        double binHz = 0.0;     // the spectrum's resolution
    };

    // Throws std::invalid_argument if the range is shorter than 256 samples or the partial's search
    // band holds no bin.
    [[nodiscard]] SidebandMeasurement measureSidebands(const Samples& x, double sampleRate, double partialHz,
                                                       const SidebandOptions& options = {});

    struct RateSidebandOptions
    {
        std::size_t begin = 0;  // the analysed part of the trajectory
        std::size_t end = kToEnd;
        double lowCutHz = 15.0; // modulation below this is the intended glide, not a sideband
        int detrendOrder = 3;   // the polynomial removed first (the glide itself)
        double coreFraction = 0.1; // the total leaves out this fraction at each end
    };

    struct RateSidebands
    {
        double lineDbc = 0.0;  // the strongest line, per side
        double totalDbc = 0.0; // all sideband power, both sides
        double lineHz = 0.0;   // the modulation frequency of the strongest line
    };

    // The DESIGN 7.3 metric. Over [begin, end) the rate has a polynomial of detrendOrder removed (least
    // squares on t in [-1, 1]). Its Hann-windowed spectrum, above lowCutHz, is turned from rate into
    // position deviation (divided by 2 pi f / fs), and the strongest line's position amplitude A gives
    // the partial a modulation index beta = (2 pi partialHz / fs) A; a line per side is beta / 2 in
    // dBc. The total is the mean square phase deviation of the partial, from the unwindowed spectrum
    // above lowCutHz, over the core of the range. Throws std::invalid_argument for fewer than 16
    // samples or a detrend order outside 0 to 8.
    [[nodiscard]] RateSidebands rateSidebands(std::span<const double> rate, double sampleRate, double partialHz,
                                              const RateSidebandOptions& options = {});
}
