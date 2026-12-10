#pragma once

// Helpers for the reader tests (T1.05, DESIGN 7.1 and 13.3 "Reader"): float test signals, position
// sequences in 64.64, reads along them, and a least-squares fit of tones of known frequency.

#include "spool_core/Fix.h"
#include "spool_core/SincReader.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <span>
#include <vector>

namespace spool::test::reader
{
    inline constexpr double kTwoPi = 2.0 * std::numbers::pi;

    // x[k] = amplitude sin(2 pi hz k / fs + phase), computed in double and rounded to float, the way the
    // reader meets audio in a ring.
    inline std::vector<float> floatTone(std::size_t frames, double fs, double hz, double phase, double amplitude = 1.0)
    {
        std::vector<float> x(frames);
        for (std::size_t k = 0; k < frames; ++k)
            x[k] = static_cast<float>(amplitude * std::sin(kTwoPi * hz * static_cast<double>(k) / fs + phase));
        return x;
    }

    // p_n = start + n * fromDouble(rate), exactly, as a time map that adds a constant rate would make them.
    inline std::vector<Fix> constantRatePositions(Fix start, double rate, std::size_t count)
    {
        std::vector<Fix> p(count);
        const Fix step = fromDouble(rate);
        Fix q = start;
        for (std::size_t n = 0; n < count; ++n)
        {
            p[n] = q;
            q = add(q, step);
        }
        return p;
    }

    // p_0 = start, p_{n+1} = p_n + fromDouble(rate_n): the position as the integral of a per-sample rate.
    inline std::vector<Fix> integratedPositions(Fix start, std::span<const double> rates)
    {
        std::vector<Fix> p(rates.size());
        Fix q = start;
        for (std::size_t n = 0; n < rates.size(); ++n)
        {
            p[n] = q;
            q = add(q, fromDouble(rates[n]));
        }
        return p;
    }

    // Reads every position from a source held on both channels and returns the left channel in double:
    // readAt with one rate for all, readAlong with rates[n] at positions[n]. The zero-padded StereoSpan read
    // is used, so a test whose kernel strays past the source reads zeros, never memory outside it.
    inline std::vector<double> readAt(const SincReader& reader, std::span<const float> source,
                                      std::span<const Fix> positions, double rate)
    {
        const StereoSpan span{source.data(), source.data(), static_cast<std::int64_t>(source.size())};
        std::vector<double> y(positions.size());
        for (std::size_t n = 0; n < positions.size(); ++n)
            y[n] = reader.read(span, positions[n], rate).left;
        return y;
    }

    inline std::vector<double> readAlong(const SincReader& reader, std::span<const float> source,
                                         std::span<const Fix> positions, std::span<const double> rates)
    {
        const StereoSpan span{source.data(), source.data(), static_cast<std::int64_t>(source.size())};
        std::vector<double> y(positions.size());
        for (std::size_t n = 0; n < positions.size(); ++n)
            y[n] = reader.read(span, positions[n], rates[n]).left;
        return y;
    }

    // sin and cos of 2 pi hz p_n / fs + phase: the two regressors of a tone of known frequency.
    inline void appendToneRegressors(std::vector<std::vector<double>>& regressors, std::span<const Fix> positions,
                                     double fs, double hz, double phase = 0.0)
    {
        std::vector<double> s(positions.size());
        std::vector<double> c(positions.size());
        for (std::size_t n = 0; n < positions.size(); ++n)
        {
            const double theta = kTwoPi * hz * toDouble(positions[n]) / fs + phase;
            s[n] = std::sin(theta);
            c[n] = std::cos(theta);
        }
        regressors.push_back(std::move(s));
        regressors.push_back(std::move(c));
    }

    struct Fit
    {
        std::vector<double> coefficients; // one per regressor
        std::vector<double> residual;     // y minus the fitted sum
    };

    // Least squares y ~ sum_j c_j r_j by modified Gram-Schmidt in double: well conditioned for a few
    // sinusoidal regressors of distinct frequency.
    inline Fit leastSquares(std::span<const double> y, std::vector<std::vector<double>> regressors)
    {
        const std::size_t k = regressors.size();
        const std::size_t n = y.size();
        std::vector<std::vector<double>> r(k, std::vector<double>(k, 0.0)); // upper triangle of R
        std::vector<std::vector<double>>& q = regressors;                   // becomes Q in place
        for (std::size_t j = 0; j < k; ++j)
        {
            for (std::size_t i = 0; i < j; ++i)
            {
                double dot = 0.0;
                for (std::size_t m = 0; m < n; ++m)
                    dot += q[i][m] * q[j][m];
                r[i][j] = dot;
                for (std::size_t m = 0; m < n; ++m)
                    q[j][m] -= dot * q[i][m];
            }
            double norm = 0.0;
            for (std::size_t m = 0; m < n; ++m)
                norm += q[j][m] * q[j][m];
            norm = std::sqrt(norm);
            r[j][j] = norm;
            for (std::size_t m = 0; m < n; ++m)
                q[j][m] /= norm;
        }
        Fit fit;
        fit.residual.assign(y.begin(), y.end());
        std::vector<double> qty(k, 0.0);
        for (std::size_t j = 0; j < k; ++j)
        {
            double dot = 0.0;
            for (std::size_t m = 0; m < n; ++m)
                dot += q[j][m] * fit.residual[m];
            qty[j] = dot;
            for (std::size_t m = 0; m < n; ++m)
                fit.residual[m] -= dot * q[j][m];
        }
        fit.coefficients.assign(k, 0.0);
        for (std::size_t j = k; j-- > 0;)
        {
            double v = qty[j];
            for (std::size_t i = j + 1; i < k; ++i)
                v -= r[j][i] * fit.coefficients[i];
            fit.coefficients[j] = v / r[j][j];
        }
        return fit;
    }

    // 10 log10(mean(x^2) / referencePower). A unit-amplitude tone has power 0.5.
    inline double powerDb(std::span<const double> x, double referencePower = 0.5)
    {
        double sum = 0.0;
        for (const double v : x)
            sum += v * v;
        const double mean = x.empty() ? 0.0 : sum / static_cast<double>(x.size());
        return mean > 0.0 ? 10.0 * std::log10(mean / referencePower) : -400.0;
    }

    // The amplitude of the tone whose sin and cos coefficients start at index `first` of a fit.
    inline double amplitude(const Fit& fit, std::size_t first)
    {
        return std::hypot(fit.coefficients[first], fit.coefficients[first + 1]);
    }

    inline double amplitudeDb(double ratio)
    {
        return ratio > 0.0 ? 20.0 * std::log10(ratio) : -400.0;
    }
}
