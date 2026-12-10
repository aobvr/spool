// Fft.h: the radix-2 and Bluestein transforms against a direct DFT, and the real-signal helpers.

#include "spool_testaudio/Fft.h"
#include "spool_testaudio/Signals.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <stdexcept>
#include <vector>

namespace
{
    using spool::testaudio::Complex;

    std::vector<Complex> randomComplex(std::size_t n, std::uint64_t seed)
    {
        std::uint64_t state = seed;
        std::vector<Complex> v(n);
        for (auto& c : v)
        {
            const double re = 2.0 * spool::testaudio::nextUniform(state) - 1.0;
            const double im = 2.0 * spool::testaudio::nextUniform(state) - 1.0;
            c = Complex(re, im);
        }
        return v;
    }

    // X[k] = sum_n x[n] exp(-+2 pi i k n / N), each angle reduced exactly (k n mod N) first.
    std::vector<Complex> directDft(const std::vector<Complex>& x, bool inverse)
    {
        const std::size_t n = x.size();
        const double sign = inverse ? 1.0 : -1.0;
        std::vector<Complex> out(n, Complex(0.0, 0.0));
        for (std::size_t k = 0; k < n; ++k)
        {
            for (std::size_t j = 0; j < n; ++j)
            {
                const std::uint64_t kj = (static_cast<std::uint64_t>(k) * j) % n;
                const double angle = sign * 2.0 * std::numbers::pi * static_cast<double>(kj) / static_cast<double>(n);
                out[k] += x[j] * Complex(std::cos(angle), std::sin(angle));
            }
        }
        return out;
    }

    double maxAbsDifference(const std::vector<Complex>& a, const std::vector<Complex>& b)
    {
        double worst = 0.0;
        for (std::size_t i = 0; i < std::min(a.size(), b.size()); ++i)
            worst = std::max(worst, std::abs(a[i] - b[i]));
        return worst;
    }
}

TEST_CASE("fft matches a direct DFT for powers of two and other lengths", "[fft]")
{
    const std::size_t n = GENERATE(as<std::size_t>{}, 1, 2, 4, 8, 64, 1024, 3, 5, 7, 12, 100, 243, 1000);
    CAPTURE(n);
    const auto x = randomComplex(n, 1000 + n);

    auto forward = x;
    spool::testaudio::fft(forward);
    CHECK(maxAbsDifference(forward, directDft(x, false)) < 1e-10);

    // inverseFft is the scaled inverse: compare with the unscaled direct sum divided by n.
    auto inverse = x;
    spool::testaudio::inverseFft(inverse);
    auto expected = directDft(x, true);
    for (auto& v : expected)
        v /= static_cast<double>(n);
    CHECK(maxAbsDifference(inverse, expected) < 1e-12);
}

TEST_CASE("inverseFft undoes fft", "[fft]")
{
    const std::size_t n = GENERATE(as<std::size_t>{}, 16, 4096, 38400, 99991);
    CAPTURE(n);
    const auto x = randomComplex(n, 77);
    auto y = x;
    spool::testaudio::fft(y);
    spool::testaudio::inverseFft(y);
    CHECK(maxAbsDifference(x, y) < 1e-12);
}

TEST_CASE("realFft gives the first n / 2 + 1 bins and inverseRealFft undoes it", "[fft]")
{
    const std::size_t n = GENERATE(as<std::size_t>{}, 1, 2, 7, 8, 100, 1024, 38400);
    CAPTURE(n);
    const auto noise = spool::testaudio::whiteNoise(n, 1.0, 5);

    const auto bins = spool::testaudio::realFft(noise);
    REQUIRE(bins.size() == n / 2 + 1);

    std::vector<Complex> full(n);
    for (std::size_t i = 0; i < n; ++i)
        full[i] = Complex(noise[i], 0.0);
    spool::testaudio::fft(full);
    full.resize(n / 2 + 1);
    CHECK(maxAbsDifference(bins, full) < 1e-9);

    const auto back = spool::testaudio::inverseRealFft(bins, n);
    REQUIRE(back.size() == n);
    double worst = 0.0;
    for (std::size_t i = 0; i < n; ++i)
        worst = std::max(worst, std::abs(back[i] - noise[i]));
    CHECK(worst < 1e-12);
}

TEST_CASE("an FFT plan needs a power of two", "[fft]")
{
    CHECK_THROWS_AS(spool::testaudio::FftPlan(12), std::invalid_argument);
    CHECK_THROWS_AS(spool::testaudio::FftPlan(0), std::invalid_argument);
    CHECK(spool::testaudio::FftPlan(1).size() == 1);
    CHECK(spool::testaudio::nextPowerOfTwo(0) == 1);
    CHECK(spool::testaudio::nextPowerOfTwo(1025) == 2048);
    CHECK(spool::testaudio::isPowerOfTwo(4096));
    CHECK_FALSE(spool::testaudio::isPowerOfTwo(4095));
}
