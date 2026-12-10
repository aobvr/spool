#include "spool_testaudio/Pitch.h"

#include "spool_testaudio/Fft.h"
#include "spool_testaudio/Windows.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <stdexcept>
#include <vector>

namespace spool::testaudio
{
    namespace
    {
        constexpr double kTwoPi = 2.0 * std::numbers::pi;

        // Solves m x = rhs by Gaussian elimination with partial pivoting. False if m is singular.
        template <std::size_t N>
        bool solve(std::array<std::array<double, N>, N> m, std::array<double, N> rhs, std::array<double, N>& x)
        {
            for (std::size_t col = 0; col < N; ++col)
            {
                std::size_t pivot = col;
                for (std::size_t row = col + 1; row < N; ++row)
                    if (std::abs(m[row][col]) > std::abs(m[pivot][col]))
                        pivot = row;
                if (m[pivot][col] == 0.0 || !std::isfinite(m[pivot][col]))
                    return false;
                std::swap(m[col], m[pivot]);
                std::swap(rhs[col], rhs[pivot]);
                for (std::size_t row = col + 1; row < N; ++row)
                {
                    const double f = m[row][col] / m[col][col];
                    for (std::size_t k = col; k < N; ++k)
                        m[row][k] -= f * m[col][k];
                    rhs[row] -= f * rhs[col];
                }
            }
            for (std::size_t i = N; i-- > 0;)
            {
                double s = rhs[i];
                for (std::size_t k = i + 1; k < N; ++k)
                    s -= m[i][k] * x[k];
                x[i] = s / m[i][i];
            }
            return true;
        }

        // The weighted data of one fit: x and the weights over the range, with time measured from the
        // range's centre (t) and normalised to [-1, 1] (tau = t / halfSpan), for conditioning.
        struct FitData
        {
            std::vector<double> x;
            std::vector<double> w;
            std::vector<double> t;
            double halfSpan = 1.0;
        };

        struct Linear
        {
            double a = 0.0; // the cos coefficient
            double b = 0.0; // the sin coefficient
            double c = 0.0; // DC
            double cost = 0.0; // the weighted sum of squared residuals
        };

        // The weighted least-squares a cos(w t) + b sin(w t) + c at a fixed omega.
        Linear fitLinear(const FitData& d, double omega)
        {
            std::array<std::array<double, 3>, 3> m{};
            std::array<double, 3> rhs{};
            for (std::size_t i = 0; i < d.x.size(); ++i)
            {
                const std::array<double, 3> basis{std::cos(omega * d.t[i]), std::sin(omega * d.t[i]), 1.0};
                for (std::size_t r = 0; r < 3; ++r)
                {
                    rhs[r] += d.w[i] * basis[r] * d.x[i];
                    for (std::size_t k = 0; k < 3; ++k)
                        m[r][k] += d.w[i] * basis[r] * basis[k];
                }
            }
            std::array<double, 3> p{};
            Linear fit;
            if (!solve(m, rhs, p))
                return fit;
            fit.a = p[0];
            fit.b = p[1];
            fit.c = p[2];
            for (std::size_t i = 0; i < d.x.size(); ++i)
            {
                const double e = d.x[i] - (fit.a * std::cos(omega * d.t[i]) + fit.b * std::sin(omega * d.t[i]) + fit.c);
                fit.cost += d.w[i] * e * e;
            }
            return fit;
        }

        // |sum w (x - mean) exp(-i omega t)|^2, the windowed spectrum the fit starts from.
        double windowedPower(const FitData& d, double mean, double omega)
        {
            double re = 0.0;
            double im = 0.0;
            for (std::size_t i = 0; i < d.x.size(); ++i)
            {
                const double v = d.w[i] * (d.x[i] - mean);
                re += v * std::cos(omega * d.t[i]);
                im -= v * std::sin(omega * d.t[i]);
            }
            return re * re + im * im;
        }
    }

    SineFit fitSine(const Samples& x, double sampleRate, double guessHz, std::size_t begin, std::size_t end)
    {
        const Range range = clipRange(begin, end, x.size());
        const std::size_t n = range.size();
        if (n < 16)
            throw std::invalid_argument("fitSine: need at least 16 samples");
        if (!(sampleRate > 0.0) || !(guessHz > 0.0) || guessHz >= 0.5 * sampleRate)
            throw std::invalid_argument("fitSine: the guess must lie between 0 and Nyquist");

        FitData d;
        d.w = windowBlackmanHarris(n);
        d.x.resize(n);
        d.t.resize(n);
        const double centre = 0.5 * static_cast<double>(n - 1);
        d.halfSpan = std::max(1.0, centre);
        double weightSum = 0.0;
        double weightedSum = 0.0;
        for (std::size_t i = 0; i < n; ++i)
        {
            d.x[i] = x[range.begin + i];
            d.t[i] = static_cast<double>(i) - centre;
            weightSum += d.w[i];
            weightedSum += d.w[i] * d.x[i];
        }
        const double mean = weightSum > 0.0 ? weightedSum / weightSum : 0.0;

        // 1. The peak of the windowed spectrum within 1.5 bins of the guess (golden section).
        const double bin = kTwoPi / static_cast<double>(n);
        double lo = std::max(1e-9, kTwoPi * guessHz / sampleRate - 1.5 * bin);
        double hi = std::min(std::numbers::pi - 1e-9, kTwoPi * guessHz / sampleRate + 1.5 * bin);
        const double golden = 0.5 * (std::sqrt(5.0) - 1.0);
        double x1 = hi - golden * (hi - lo);
        double x2 = lo + golden * (hi - lo);
        double p1 = windowedPower(d, mean, x1);
        double p2 = windowedPower(d, mean, x2);
        while (hi - lo > 1e-4 * bin)
        {
            if (p1 < p2)
            {
                lo = x1;
                x1 = x2;
                p1 = p2;
                x2 = lo + golden * (hi - lo);
                p2 = windowedPower(d, mean, x2);
            }
            else
            {
                hi = x2;
                x2 = x1;
                p2 = p1;
                x1 = hi - golden * (hi - lo);
                p1 = windowedPower(d, mean, x1);
            }
        }
        double omega = 0.5 * (lo + hi);

        // 2. Gauss-Newton on (a, b, c, omega) with the frequency step in units of 1 / halfSpan.
        SineFit result;
        result.range = range;
        Linear lin = fitLinear(d, omega);
        for (int iteration = 1; iteration <= 50; ++iteration)
        {
            result.iterations = iteration;
            std::array<std::array<double, 4>, 4> m{};
            std::array<double, 4> rhs{};
            for (std::size_t i = 0; i < n; ++i)
            {
                const double c = std::cos(omega * d.t[i]);
                const double s = std::sin(omega * d.t[i]);
                const double tau = d.t[i] / d.halfSpan;
                const std::array<double, 4> j{c, s, 1.0, tau * (-lin.a * s + lin.b * c)};
                const double e = d.x[i] - (lin.a * c + lin.b * s + lin.c);
                for (std::size_t r = 0; r < 4; ++r)
                {
                    rhs[r] += d.w[i] * j[r] * e;
                    for (std::size_t k = 0; k < 4; ++k)
                        m[r][k] += d.w[i] * j[r] * j[k];
                }
            }
            std::array<double, 4> step{};
            if (!solve(m, rhs, step))
                break;
            double domega = step[3] / d.halfSpan;

            // Accept the step if it does not make the fit worse; otherwise shorten it.
            Linear next = fitLinear(d, omega + domega);
            for (int halving = 0; halving < 30 && next.cost > lin.cost * (1.0 + 1e-12); ++halving)
            {
                domega *= 0.5;
                next = fitLinear(d, omega + domega);
            }
            if (next.cost > lin.cost * (1.0 + 1e-12))
            {
                result.converged = true; // no step improves the fit: at the minimum to rounding
                break;
            }
            const double previousCost = lin.cost;
            omega += domega;
            lin = next;
            // Done when the step is negligible, or tiny and no longer improving the fit (rounding).
            if (std::abs(domega) <= 1e-13 * std::max(omega, bin)
                || (std::abs(domega) < 1e-9 * bin && lin.cost >= previousCost * (1.0 - 1e-12)))
            {
                result.converged = true;
                break;
            }
        }

        result.hz = omega * sampleRate / kTwoPi;
        result.amplitude = std::hypot(lin.a, lin.b);
        result.dc = lin.c;
        // a cos + b sin = A sin(omega t + phi) with A sin(phi) = a, A cos(phi) = b; then from the
        // centre back to the first sample of the range.
        result.phaseRadians = std::remainder(std::atan2(lin.a, lin.b) - omega * centre, kTwoPi);

        double residualSquares = 0.0;
        for (std::size_t i = 0; i < n; ++i)
        {
            const double e =
                d.x[i] - (lin.a * std::cos(omega * d.t[i]) + lin.b * std::sin(omega * d.t[i]) + lin.c);
            residualSquares += e * e;
        }
        const double residualRms = std::sqrt(residualSquares / static_cast<double>(n));
        const double sineRms = result.amplitude / std::sqrt(2.0);
        result.residualDb = sineRms > 0.0 ? amplitudeToDb(residualRms / sineRms) : 0.0;
        return result;
    }

    Fundamental estimateFundamental(const Samples& x, double sampleRate, const FundamentalOptions& options)
    {
        const Range range = clipRange(options.begin, options.end, x.size());
        const std::size_t n = range.size();
        if (n < 64)
            throw std::invalid_argument("estimateFundamental: need at least 64 samples");
        if (!(sampleRate > 0.0))
            throw std::invalid_argument("estimateFundamental: the sample rate must be positive");

        double lowHz = options.minHz;
        double highHz = options.maxHz;
        if (options.expectedHz > 0.0)
        {
            lowHz = options.expectedHz * std::exp2(-options.searchCents / 1200.0);
            highHz = options.expectedHz * std::exp2(options.searchCents / 1200.0);
        }

        // The Blackman-Harris spectrum of the range, zero-padded four times.
        const std::size_t padded = n <= (std::size_t{1} << 22) ? nextPowerOfTwo(n) * 4 : nextPowerOfTwo(n);
        const auto w = windowBlackmanHarris(n);
        double mean = 0.0;
        for (std::size_t i = 0; i < n; ++i)
            mean += x[range.begin + i];
        mean /= static_cast<double>(n);
        std::vector<Complex> spectrum(padded, Complex(0.0, 0.0));
        for (std::size_t i = 0; i < n; ++i)
            spectrum[i] = Complex(w[i] * (x[range.begin + i] - mean), 0.0);
        FftPlan(padded).forward(spectrum.data());

        const double binHz = sampleRate / static_cast<double>(padded);
        const auto firstBin = static_cast<std::size_t>(std::max(1.0, std::ceil(lowHz / binHz)));
        const auto lastBin = static_cast<std::size_t>(
            std::min(static_cast<double>(padded / 2 - 1), std::floor(std::min(highHz, 0.5 * sampleRate) / binHz)));
        if (!(lowHz < 0.5 * sampleRate) || firstBin > lastBin)
            throw std::invalid_argument("estimateFundamental: the search range holds no spectral bin");

        std::size_t peak = firstBin;
        for (std::size_t k = firstBin; k <= lastBin; ++k)
            if (std::abs(spectrum[k]) > std::abs(spectrum[peak]))
                peak = k;

        // The parabola through the log magnitudes around the peak.
        double offset = 0.0;
        if (peak > 1 && peak + 1 < padded / 2)
        {
            const double a = std::log(std::abs(spectrum[peak - 1]) + 1e-300);
            const double b = std::log(std::abs(spectrum[peak]) + 1e-300);
            const double c = std::log(std::abs(spectrum[peak + 1]) + 1e-300);
            const double denominator = a - 2.0 * b + c;
            if (denominator < 0.0)
                offset = std::clamp(0.5 * (a - c) / denominator, -0.5, 0.5);
        }

        Fundamental f;
        f.peakHz = (static_cast<double>(peak) + offset) * binHz;
        f.fit = fitSine(x, sampleRate, f.peakHz, range.begin, range.end);
        if (options.expectedHz > 0.0)
            f.centsFromExpected = centsBetween(f.fit.hz, options.expectedHz);
        return f;
    }
}
