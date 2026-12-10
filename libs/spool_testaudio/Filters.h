#pragma once

// Linear-phase FIR filters applied without delay, and band-limited fractional delays.

#include "spool_testaudio/Samples.h"

#include <cstddef>
#include <span>
#include <vector>

namespace spool::testaudio
{
    // A symmetric FIR filter of odd length. apply() removes its delay of halfLength() samples, so the
    // filtered signal lines up with its input sample for sample.
    struct FirFilter
    {
        std::vector<double> taps; // odd length, symmetric; {1} is the identity

        [[nodiscard]] std::size_t halfLength() const noexcept { return taps.size() / 2; }
        [[nodiscard]] bool isIdentity() const noexcept { return taps.size() == 1 && taps[0] == 1.0; }
        // The magnitude response at hz.
        [[nodiscard]] double gainAt(double hz, double sampleRate) const;
    };

    // The modified Bessel function I0, and the Kaiser window w(v) = I0(beta sqrt(1 - v^2)) / I0(beta)
    // for v in [-1, 1] (0 outside).
    [[nodiscard]] double besselI0(double x);
    [[nodiscard]] double kaiserWindow(double v, double beta);
    // Kaiser's beta for a stopband attenuation in dB: 0.1102 (A - 8.7) above 50 dB.
    [[nodiscard]] double kaiserBeta(double attenuationDb);

    // Kaiser-window designs. The low-pass is flat (within the attenuation's ripple, 1e-7 at 140 dB) up
    // to passbandHz and at least attenuationDb down from stopbandHz to Nyquist; the high-pass is its
    // mirror image. Both have exactly unity gain at DC (low-pass) or zero gain at DC (high-pass).
    // Each is designed for 6 dB more than asked, because Kaiser's order and beta formulas are
    // estimates that can fall a dB or two short.
    [[nodiscard]] FirFilter designLowpass(double sampleRate, double passbandHz, double stopbandHz, double attenuationDb);
    [[nodiscard]] FirFilter designHighpass(double sampleRate, double stopbandHz, double passbandHz, double attenuationDb);

    struct LowpassSpec
    {
        double cutoffHz = 18000.0;      // the passband edge: content up to here is kept
        double transitionHz = 2000.0;   // the stopband starts here above the cutoff (clipped to Nyquist)
        double attenuationDb = 140.0;
    };

    // The measurement low-pass of DESIGN 13.3 and 13.5 ("both signals low-passed at 18 kHz"). With
    // the defaults at 48 kHz: flat to 18 kHz, 140 dB down from 20 kHz. A cutoff at or above Nyquist
    // gives the identity filter.
    [[nodiscard]] FirFilter measurementLowpass(double sampleRate, const LowpassSpec& spec = {});

    // The filtered signal, the same length as x, with the filter's delay removed. Samples outside x
    // count as zero, so the first and last halfLength() outputs are edge-affected.
    [[nodiscard]] std::vector<double> applyFilter(const FirFilter& filter, const Samples& x);

    // y[n] = x(n - delaySamples), band-limited: a Kaiser-windowed sinc (beta 14) of 2 * halfWidth
    // taps, normalised to unity gain at DC, accurate to about -130 dB up to 0.46 of the sample rate.
    // Whole-sample delays copy samples exactly. Samples outside x count as zero, so the first and
    // last halfWidth + |delaySamples| outputs are edge-affected.
    [[nodiscard]] std::vector<double> delaySignal(const Samples& x, double delaySamples, int halfWidth = 64);

    // The general form: y[n] = sum_k taps[k] x[n + offset - k] for n in [0, x.size()), with zeros
    // outside x. Uses FFT convolution for long filters and signals, direct sums otherwise.
    [[nodiscard]] std::vector<double> convolveSame(std::span<const double> x, std::span<const double> taps,
                                                   std::ptrdiff_t offset);
}
