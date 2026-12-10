#include "spool_testaudio/Levels.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace spool::testaudio
{
    namespace
    {
        // a / b in dB, with an exact null at -inf and anything over silence at +inf.
        double ratioDb(double a, double b) noexcept
        {
            if (a == 0.0)
                return negativeInfinity;
            if (b == 0.0)
                return std::numeric_limits<double>::infinity();
            return 20.0 * std::log10(a / b);
        }
    }

    Level measureLevel(const Samples& x, std::size_t begin, std::size_t end)
    {
        Level level;
        level.range = clipRange(begin, end, x.size());
        level.peakIndex = level.range.begin;
        double sumSquares = 0.0;
        for (std::size_t i = level.range.begin; i < level.range.end; ++i)
        {
            const double a = std::abs(x[i]);
            if (a > level.peak)
            {
                level.peak = a;
                level.peakIndex = i;
            }
            sumSquares += x[i] * x[i];
        }
        if (level.range.size() > 0)
            level.rms = std::sqrt(sumSquares / static_cast<double>(level.range.size()));
        return level;
    }

    double Residual::peakDbRelative() const noexcept
    {
        return ratioDb(peak, referencePeak);
    }

    double Residual::rmsDbRelative() const noexcept
    {
        return ratioDb(rms, referenceRms);
    }

    Residual residual(const Samples& reference, const Samples& test, std::size_t begin, std::size_t end)
    {
        Residual r;
        r.range = clipRange(begin, end, std::min(reference.size(), test.size()));
        r.peakIndex = r.range.begin;
        double sumSquares = 0.0;
        double referenceSquares = 0.0;
        for (std::size_t i = r.range.begin; i < r.range.end; ++i)
        {
            const double d = test[i] - reference[i];
            const double a = std::abs(d);
            if (a > r.peak)
            {
                r.peak = a;
                r.peakIndex = i;
            }
            sumSquares += d * d;
            r.referencePeak = std::max(r.referencePeak, std::abs(reference[i]));
            referenceSquares += reference[i] * reference[i];
        }
        if (r.range.size() > 0)
        {
            const auto n = static_cast<double>(r.range.size());
            r.rms = std::sqrt(sumSquares / n);
            r.referenceRms = std::sqrt(referenceSquares / n);
        }
        return r;
    }

    Residual combineResiduals(std::span<const Residual> channels)
    {
        Residual all;
        if (channels.empty())
            return all;
        all.range = channels.front().range;
        all.peakIndex = channels.front().peakIndex;
        double meanSquare = 0.0;
        double referenceMeanSquare = 0.0;
        for (const Residual& c : channels)
        {
            if (c.peak > all.peak)
            {
                all.peak = c.peak;
                all.peakIndex = c.peakIndex;
            }
            all.referencePeak = std::max(all.referencePeak, c.referencePeak);
            meanSquare += c.rms * c.rms;
            referenceMeanSquare += c.referenceRms * c.referenceRms;
        }
        const auto count = static_cast<double>(channels.size());
        all.rms = std::sqrt(meanSquare / count);
        all.referenceRms = std::sqrt(referenceMeanSquare / count);
        return all;
    }
}
