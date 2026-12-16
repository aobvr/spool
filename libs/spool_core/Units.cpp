#include "spool_core/Units.h"

#include "spool_core/KeyMath.h"

#include <cmath>
#include <format>
#include <limits>

namespace spool::units
{
    // ---- 8.2 ----

    double percentFromRatio(double r) noexcept
    {
        return (r - 1.0) * 100.0;
    }

    double ratioFromPercent(double percent) noexcept
    {
        return 1.0 + percent / 100.0;
    }

    double centsFromRatio(double r) noexcept
    {
        return 1200.0 * std::log2(r);
    }

    double ratioFromCents(double cents) noexcept
    {
        return std::exp2(cents / 1200.0);
    }

    double semitonesFromRatio(double r) noexcept
    {
        return 12.0 * std::log2(r);
    }

    double ratioFromSemitones(double semitones) noexcept
    {
        return std::exp2(semitones / 12.0);
    }

    double bpmOut(double inBpm, double r) noexcept
    {
        return inBpm * r;
    }

    double bpmIn(double outBpm, double r) noexcept
    {
        return outBpm / r;
    }

    double ratioFromBpmPair(double inBpm, double outBpm) noexcept
    {
        return outBpm / inBpm;
    }

    double lengthOut(double inLength, double r) noexcept
    {
        return inLength / r;
    }

    double ratioFromLengths(double inLength, double outLength) noexcept
    {
        return inLength / outLength;
    }

    double a4BecomesHz(double r) noexcept
    {
        return kConcertA4Hz * r;
    }

    double ratioFromA4Hz(double a4Hz) noexcept
    {
        return a4Hz / kConcertA4Hz;
    }

    double hzTo(double fromHz, double r) noexcept
    {
        return fromHz * r;
    }

    double ratioFromHzPair(double fromHz, double toHz) noexcept
    {
        return toHz / fromHz;
    }

    double equivalentA4Hz(double residualCents) noexcept
    {
        return kConcertA4Hz * ratioFromCents(residualCents);
    }

    double tuningCentsFromA4Hz(double a4Hz) noexcept
    {
        return centsFromRatio(ratioFromA4Hz(a4Hz));
    }

    double ratioFromTurntable(double rpmCut, double rpmPlay) noexcept
    {
        return rpmPlay / rpmCut;
    }

    // ---- 8.1 ----

    double totalRatio(double tempoRatio, double cents) noexcept
    {
        return tempoRatio * ratioFromCents(cents);
    }

    double offsetForTotal(double typedRatio, double tempoRatio) noexcept
    {
        return centsFromRatio(typedRatio / tempoRatio);
    }

    double speedForResultBpm(double typedResultBpm, double sourceBpm) noexcept
    {
        return centsFromRatio(typedResultBpm / sourceBpm);
    }

    // ---- 8.5 ----

    double hostWideLowPercent(double rhoFloor) noexcept
    {
        return (rhoFloor - 1.0) * 100.0;
    }

    FaderSpan faderSpan(FaderRange range, double wideLowPercent, double customPercent) noexcept
    {
        switch (range)
        {
        case FaderRange::Pct6:
            return {-6.0, 6.0, 0.02};
        case FaderRange::Pct8:
            return {-8.0, 8.0, 0.05};
        case FaderRange::Pct10:
            return {-10.0, 10.0, 0.05};
        case FaderRange::Pct16:
            return {-16.0, 16.0, 0.05};
        case FaderRange::Wide:
            return {wideLowPercent, 100.0, 0.5};
        case FaderRange::Custom:
        {
            double span = customPercent;
            if (! (span >= 1.0))  // also NaN
                span = 1.0;
            if (span > 100.0)
                span = 100.0;
            return {-span, span, 0.05};
        }
        }
        return {-10.0, 10.0, 0.05};
    }

    double nextWholePercentCents(double cents, int direction) noexcept
    {
        if (! std::isfinite(cents) || direction == 0)
            return std::numeric_limits<double>::quiet_NaN();
        // On the grid: the nearest whole percent is within kExactCents of the total, measured in cents.
        const double percent = percentFromRatio(ratioFromCents(cents));
        const double nearest = std::round(percent);
        const bool onGrid =
            nearest > -100.0 && std::abs(centsFromRatio(ratioFromPercent(nearest)) - cents) < keys::kExactCents;
        double next = 0.0;
        if (direction > 0)
            next = onGrid ? nearest + 1.0 : std::ceil(percent);
        else
            next = onGrid ? nearest - 1.0 : std::floor(percent);
        if (! (next > -100.0))
            return std::numeric_limits<double>::quiet_NaN();
        return centsFromRatio(ratioFromPercent(next));
    }

    // ---- 8.4 ----

    std::string formatFixed(double value, int decimals, bool withSign)
    {
        if (! std::isfinite(value))
            return "-";
        const int places = decimals < 0 ? 0 : (decimals > 17 ? 17 : decimals);
        if (value == 0.0)  // also -0.0: zero has no sign
            return std::format("{:.{}f}", 0.0, places);
        if (withSign)
            return std::format("{:+.{}f}", value, places);
        return std::format("{:.{}f}", value, places);
    }

    std::string formatRatio(double r)
    {
        return formatFixed(r, 6, false);
    }

    std::string formatPercent(double percent)
    {
        return formatFixed(percent, 3, true);
    }

    std::string formatCents(double cents)
    {
        return formatFixed(cents, 2, true);
    }

    std::string formatSemitones(double semitones)
    {
        return formatFixed(semitones, 3, true);
    }

    std::string formatBpm(double bpm)
    {
        return formatFixed(bpm, 3, false);
    }

    std::string formatHz(double hz)
    {
        return formatFixed(hz, 2, false);
    }

    std::string formatSemitonesAndCents(double cents)
    {
        if (! std::isfinite(cents))
            return "-";
        const int n = keys::nearestSemitone(cents);
        const double residual = cents - 100.0 * n;
        std::string text = n == 0 ? std::string("0 st") : std::format("{:+d} st", n);
        if (std::abs(residual) < keys::kExactCents)
            return text;
        return text + " " + formatFixed(residual, 1, true) + " c";
    }

    std::string formatLatency(int samples, double sampleRate)
    {
        if (! (sampleRate > 0.0) || ! std::isfinite(sampleRate))
            return std::format("{} smp", samples);
        return std::format("{} smp {:.2f} ms", samples, samples * 1000.0 / sampleRate);
    }
}
