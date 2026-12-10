#include "spool_core/SincTable.h"

#include <cmath>
#include <numbers>
#include <stdexcept>

namespace spool
{
    namespace
    {
        // The modified Bessel function of the first kind, order 0: the sum over k of ((x / 2)^k / k!)^2.
        // Every term is positive, so the sum converges without cancellation.
        double besselI0(double x) noexcept
        {
            const double quarterSquare = 0.25 * x * x;
            double term = 1.0;
            double sum = 1.0;
            for (int k = 1; k < 1000; ++k)
            {
                term *= quarterSquare / (static_cast<double>(k) * static_cast<double>(k));
                sum += term;
                if (term <= sum * 1e-17)
                    break;
            }
            return sum;
        }

        // Kaiser's beta for a stopband of attenuationDb. 7.1 uses the first branch, 0.1102 (A - 8.7): 10.06 for
        // 100 dB and 12.27 for 120 dB.
        double kaiserBeta(double attenuationDb) noexcept
        {
            if (attenuationDb > 50.0)
                return 0.1102 * (attenuationDb - 8.7);
            if (attenuationDb >= 21.0)
                return 0.5842 * std::pow(attenuationDb - 21.0, 0.4) + 0.07886 * (attenuationDb - 21.0);
            return 0.0;
        }
    }

    SincTable::SincTable(int zeroCrossings, double attenuationDb, int pointsPerZeroCrossing)
        : zeroCrossings_(zeroCrossings),
          pointsPerZeroCrossing_(pointsPerZeroCrossing),
          attenuationDb_(attenuationDb),
          beta_(kaiserBeta(attenuationDb))
    {
        if (zeroCrossings < 1 || zeroCrossings > kMaxZeroCrossings)
            throw std::invalid_argument("SincTable: zeroCrossings must be 1 to 64");
        if (!(attenuationDb > 0.0) || !std::isfinite(attenuationDb))
            throw std::invalid_argument("SincTable: attenuationDb must be positive and finite");
        if (pointsPerZeroCrossing != kLivePointsPerZeroCrossing && pointsPerZeroCrossing != kPrintPointsPerZeroCrossing)
            throw std::invalid_argument("SincTable: pointsPerZeroCrossing must be 512 or 4000");

        const int points = pointsPerZeroCrossing;
        const int last = zeroCrossings * points; // the entry of u = Z
        // g(Z) = 0 and the guard entry after it stay zero.
        table_.assign(static_cast<std::size_t>(last) + 2, 0.0f);

        const double i0Beta = besselI0(beta_);
        for (int j = 0; j < last; ++j)
        {
            const int whole = j / points;
            const int part = j % points;
            double g = 0.0;
            if (part == 0)
            {
                // sinc is exactly 1 at 0 and exactly 0 at every other whole u.
                g = whole == 0 ? 1.0 : 0.0;
            }
            else
            {
                const double u = static_cast<double>(j) / points;
                // sin(pi u) from the fractional part, so the argument stays below pi:
                // sin(pi (n + r)) = (-1)^n sin(pi r).
                const double sine = std::sin(std::numbers::pi * static_cast<double>(part) / points);
                const double sinc = ((whole & 1) != 0 ? -sine : sine) / (std::numbers::pi * u);
                const double v = u / zeroCrossings;
                g = sinc * besselI0(beta_ * std::sqrt(1.0 - v * v)) / i0Beta;
            }
            table_[static_cast<std::size_t>(j)] = static_cast<float>(g);
        }
    }

    const SincTable& SincTable::live()
    {
        static const SincTable table(32, 100.0, kLivePointsPerZeroCrossing);
        return table;
    }

    const SincTable& SincTable::print()
    {
        static const SincTable table(64, 120.0, kPrintPointsPerZeroCrossing);
        return table;
    }
}
