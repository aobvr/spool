#include "spool_testaudio/Sidebands.h"

#include "spool_testaudio/Fft.h"
#include "spool_testaudio/Windows.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>
#include <vector>

namespace spool::testaudio
{
    namespace
    {
        constexpr double kTwoPi = 2.0 * std::numbers::pi;
        constexpr double kKaiserBeta = 25.0;

        // Removes the least-squares polynomial of the given order in t from y, by projecting y onto
        // an orthonormal basis of 1, t, t^2, ... (modified Gram-Schmidt, each step done twice).
        void removePolynomial(std::vector<double>& y, const std::vector<double>& t, int order)
        {
            const std::size_t n = y.size();
            std::vector<std::vector<double>> basis;
            for (int power = 0; power <= order; ++power)
            {
                std::vector<double> v(n);
                for (std::size_t i = 0; i < n; ++i)
                    v[i] = std::pow(t[i], power);
                for (int pass = 0; pass < 2; ++pass)
                {
                    for (const auto& q : basis)
                    {
                        double dot = 0.0;
                        for (std::size_t i = 0; i < n; ++i)
                            dot += q[i] * v[i];
                        for (std::size_t i = 0; i < n; ++i)
                            v[i] -= dot * q[i];
                    }
                }
                double norm = 0.0;
                for (double value : v)
                    norm += value * value;
                norm = std::sqrt(norm);
                if (norm == 0.0)
                    continue;
                for (double& value : v)
                    value /= norm;
                basis.push_back(std::move(v));
            }
            for (int pass = 0; pass < 2; ++pass)
            {
                for (const auto& q : basis)
                {
                    double dot = 0.0;
                    for (std::size_t i = 0; i < n; ++i)
                        dot += q[i] * y[i];
                    for (std::size_t i = 0; i < n; ++i)
                        y[i] -= dot * q[i];
                }
            }
        }

        // The energy of the main lobe centred on bin k, leaving out the bins of `excluded`'s lobe.
        double lobeEnergy(const std::vector<double>& power, std::size_t k, std::size_t halfWidth,
                          std::size_t excludedCentre, std::size_t excludedHalfWidth, bool exclude)
        {
            const std::size_t lo = k > halfWidth ? k - halfWidth : 1;
            const std::size_t hi = std::min(k + halfWidth, power.size() - 1);
            double sum = 0.0;
            for (std::size_t i = lo; i <= hi; ++i)
            {
                if (exclude)
                {
                    const std::size_t distance = i > excludedCentre ? i - excludedCentre : excludedCentre - i;
                    if (distance <= excludedHalfWidth)
                        continue;
                }
                sum += power[i];
            }
            return sum;
        }
    }

    SidebandMeasurement measureSidebands(const Samples& x, double sampleRate, double partialHz,
                                         const SidebandOptions& options)
    {
        const Range range = clipRange(options.begin, options.end, x.size());
        const std::size_t n = range.size();
        if (n < 256)
            throw std::invalid_argument("measureSidebands: need at least 256 samples");
        if (!(sampleRate > 0.0) || !(partialHz > 0.0) || partialHz >= 0.5 * sampleRate)
            throw std::invalid_argument("measureSidebands: the partial must lie between 0 and Nyquist");

        // The Kaiser-windowed spectrum, zero-padded to a power of two, as power per bin.
        const std::size_t size = nextPowerOfTwo(n);
        const auto w = windowKaiser(n, kKaiserBeta);
        double mean = 0.0;
        for (std::size_t i = 0; i < n; ++i)
            mean += x[range.begin + i];
        mean /= static_cast<double>(n);
        double windowEnergy = 0.0;
        std::vector<Complex> spectrum(size, Complex(0.0, 0.0));
        for (std::size_t i = 0; i < n; ++i)
        {
            spectrum[i] = Complex(w[i] * (x[range.begin + i] - mean), 0.0);
            windowEnergy += w[i] * w[i];
        }
        FftPlan(size).forward(spectrum.data());
        std::vector<double> power(size / 2 + 1);
        for (std::size_t k = 0; k < power.size(); ++k)
            power[k] = std::norm(spectrum[k]);

        const double binHz = sampleRate / static_cast<double>(size);
        // The main lobe reaches sqrt(beta^2 + pi^2) / pi bins of the unpadded length each side.
        const double lobeBins = std::sqrt(kKaiserBeta * kKaiserBeta + std::numbers::pi * std::numbers::pi)
                                / std::numbers::pi * static_cast<double>(size) / static_cast<double>(n);
        const auto halfWidth = static_cast<std::size_t>(std::ceil(lobeBins)) + 1;
        // A line of amplitude A holds about A^2 / 4 * size * sum(w^2) in its positive-frequency lobe.
        auto amplitudeOf = [&](double energy) {
            return std::sqrt(4.0 * energy / (static_cast<double>(size) * windowEnergy));
        };

        // The partial: the strongest bin near the given frequency.
        const double searchHz = options.partialSearchHz > 0.0
                                    ? options.partialSearchHz
                                    : std::max(0.01 * partialHz, 2.0 * static_cast<double>(halfWidth) * binHz);
        const auto bin = [&](double hz) {
            return static_cast<std::size_t>(std::clamp(std::round(hz / binHz), 1.0, static_cast<double>(power.size() - 2)));
        };
        const std::size_t searchLo = bin(partialHz - searchHz);
        const std::size_t searchHi = bin(partialHz + searchHz);
        std::size_t carrier = searchLo;
        for (std::size_t k = searchLo; k <= searchHi; ++k)
            if (power[k] > power[carrier])
                carrier = k;
        const double carrierEnergy = lobeEnergy(power, carrier, halfWidth, 0, 0, false);
        if (!(carrierEnergy > 0.0))
            throw std::invalid_argument("measureSidebands: no partial near the given frequency");

        SidebandMeasurement m;
        m.binHz = binHz;
        m.partial.hz = static_cast<double>(carrier) * binHz;
        m.partial.amplitude = amplitudeOf(carrierEnergy);
        m.partial.dbc = amplitudeToDb(m.partial.amplitude);

        // The offset bands, outside the partial's own lobe.
        const double minOffset = options.minOffsetHz > 0.0 ? options.minOffsetHz
                                                           : static_cast<double>(halfWidth + 1) * binHz;
        const double maxOffset = std::max(options.maxOffsetHz, minOffset);
        auto inBand = [&](std::size_t k) {
            const double offset = std::abs(static_cast<double>(k) - static_cast<double>(carrier)) * binHz;
            const std::size_t distance = k > carrier ? k - carrier : carrier - k;
            return offset >= minOffset && offset <= maxOffset && distance > halfWidth;
        };

        double bandEnergy = 0.0;
        auto strongest = [&](bool upper) {
            SpectralLine line;
            std::size_t best = 0;
            bool found = false;
            for (std::size_t k = 1; k + 1 < power.size(); ++k)
            {
                if ((k > carrier) != upper || !inBand(k))
                    continue;
                bandEnergy += power[k];
                if (!found || power[k] > power[best])
                {
                    best = k;
                    found = true;
                }
            }
            if (!found)
            {
                line.dbc = negativeInfinity;
                return line;
            }
            const double energy = lobeEnergy(power, best, halfWidth, carrier, halfWidth, true);
            line.hz = static_cast<double>(best) * binHz;
            line.amplitude = amplitudeOf(energy);
            line.dbc = energy > 0.0 ? 10.0 * std::log10(energy / carrierEnergy) : negativeInfinity;
            return line;
        };
        m.lower = strongest(false);
        m.upper = strongest(true);
        m.strongestDbc = std::max(m.lower.dbc, m.upper.dbc);
        m.totalDbc = bandEnergy > 0.0 ? 10.0 * std::log10(bandEnergy / carrierEnergy) : negativeInfinity;
        return m;
    }

    RateSidebands rateSidebands(std::span<const double> rate, double sampleRate, double partialHz,
                                const RateSidebandOptions& options)
    {
        const Range range = clipRange(options.begin, options.end, rate.size());
        const std::size_t m = range.size();
        if (m < 16)
            throw std::invalid_argument("rateSidebands: need at least 16 samples");
        if (options.detrendOrder < 0 || options.detrendOrder > 8)
            throw std::invalid_argument("rateSidebands: the detrend order must be 0 to 8");
        if (!(sampleRate > 0.0))
            throw std::invalid_argument("rateSidebands: the sample rate must be positive");

        // seg = rate[a:b]; t = linspace(-1, 1, M); seg -= polyval(polyfit(t, seg, order), t)
        std::vector<double> seg(rate.begin() + static_cast<std::ptrdiff_t>(range.begin),
                                rate.begin() + static_cast<std::ptrdiff_t>(range.end));
        std::vector<double> t(m);
        const double step = 2.0 / static_cast<double>(m - 1);
        for (std::size_t i = 0; i < m; ++i)
            t[i] = static_cast<double>(i) * step + -1.0;
        t[m - 1] = 1.0;
        removePolynomial(seg, t, options.detrendOrder);

        // f = rfftfreq(M, 1 / fs), with numpy's arithmetic; sel = f >= lowCut.
        const double val = 1.0 / (static_cast<double>(m) * (1.0 / sampleRate));
        const std::size_t bins = m / 2 + 1;
        auto frequency = [val](std::size_t k) { return static_cast<double>(k) * val; };

        // The strongest line: the Hann-windowed spectrum, rate amplitude 4 |R| / M, as position
        // amplitude (divided by 2 pi f / fs).
        const auto hann = windowHann(m);
        std::vector<double> windowed(m);
        for (std::size_t i = 0; i < m; ++i)
            windowed[i] = seg[i] * hann[i];
        const auto r = realFft(windowed);
        double bestAmplitude = 0.0;
        std::size_t bestBin = 0;
        for (std::size_t k = 1; k < bins; ++k) // never DC: its position integral is undefined
        {
            const double f = frequency(k);
            if (!(f >= options.lowCutHz))
                continue;
            const double a = (4.0 * std::abs(r[k]) / static_cast<double>(m)) / (kTwoPi * f / sampleRate);
            if (a > bestAmplitude)
            {
                bestAmplitude = a;
                bestBin = k;
            }
        }

        // The total: the unwindowed spectrum above the cut, integrated to position in the frequency
        // domain, back in time, over the core of the range.
        const auto r2 = realFft(seg);
        std::vector<Complex> p(bins, Complex(0.0, 0.0));
        for (std::size_t k = 1; k < bins; ++k)
        {
            const double f = frequency(k);
            if (f >= options.lowCutHz)
            {
                // r2 / (i w) = (im - i re) / w
                const double w = kTwoPi * f / sampleRate;
                p[k] = Complex(r2[k].imag() / w, -r2[k].real() / w);
            }
        }
        const auto position = inverseRealFft(p, m);
        const auto coreBegin = static_cast<std::size_t>(options.coreFraction * static_cast<double>(m));
        const auto coreEnd = static_cast<std::size_t>((1.0 - options.coreFraction) * static_cast<double>(m));

        const double k = kTwoPi * partialHz / sampleRate;
        double meanSquare = 0.0;
        for (std::size_t i = coreBegin; i < coreEnd; ++i)
            meanSquare += (k * position[i]) * (k * position[i]);
        if (coreEnd > coreBegin)
            meanSquare /= static_cast<double>(coreEnd - coreBegin);

        RateSidebands s;
        s.lineDbc = 20.0 * std::log10(std::max(k * bestAmplitude / 2.0, 1e-300));
        s.totalDbc = 10.0 * std::log10(std::max(meanSquare, 1e-300));
        s.lineHz = frequency(bestBin);
        return s;
    }
}
