#include "spool_testaudio/Windows.h"

#include "spool_testaudio/Filters.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace spool::testaudio
{
    namespace
    {
        // x = 2 pi n / (m - 1), the angle of symmetric cosine windows.
        double angle(std::size_t n, std::size_t m)
        {
            return 2.0 * std::numbers::pi * static_cast<double>(n) / static_cast<double>(m - 1);
        }
    }

    std::vector<double> windowHann(std::size_t m)
    {
        if (m <= 1)
            return std::vector<double>(m, 1.0);
        std::vector<double> w(m);
        for (std::size_t n = 0; n < m; ++n)
            w[n] = 0.5 - 0.5 * std::cos(angle(n, m));
        return w;
    }

    std::vector<double> windowKaiser(std::size_t m, double beta)
    {
        if (m <= 1)
            return std::vector<double>(m, 1.0);
        std::vector<double> w(m);
        const double denominator = besselI0(beta);
        for (std::size_t n = 0; n < m; ++n)
        {
            const double v = 2.0 * static_cast<double>(n) / static_cast<double>(m - 1) - 1.0;
            w[n] = besselI0(beta * std::sqrt(std::max(0.0, 1.0 - v * v))) / denominator;
        }
        return w;
    }

    std::vector<double> windowBlackmanHarris(std::size_t m)
    {
        if (m <= 1)
            return std::vector<double>(m, 1.0);
        std::vector<double> w(m);
        for (std::size_t n = 0; n < m; ++n)
        {
            const double x = angle(n, m);
            w[n] = 0.35875 - 0.48829 * std::cos(x) + 0.14128 * std::cos(2.0 * x) - 0.01168 * std::cos(3.0 * x);
        }
        return w;
    }
}
