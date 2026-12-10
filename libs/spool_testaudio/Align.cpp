#include "spool_testaudio/Align.h"

#include "spool_testaudio/Fft.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>

namespace spool::testaudio
{
    namespace
    {
        constexpr double kTwoPi = 2.0 * std::numbers::pi;

        // A lag this close to a whole number is that number.
        constexpr double kSnap = 1e-9;

        // The cross-spectrum C[k] = sum over channels of conj(X[k]) Y[k], k = 0 .. size / 2, where X
        // and Y are the size-point transforms of a reference and a test channel, zero-padded. Each
        // pair shares one complex transform (reference in the real part, test in the imaginary).
        // Its inverse is r[m] = sum_n reference[n] test[n + m], lag m at index m mod size.
        std::vector<Complex> crossSpectrum(std::span<const std::span<const double>> reference,
                                           std::span<const std::span<const double>> test, std::size_t size,
                                           std::vector<Complex>& work)
        {
            const FftPlan plan(size);
            std::vector<Complex> c(size / 2 + 1, Complex(0.0, 0.0));
            for (std::size_t ch = 0; ch < reference.size(); ++ch)
            {
                std::fill(work.begin(), work.end(), Complex(0.0, 0.0));
                for (std::size_t i = 0; i < reference[ch].size(); ++i)
                    work[i] = Complex(reference[ch][i], 0.0);
                for (std::size_t i = 0; i < test[ch].size(); ++i)
                    work[i] = Complex(work[i].real(), test[ch][i]);
                plan.forward(work.data());
                for (std::size_t k = 0; k <= size / 2; ++k)
                {
                    const Complex zk = work[k];
                    const Complex zm = std::conj(work[(size - k) & (size - 1)]);
                    const Complex x = 0.5 * (zk + zm);                 // FFT(reference)[k]
                    const Complex y = Complex(0.0, -0.5) * (zk - zm);  // FFT(test)[k]
                    c[k] += std::conj(x) * y;
                }
            }
            return c;
        }

        // r[m] for every lag, from the cross-spectrum: the inverse of the Hermitian full spectrum.
        void correlation(const std::vector<Complex>& c, std::size_t size, std::vector<Complex>& work)
        {
            const std::size_t half = size / 2;
            work[0] = Complex(c[0].real(), 0.0);
            for (std::size_t k = 1; k < half; ++k)
            {
                work[k] = c[k];
                work[size - k] = std::conj(c[k]);
            }
            if (half > 0)
                work[half] = Complex(c[half].real(), 0.0);
            FftPlan(size).inverseUnscaled(work.data());
        }

        struct Slope
        {
            double first = 0.0;  // R'(tau)
            double second = 0.0; // R''(tau)
        };

        // The first and second derivatives at tau of the band-limited (trigonometric) interpolation
        // of r, up to the common factor 1 / size:
        //   R(tau) = C[0] + 2 sum_{k=1}^{size/2-1} Re(C[k] e^{i w_k tau}) + C[size/2] cos(pi tau),
        //   w_k = 2 pi k / size.
        // e^{i w_k tau} is advanced by rotation and recomputed exactly every 256 bins.
        Slope slopeAt(const std::vector<Complex>& c, std::size_t size, double tau)
        {
            const std::size_t half = size / 2;
            const double unit = kTwoPi / static_cast<double>(size);
            const Complex rotation(std::cos(unit * tau), std::sin(unit * tau));
            Slope s;
            Complex e(1.0, 0.0);
            for (std::size_t k = 1; k < half; ++k)
            {
                if ((k & 255) == 1)
                {
                    const double phase = std::remainder(unit * static_cast<double>(k) * tau, kTwoPi);
                    e = Complex(std::cos(phase), std::sin(phase));
                }
                else
                {
                    e *= rotation;
                }
                const double w = unit * static_cast<double>(k);
                const Complex v = c[k] * e;
                s.first -= 2.0 * w * v.imag();
                s.second -= 2.0 * w * w * v.real();
            }
            if (half > 0)
            {
                const double nyquist = c[half].real();
                s.first -= std::numbers::pi * nyquist * std::sin(std::numbers::pi * tau);
                s.second -= std::numbers::pi * std::numbers::pi * nyquist * std::cos(std::numbers::pi * tau);
            }
            return s;
        }

        // The maximum of R within (lo, hi), where R'(lo) > 0 > R'(hi): Newton steps, falling back to
        // bisection whenever a step would leave the bracket.
        double refinePeak(const std::vector<Complex>& c, std::size_t size, double start, double lo, double hi,
                          int& steps)
        {
            double tau = std::clamp(start, lo, hi);
            for (steps = 1; steps <= 60; ++steps)
            {
                const Slope s = slopeAt(c, size, tau);
                if (s.first > 0.0)
                    lo = tau;
                else
                    hi = tau;
                double next = s.second < 0.0 ? tau - s.first / s.second : 0.5 * (lo + hi);
                if (!(next > lo && next < hi))
                    next = 0.5 * (lo + hi);
                const bool done = std::abs(next - tau) < 1e-12 || hi - lo < 1e-12;
                tau = next;
                if (done)
                    break;
            }
            return tau;
        }
    }

    std::string_view alignModeName(AlignMode mode) noexcept
    {
        switch (mode)
        {
        case AlignMode::None: return "none";
        case AlignMode::Integer: return "integer";
        case AlignMode::Subsample: return "subsample";
        }
        return "unknown";
    }

    std::optional<AlignMode> parseAlignMode(std::string_view name) noexcept
    {
        for (auto mode : {AlignMode::None, AlignMode::Integer, AlignMode::Subsample})
            if (alignModeName(mode) == name)
                return mode;
        return std::nullopt;
    }

    Alignment align(const Samples& reference, const Samples& test, const AlignOptions& options)
    {
        const std::span<const double> r[1] = {reference.span()};
        const std::span<const double> t[1] = {test.span()};
        return alignChannels(r, t, options);
    }

    Alignment alignChannels(std::span<const std::span<const double>> reference,
                            std::span<const std::span<const double>> test, const AlignOptions& options)
    {
        Alignment result;
        if (options.mode == AlignMode::None)
            return result;
        if (reference.empty() || reference.size() != test.size())
            throw std::invalid_argument("align: need the same number of channels on both sides, at least one");
        const std::size_t nr = reference.front().size();
        const std::size_t nt = test.front().size();
        for (const auto& ch : reference)
            if (ch.size() != nr)
                throw std::invalid_argument("align: the reference channels have different lengths");
        for (const auto& ch : test)
            if (ch.size() != nt)
                throw std::invalid_argument("align: the test channels have different lengths");
        if (nr == 0 || nt == 0)
            throw std::invalid_argument("align: a signal is empty");

        double referenceEnergy = 0.0;
        double testEnergy = 0.0;
        for (const auto& ch : reference)
            for (double v : ch)
                referenceEnergy += v * v;
        for (const auto& ch : test)
            for (double v : ch)
                testEnergy += v * v;
        if (referenceEnergy == 0.0 || testEnergy == 0.0)
            return result; // nothing to align: lag 0, correlation 0

        // 1. The full linear cross-correlation, every lag from -(nr - 1) to nt - 1, with at least one
        // zero between the largest positive and negative lags, so a neighbour of either never wraps.
        const std::size_t size = std::max<std::size_t>(nextPowerOfTwo(nr + nt), 2);
        std::vector<Complex> work(size);
        const std::vector<Complex> c = crossSpectrum(reference, test, size, work);
        correlation(c, size, work);
        const double scale = 1.0 / static_cast<double>(size);
        auto r = [&](std::ptrdiff_t m) {
            const auto index = static_cast<std::size_t>(m < 0 ? m + static_cast<std::ptrdiff_t>(size) : m);
            return work[index].real() * scale;
        };

        std::ptrdiff_t lo = -static_cast<std::ptrdiff_t>(nr - 1);
        std::ptrdiff_t hi = static_cast<std::ptrdiff_t>(nt - 1);
        if (options.maxLag >= 0)
        {
            lo = std::max(lo, -options.maxLag);
            hi = std::min(hi, options.maxLag);
        }
        if (lo > hi)
            throw std::invalid_argument("align: maxLag leaves no lag at which the signals overlap");
        std::ptrdiff_t best = lo;
        for (std::ptrdiff_t m = lo; m <= hi; ++m)
            if (r(m) > r(best))
                best = m;
        result.integerLag = best;
        result.correlation = r(best) / std::sqrt(referenceEnergy * testEnergy);

        // 2. The three-point parabola.
        const double left = r(best - 1);
        const double centre = r(best);
        const double right = r(best + 1);
        const double curvature = left - 2.0 * centre + right;
        const double offset = curvature < 0.0 ? std::clamp(0.5 * (left - right) / curvature, -0.5, 0.5) : 0.0;
        result.parabolicLag = static_cast<double>(best) + offset;

        if (options.mode == AlignMode::Integer)
        {
            result.lag = static_cast<double>(best);
            return result;
        }

        // 3. Newton steps on the band-limited correlation, inside the whole samples either side.
        const auto bestValue = static_cast<double>(best);
        const double lower = bestValue - 1.0;
        const double upper = bestValue + 1.0;
        double lag = result.parabolicLag;
        if (slopeAt(c, size, lower).first > 0.0 && slopeAt(c, size, upper).first < 0.0)
            lag = refinePeak(c, size, result.parabolicLag, lower, upper, result.newtonSteps);

        const double whole = std::round(lag);
        result.lag = std::abs(lag - whole) < kSnap ? whole : lag;
        if (result.lag == 0.0)
            result.lag = 0.0; // not -0.0, which a report would print as "-0"
        return result;
    }
}
