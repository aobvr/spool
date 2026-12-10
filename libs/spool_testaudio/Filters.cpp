#include "spool_testaudio/Filters.h"

#include "spool_testaudio/Fft.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>

namespace spool::testaudio
{
    namespace
    {
        double sinc(double x)
        {
            if (x == 0.0)
                return 1.0;
            const double px = std::numbers::pi * x;
            return std::sin(px) / px;
        }

        // Kaiser's estimate of the order for a transition of deltaF cycles per sample, rounded up to an
        // even order so the filter has odd length and a whole-sample delay.
        std::size_t kaiserOrder(double attenuationDb, double deltaF)
        {
            const double order = (attenuationDb - 7.95) / (14.36 * deltaF);
            auto n = static_cast<std::size_t>(std::ceil(order));
            if (n % 2 != 0)
                ++n;
            return std::max<std::size_t>(n, 2);
        }
    }

    double besselI0(double x)
    {
        // The power series sum_k ((x / 2)^k / k!)^2. Every term is positive, so it converges cleanly.
        const double q = 0.25 * x * x;
        double term = 1.0;
        double sum = 1.0;
        for (int k = 1; k < 1000; ++k)
        {
            term *= q / (static_cast<double>(k) * static_cast<double>(k));
            sum += term;
            if (term <= sum * 1e-17)
                break;
        }
        return sum;
    }

    double kaiserWindow(double v, double beta)
    {
        if (v < -1.0 || v > 1.0)
            return 0.0;
        return besselI0(beta * std::sqrt(std::max(0.0, 1.0 - v * v))) / besselI0(beta);
    }

    double kaiserBeta(double attenuationDb)
    {
        if (attenuationDb > 50.0)
            return 0.1102 * (attenuationDb - 8.7);
        if (attenuationDb >= 21.0)
            return 0.5842 * std::pow(attenuationDb - 21.0, 0.4) + 0.07886 * (attenuationDb - 21.0);
        return 0.0;
    }

    double FirFilter::gainAt(double hz, double sampleRate) const
    {
        const double w = 2.0 * std::numbers::pi * hz / sampleRate;
        const double centre = static_cast<double>(halfLength());
        double re = 0.0;
        double im = 0.0;
        for (std::size_t k = 0; k < taps.size(); ++k)
        {
            const double phase = w * (static_cast<double>(k) - centre);
            re += taps[k] * std::cos(phase);
            im -= taps[k] * std::sin(phase);
        }
        return std::hypot(re, im);
    }

    FirFilter designLowpass(double sampleRate, double passbandHz, double stopbandHz, double attenuationDb)
    {
        if (!(sampleRate > 0.0) || !(passbandHz > 0.0) || !(stopbandHz > passbandHz)
            || stopbandHz > 0.5 * sampleRate * (1.0 + 1e-12) || !(attenuationDb > 0.0))
            throw std::invalid_argument("designLowpass: need 0 < passband < stopband <= Nyquist and a positive attenuation");

        const double deltaF = (stopbandHz - passbandHz) / sampleRate;
        const double cutoff = 0.5 * (passbandHz + stopbandHz) / sampleRate; // cycles per sample, the -6 dB point
        // Kaiser's formulas for the order and beta are estimates and can miss the attenuation by a
        // few dB (a 140 dB design measured -138 dB at 44.1 kHz). Designing for 6 dB more makes the
        // stated attenuation hold: checked at 44.1 to 96 kHz, 100 to 160 dB, including a stopband
        // edge at Nyquist, at the cost of about 4 % more taps.
        constexpr double kDesignMarginDb = 6.0;
        const std::size_t order = kaiserOrder(attenuationDb + kDesignMarginDb, deltaF);
        const std::size_t half = order / 2;
        const double beta = kaiserBeta(attenuationDb + kDesignMarginDb);

        FirFilter filter;
        filter.taps.assign(order + 1, 0.0);
        for (std::size_t k = 0; k <= half; ++k)
        {
            const double t = static_cast<double>(half - k); // distance from the centre
            const double h = 2.0 * cutoff * sinc(2.0 * cutoff * t) * kaiserWindow(t / static_cast<double>(half), beta);
            filter.taps[k] = h;
            filter.taps[order - k] = h; // exactly symmetric
        }
        double sum = 0.0;
        for (double h : filter.taps)
            sum += h;
        for (double& h : filter.taps)
            h /= sum;
        return filter;
    }

    FirFilter designHighpass(double sampleRate, double stopbandHz, double passbandHz, double attenuationDb)
    {
        // Spectral inversion of the low-pass with the same band edges: H = 1 - H_lowpass.
        FirFilter filter = designLowpass(sampleRate, stopbandHz, passbandHz, attenuationDb);
        for (double& h : filter.taps)
            h = -h;
        filter.taps[filter.halfLength()] += 1.0;
        return filter;
    }

    FirFilter measurementLowpass(double sampleRate, const LowpassSpec& spec)
    {
        const double nyquist = 0.5 * sampleRate;
        if (!(spec.cutoffHz > 0.0) || spec.cutoffHz >= nyquist)
            return FirFilter{{1.0}};
        const double stop = std::min(spec.cutoffHz + spec.transitionHz, nyquist);
        return designLowpass(sampleRate, spec.cutoffHz, stop, spec.attenuationDb);
    }

    std::vector<double> applyFilter(const FirFilter& filter, const Samples& x)
    {
        if (filter.isIdentity())
            return std::vector<double>(x.span().begin(), x.span().end());
        return convolveSame(x.span(), filter.taps, static_cast<std::ptrdiff_t>(filter.halfLength()));
    }

    std::vector<double> delaySignal(const Samples& signal, double delaySamples, int halfWidth)
    {
        const auto x = signal.span();
        const double whole = std::floor(delaySamples);
        const double fraction = delaySamples - whole;
        const auto shift = static_cast<std::ptrdiff_t>(whole);

        if (fraction == 0.0)
        {
            std::vector<double> y(x.size(), 0.0);
            const auto n = static_cast<std::ptrdiff_t>(x.size());
            for (std::ptrdiff_t i = 0; i < n; ++i)
            {
                const std::ptrdiff_t source = i - shift;
                if (source >= 0 && source < n)
                    y[static_cast<std::size_t>(i)] = x[static_cast<std::size_t>(source)];
            }
            return y;
        }

        if (halfWidth < 1)
            throw std::invalid_argument("delaySignal: halfWidth must be at least 1");

        // y[n] = sum_j x[n - shift - j] g(j - fraction) for j in [1 - Z, Z], g = windowed sinc.
        constexpr double beta = 14.0;
        const auto z = static_cast<std::size_t>(halfWidth);
        std::vector<double> taps(2 * z);
        double sum = 0.0;
        for (std::size_t k = 0; k < taps.size(); ++k)
        {
            const double j = static_cast<double>(k) - static_cast<double>(z) + 1.0;
            const double t = j - fraction;
            taps[k] = sinc(t) * kaiserWindow(t / static_cast<double>(z), beta);
            sum += taps[k];
        }
        for (double& h : taps)
            h /= sum;
        return convolveSame(x, taps, static_cast<std::ptrdiff_t>(z) - 1 - shift);
    }

    std::vector<double> convolveSame(std::span<const double> x, std::span<const double> taps, std::ptrdiff_t offset)
    {
        const std::size_t n = x.size();
        const std::size_t k = taps.size();
        std::vector<double> y(n, 0.0);
        if (n == 0 || k == 0)
            return y;

        const auto sn = static_cast<std::ptrdiff_t>(n);
        const auto sk = static_cast<std::ptrdiff_t>(k);

        if (k <= 48 || n <= 4 * k)
        {
            for (std::ptrdiff_t i = 0; i < sn; ++i)
            {
                // The x index i + offset - j must lie in [0, n).
                const std::ptrdiff_t lo = std::max<std::ptrdiff_t>(0, i + offset - sn + 1);
                const std::ptrdiff_t hi = std::min<std::ptrdiff_t>(sk - 1, i + offset);
                double acc = 0.0;
                for (std::ptrdiff_t j = lo; j <= hi; ++j)
                    acc += taps[static_cast<std::size_t>(j)] * x[static_cast<std::size_t>(i + offset - j)];
                y[static_cast<std::size_t>(i)] = acc;
            }
            return y;
        }

        // FFT overlap-add of the full convolution z[m] = sum_j taps[j] x[m - j], m in [0, n + k - 1),
        // then y[i] = z[i + offset]. Two blocks share each complex transform, one in the real part and
        // one in the imaginary part; the filter is real, so their results come back separated the same way.
        const std::size_t size = nextPowerOfTwo(std::max<std::size_t>(8 * k, 8192));
        const std::size_t block = size - k + 1;
        const FftPlan plan(size);

        std::vector<Complex> h(size, Complex(0.0, 0.0));
        for (std::size_t j = 0; j < k; ++j)
            h[j] = Complex(taps[j], 0.0);
        plan.forward(h.data());
        const double scale = 1.0 / static_cast<double>(size); // the inverse's 1 / N, folded into the filter
        for (auto& v : h)
            v *= scale;

        std::vector<double> z(n + k - 1, 0.0);
        std::vector<Complex> buffer(size);
        for (std::size_t startA = 0; startA < n; startA += 2 * block)
        {
            const std::size_t lengthA = std::min(block, n - startA);
            const std::size_t startB = startA + block;
            const std::size_t lengthB = startB < n ? std::min(block, n - startB) : 0;

            std::fill(buffer.begin(), buffer.end(), Complex(0.0, 0.0));
            for (std::size_t i = 0; i < lengthA; ++i)
                buffer[i] = Complex(x[startA + i], 0.0);
            for (std::size_t i = 0; i < lengthB; ++i)
                buffer[i] = Complex(buffer[i].real(), x[startB + i]);

            plan.forward(buffer.data());
            for (std::size_t i = 0; i < size; ++i)
                buffer[i] *= h[i];
            plan.inverseUnscaled(buffer.data());

            for (std::size_t i = 0; i < lengthA + k - 1; ++i)
                z[startA + i] += buffer[i].real();
            if (lengthB > 0)
                for (std::size_t i = 0; i < lengthB + k - 1; ++i)
                    z[startB + i] += buffer[i].imag();
        }

        const auto sz = static_cast<std::ptrdiff_t>(z.size());
        for (std::ptrdiff_t i = 0; i < sn; ++i)
        {
            const std::ptrdiff_t m = i + offset;
            if (m >= 0 && m < sz)
                y[static_cast<std::size_t>(i)] = z[static_cast<std::size_t>(m)];
        }
        return y;
    }
}
