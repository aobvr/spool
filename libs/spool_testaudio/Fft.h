#pragma once

// Discrete Fourier transforms in double precision, for the spectral measurements, the
// cross-correlation of the alignment and FFT convolution.

#include <complex>
#include <cstddef>
#include <span>
#include <vector>

namespace spool::testaudio
{
    using Complex = std::complex<double>;

    [[nodiscard]] bool isPowerOfTwo(std::size_t n) noexcept;

    // The smallest power of two that is >= n (1 for n = 0).
    [[nodiscard]] std::size_t nextPowerOfTwo(std::size_t n) noexcept;

    // A radix-2 transform of one power-of-two size, with its twiddle factors computed once. Each
    // factor is computed directly from its angle, never by recurrence.
    class FftPlan
    {
    public:
        explicit FftPlan(std::size_t size);

        [[nodiscard]] std::size_t size() const noexcept { return size_; }

        // In place: X[k] = sum_n x[n] exp(-2 pi i k n / N).
        void forward(Complex* data) const;
        // In place and unscaled: x[n] = sum_k X[k] exp(+2 pi i k n / N). Divide by N for the inverse.
        void inverseUnscaled(Complex* data) const;

    private:
        void transform(Complex* data, bool inverse) const;

        std::size_t size_;
        std::vector<Complex> twiddles_; // exp(-2 pi i k / N), k < N / 2
    };

    // In-place transforms of any length:
    //   fft         X[k] = sum_n x[n] exp(-2 pi i k n / N)
    //   inverseFft  x[n] = (1 / N) sum_k X[k] exp(+2 pi i k n / N)
    // Powers of two use the radix-2 transform; other lengths use Bluestein's algorithm, so the bins
    // are those of numpy.fft for every length.
    void fft(std::vector<Complex>& data);
    void inverseFft(std::vector<Complex>& data);

    // The N / 2 + 1 bins of the transform of a real signal (numpy.fft.rfft).
    [[nodiscard]] std::vector<Complex> realFft(std::span<const double> signal);

    // The real signal of length n whose realFft is bins (numpy.fft.irfft with n given). The
    // imaginary parts of the DC bin and, for even n, of the Nyquist bin are ignored.
    [[nodiscard]] std::vector<double> inverseRealFft(std::span<const Complex> bins, std::size_t n);
}
