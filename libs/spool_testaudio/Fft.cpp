#include "spool_testaudio/Fft.h"

#include <cmath>
#include <cstdint>
#include <numbers>
#include <stdexcept>
#include <utility>

namespace spool::testaudio
{
    bool isPowerOfTwo(std::size_t n) noexcept
    {
        return n != 0 && (n & (n - 1)) == 0;
    }

    std::size_t nextPowerOfTwo(std::size_t n) noexcept
    {
        std::size_t p = 1;
        while (p < n)
            p <<= 1;
        return p;
    }

    FftPlan::FftPlan(std::size_t size) : size_(size)
    {
        if (!isPowerOfTwo(size))
            throw std::invalid_argument("FftPlan: the size must be a power of two");
        twiddles_.resize(size / 2);
        for (std::size_t k = 0; k < twiddles_.size(); ++k)
        {
            const double angle = -2.0 * std::numbers::pi * static_cast<double>(k) / static_cast<double>(size);
            twiddles_[k] = Complex(std::cos(angle), std::sin(angle));
        }
    }

    void FftPlan::forward(Complex* data) const
    {
        transform(data, false);
    }

    void FftPlan::inverseUnscaled(Complex* data) const
    {
        transform(data, true);
    }

    void FftPlan::transform(Complex* data, bool inverse) const
    {
        const std::size_t n = size_;
        if (n < 2)
            return;

        for (std::size_t i = 1, j = 0; i < n; ++i)
        {
            std::size_t bit = n >> 1;
            for (; (j & bit) != 0; bit >>= 1)
                j ^= bit;
            j ^= bit;
            if (i < j)
                std::swap(data[i], data[j]);
        }

        const double sign = inverse ? -1.0 : 1.0; // the imaginary part of the twiddle is negated for the inverse
        for (std::size_t length = 2; length <= n; length <<= 1)
        {
            const std::size_t half = length / 2;
            const std::size_t stride = n / length;
            for (std::size_t start = 0; start < n; start += length)
            {
                for (std::size_t j = 0; j < half; ++j)
                {
                    const Complex& w = twiddles_[j * stride];
                    const double wr = w.real();
                    const double wi = sign * w.imag();
                    Complex& lo = data[start + j];
                    Complex& hi = data[start + j + half];
                    const double vr = hi.real() * wr - hi.imag() * wi;
                    const double vi = hi.real() * wi + hi.imag() * wr;
                    const double ur = lo.real();
                    const double ui = lo.imag();
                    lo = Complex(ur + vr, ui + vi);
                    hi = Complex(ur - vr, ui - vi);
                }
            }
        }
    }

    namespace
    {
        // Bluestein's algorithm: a DFT of any length n as a circular convolution of power-of-two size.
        // With kn = (k^2 + n^2 - (k - n)^2) / 2 and the chirp c[m] = exp(s i pi m^2 / N):
        //   X[k] = c[k] * sum_n (x[n] c[n]) conj(c[k - n]).
        // m^2 is reduced modulo 2N in integers, so every chirp angle is small and exact.
        void bluestein(std::vector<Complex>& x, bool inverse)
        {
            const std::size_t n = x.size();
            const double sign = inverse ? 1.0 : -1.0;
            const std::uint64_t twoN = 2 * static_cast<std::uint64_t>(n);
            std::vector<Complex> chirp(n);
            for (std::size_t k = 0; k < n; ++k)
            {
                const std::uint64_t kk = static_cast<std::uint64_t>(k);
                const std::uint64_t reduced = (kk * kk) % twoN;
                const double angle = sign * std::numbers::pi * static_cast<double>(reduced) / static_cast<double>(n);
                chirp[k] = Complex(std::cos(angle), std::sin(angle));
            }

            const std::size_t m = nextPowerOfTwo(2 * n - 1);
            const FftPlan plan(m);
            std::vector<Complex> a(m, Complex(0.0, 0.0));
            std::vector<Complex> b(m, Complex(0.0, 0.0));
            for (std::size_t k = 0; k < n; ++k)
                a[k] = x[k] * chirp[k];
            b[0] = std::conj(chirp[0]);
            for (std::size_t k = 1; k < n; ++k)
                b[k] = b[m - k] = std::conj(chirp[k]);

            plan.forward(a.data());
            plan.forward(b.data());
            for (std::size_t i = 0; i < m; ++i)
                a[i] *= b[i];
            plan.inverseUnscaled(a.data());

            const double scale = 1.0 / static_cast<double>(m);
            for (std::size_t k = 0; k < n; ++k)
                x[k] = a[k] * scale * chirp[k];
        }

        void transformAnyLength(std::vector<Complex>& data, bool inverse)
        {
            const std::size_t n = data.size();
            if (n < 2)
                return;
            if (isPowerOfTwo(n))
            {
                const FftPlan plan(n);
                if (inverse)
                    plan.inverseUnscaled(data.data());
                else
                    plan.forward(data.data());
            }
            else
            {
                bluestein(data, inverse);
            }
        }
    }

    void fft(std::vector<Complex>& data)
    {
        transformAnyLength(data, false);
    }

    void inverseFft(std::vector<Complex>& data)
    {
        transformAnyLength(data, true);
        if (data.empty())
            return;
        const double scale = 1.0 / static_cast<double>(data.size());
        for (auto& v : data)
            v *= scale;
    }

    std::vector<Complex> realFft(std::span<const double> signal)
    {
        std::vector<Complex> data(signal.size());
        for (std::size_t i = 0; i < signal.size(); ++i)
            data[i] = Complex(signal[i], 0.0);
        fft(data);
        data.resize(signal.size() / 2 + 1);
        return data;
    }

    std::vector<double> inverseRealFft(std::span<const Complex> bins, std::size_t n)
    {
        if (n == 0)
            return {};
        if (bins.size() < n / 2 + 1)
            throw std::invalid_argument("inverseRealFft: need n / 2 + 1 bins");

        std::vector<Complex> data(n, Complex(0.0, 0.0));
        data[0] = Complex(bins[0].real(), 0.0);
        for (std::size_t k = 1; k <= n / 2; ++k)
        {
            if (2 * k == n)
            {
                data[k] = Complex(bins[k].real(), 0.0);
            }
            else
            {
                data[k] = bins[k];
                data[n - k] = std::conj(bins[k]);
            }
        }
        inverseFft(data);

        std::vector<double> out(n);
        for (std::size_t i = 0; i < n; ++i)
            out[i] = data[i].real();
        return out;
    }
}
