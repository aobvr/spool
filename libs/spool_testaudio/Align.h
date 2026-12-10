#pragma once

// Sub-sample alignment by cross-correlation (DESIGN 13.5, PLAN T1.02): the whole-sample peak, the
// parabola through it, and a refinement on the band-limited, normalised correlation.
//
// 1. The full linear cross-correlation r[m] = sum_n reference[n] test[n + m] is computed by FFT and
//    its largest value found at a whole-sample lag m0 (within the search range, if given).
// 2. A parabola through r[m0 - 1], r[m0], r[m0 + 1] gives the classic sub-sample estimate, which is
//    reported for information.
// 3. The lag is refined on a tapered interior of the reference: the frames whose test frames stay
//    at least 64 frames inside the test for every lag tried (up to m0 +/- 33), weighted by a window
//    w that rises from 0 over the first quarter of that interior and falls to 0 over the last (a
//    smootherstep, smooth to the second derivative). Safeguarded Newton steps find the maximum of
//    the normalised correlation
//        G(tau) = sum_n w[n] reference[n] test(n + tau) / sqrt(sum_n w[n] test(n + tau)^2),
//    test(t) being the band-limited (trigonometric) interpolation of the test, evaluated exactly
//    from the cross-spectrum of the windowed reference and the test. The denominator is computed
//    with the window moved instead of the test, sum_m w(m - tau) test[m]^2, which equals it for
//    band-limited material. If the whole-sample peak of G is away from m0 (low-frequency material
//    in a short file pulls r's peak), the refinement walks there first, at most 32 frames.
//
// Why step 3 is built this way. The plain parabola is off by up to about 0.1 sample on broadband
// material. Refining on r itself (the method before this one) is exact only when the material is
// silent at both file edges: otherwise the overlap of the full correlation shrinks away from lag 0,
// which pulls the peak (a 0.37-sample shift of a 100 Hz tone came out 0.018 off, and a 66-sample
// delay of a 440 Hz tone 65.9991, leaving a -79.7 dBFS residual). The window keeps the test's edges
// out, and by the Cauchy-Schwarz inequality G is largest exactly where the test is a scaled copy of
// the reference over the window (one scale for every channel; see "Several channels" below),
// wherever the material starts, fades or stops in the files.
//
// Accuracy, measured: 1e-13 to 5e-11 sample on material with nothing near Nyquist, gated or running
// through both edges (tones from 20 Hz to 440 Hz, 48 partials up to 18 kHz, a test cut off
// mid-signal, lags up to 2,000,000 frames); tests/align_test.cpp checks 1e-9. Material with content
// up to Nyquist (white noise) comes out within about 1e-5, because the band-limited interpolation
// is poorest there: low-pass it first (Compare.h does, with lowpassHz). A lag within 1e-9 of a
// whole number is snapped to it. That makes align() exact for identical and whole-sample-shifted
// signals only when they have nothing near Nyquist: on full-band material, align() alone returns
// such a lag a hair off (gated white noise against itself: 6.7e-6; delayed 66 samples:
// 66.0000065). compare() also tries the whole sample next to a lag within 1e-3 of one, so through
// compare() whole-sample delays compare to an exact null whatever the material, except in signals
// of a few hundred frames, which are refined on r as below and can miss the 1e-3 window. (Through
// compare()'s low-pass, which runs by FFT, a whole-sample delay other than 0 leaves rounding at
// about -300 dBFS instead.)
//
// Interiors shorter than 256 frames (signals of a few hundred frames), and interiors holding less
// than -60 dB of the reference's energy (material only near the edges), are refined on r as before,
// with its edge bias; Alignment::windowed says which was used.
//
// Several channels (alignChannels) share one lag, and step 3 sums their correlations and energies.
// Its exactness assumes the same gain on every channel: with the test's channels scaled unequally
// against the reference's, the refined lag is biased slightly (one channel of two at half gain:
// about 7e-7 sample; a 1 % mismatch: about 2e-8).
//
// Cost: two FFTs per channel and one inverse, of the next power of two at or above (reference +
// test) frames, then 10 to 20 passes over the cross-spectrum and up to 10 over the test for step
// 3; about 32 bytes of memory per point of that size (1 GiB for two 3-minute files at 48 kHz,
// 2 GiB at 96 kHz). In time, about 1.4 times the method before: `spool_wavtool compare --lowpass
// 18000 --align subsample` on two 3-minute stereo files took 12 s against 8.4 s on this PC.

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
        // Only lags in [expectedLag - maxLag, expectedLag + maxLag] are considered; a negative maxLag
        // allows every lag at which the two signals overlap. Periodic material (a steady tone)
        // correlates as well, or a hair better, one period away as at its true lag: centre the search
        // on the lag expected and bound it to under half a period then.
        std::ptrdiff_t maxLag = -1;
        // The centre of the search, 0 by default. A steady tone delayed by more than half its period
        // (the Deck's 66 samples on 440 Hz, whose half period is 54.5) needs it. A non-zero
        // expectedLag needs maxLag >= 0; align() throws std::invalid_argument otherwise.
        std::ptrdiff_t expectedLag = 0;
    };

    struct Alignment
    {
        // test[n] ~ reference[n - lag]: positive when the test is late. A lag within 1e-9 of a whole
        // number is snapped to it: identical and whole-sample-shifted signals align exactly when
        // they have nothing near Nyquist (see the accuracy above).
        double lag = 0.0;
        std::ptrdiff_t integerLag = 0; // the whole-sample peak of the full correlation (step 1)
        double parabolicLag = 0.0;     // the three-point parabolic peak (step 2), for information
        // The correlation at the whole-sample peak, normalised by both signals' energies: 1 for
        // identical signals, near 1 for well-aligned similar ones; 0 if either is silent.
        double correlation = 0.0;
        int newtonSteps = 0;           // step 3's iterations
        // Step 3's lag before any snapping to a whole number (by align, or by compare()). The whole
        // lag in integer mode, 0 in none.
        double refinedLag = 0.0;
        bool windowed = false;         // step 3 refined on the tapered interior (false: on r, as before)
    };

    // One channel each.
    [[nodiscard]] Alignment align(const Samples& reference, const Samples& test, const AlignOptions& options = {});

    // Several channels sharing one lag: the channels' correlations (and, in step 3, their energies)
    // are summed, so step 3 is exact only for the same gain on every channel (see above).
    // reference and test must have the same number of channels, each channel the length
    // of its signal's first. Both functions throw std::invalid_argument for mismatched or empty
    // channels, an expectedLag without a maxLag, or a lag range with no lag at which the signals
    // overlap.
    [[nodiscard]] Alignment alignChannels(std::span<const std::span<const double>> reference,
                                          std::span<const std::span<const double>> test,
                                          const AlignOptions& options = {});
}
