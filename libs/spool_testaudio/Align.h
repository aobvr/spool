#pragma once

// Sub-sample alignment by cross-correlation with a parabolic peak (DESIGN 13.5, PLAN T1.02).
//
// 1. The full linear cross-correlation r[m] = sum_n reference[n] test[n + m] is computed by FFT and
//    its largest value found at a whole-sample lag m0 (within maxLag, if given).
// 2. A parabola through r[m0 - 1], r[m0], r[m0 + 1] gives the classic sub-sample estimate.
// 3. That estimate is refined by Newton steps on the band-limited correlation, the trigonometric
//    interpolation of r (an exact evaluation from the cross-spectrum), to the lag where its slope
//    is zero.
//
// Step 3 is there because the three-point parabola is biased: it is exact for content far below
// Nyquist, but off by up to about 0.1 sample on broadband material, which would leave a residual
// near -60 dB in every null test. The refined lag is the one that minimises the residual
// sum (test(n) - reference(n - lag))^2 for band-limited signals.
//
// Cost: one FFT per channel and one inverse, of the next power of two at or above (reference + test)
// frames, a few passes over the cross-spectrum for step 3, and about 32 bytes of memory per point of
// that size (1 GiB for two 3-minute files at 48 kHz, 2 GiB at 96 kHz).

#include "spool_testaudio/Samples.h"

#include <cstddef>
#include <span>
#include <string_view>
#include <optional>
#include <vector>

namespace spool::testaudio
{
    enum class AlignMode
    {
        None,      // lag 0
        Integer,   // the best whole-sample lag
        Subsample, // refined to a fraction of a sample
    };

    [[nodiscard]] std::string_view alignModeName(AlignMode mode) noexcept; // "none", "integer", "subsample"
    [[nodiscard]] std::optional<AlignMode> parseAlignMode(std::string_view name) noexcept;

    struct AlignOptions
    {
        AlignMode mode = AlignMode::Subsample;
        // Only lags in [-maxLag, maxLag] are considered; a negative value allows every lag at which
        // the two signals overlap. Periodic material (a steady tone) correlates as well, or a hair
        // better, one period away as at its true lag: bound the search to under half a period then.
        std::ptrdiff_t maxLag = -1;
    };

    struct Alignment
    {
        // test[n] ~ reference[n - lag]: positive when the test is late. A lag within 1e-9 of a whole
        // number is snapped to it, so identical or whole-sample-shifted signals align exactly.
        double lag = 0.0;
        std::ptrdiff_t integerLag = 0; // the whole-sample peak
        double parabolicLag = 0.0;     // the three-point parabolic peak (step 2), for information
        // The correlation at the whole-sample peak, normalised by both signals' energies: 1 for
        // identical signals, near 1 for well-aligned similar ones; 0 if either is silent.
        double correlation = 0.0;
        int newtonSteps = 0;           // step 3's iterations
    };

    // One channel each.
    [[nodiscard]] Alignment align(const Samples& reference, const Samples& test, const AlignOptions& options = {});

    // Several channels sharing one lag: the channels' correlations are summed. reference and test
    // must have the same number of channels, each channel the length of its signal's first.
    [[nodiscard]] Alignment alignChannels(std::span<const std::span<const double>> reference,
                                          std::span<const std::span<const double>> test,
                                          const AlignOptions& options = {});
}
