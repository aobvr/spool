#include "spool_core/RatioPipeline.h"

#include "spool_core/Units.h"

#include <algorithm>
#include <cmath>

namespace spool
{
    // ---- TwoPoleGlide ----

    double TwoPoleGlide::coefficientFor(double glideMs, double sampleRate) noexcept
    {
        return 1.0 - std::exp(-6.0 / (glideMs / 1000.0 * sampleRate));
    }

    void TwoPoleGlide::reset(double value) noexcept
    {
        y1_ = value;
        y2_ = value;
        settled_ = true;
    }

    void TwoPoleGlide::clampTo(double lo, double hi) noexcept
    {
        y1_ = std::clamp(y1_, lo, hi);
        y2_ = std::clamp(y2_, lo, hi);
    }

    double TwoPoleGlide::next(double x) noexcept
    {
        if (std::abs(x - y1_) < kSettleCents && std::abs(x - y2_) < kSettleCents)
            return snap(x);
        const double y1 = y1_ + a_ * (x - y1_);
        const double y2 = y2_ + a_ * (y1 - y2_);
        if (y1 == y1_ && y2 == y2_)
            return snap(x); // stalled: neither stage can get closer in double precision
        y1_ = y1;
        y2_ = y2;
        settled_ = false;
        return y2_;
    }

    double TwoPoleGlide::snap(double x) noexcept
    {
        y1_ = x;
        y2_ = x;
        settled_ = true;
        return x;
    }

    // ---- RatioPipeline ----

    void RatioPipeline::prepare(double sampleRate, int maxBlockSize)
    {
        if (sampleRate > 0.0 && std::isfinite(sampleRate))
            sampleRate_ = sampleRate;
        delay_ = std::clamp<std::int64_t>(maxBlockSize, 1, kMaxDelay);
        knots_.prepare(delay_);
        glide_.setCoefficient(TwoPoleGlide::coefficientFor(glideMs_, sampleRate_));
        restart();
    }

    void RatioPipeline::setGlideMs(double ms) noexcept
    {
        if (std::isnan(ms))
            return;
        glideMs_ = std::clamp(ms, kMinGlideMs, kMaxGlideMs);
        glide_.setCoefficient(TwoPoleGlide::coefficientFor(glideMs_, sampleRate_));
    }

    void RatioPipeline::setRange(double minRatio, double maxRatio) noexcept
    {
        if (!(minRatio > 0.0) || !(maxRatio >= minRatio) || !std::isfinite(maxRatio))
            return;
        minRatio_ = minRatio;
        maxRatio_ = maxRatio;
        minCents_ = units::centsFromRatio(minRatio);
        maxCents_ = units::centsFromRatio(maxRatio);
        glide_.clampTo(minCents_, maxCents_);
        memoCents_ = kNoMemo; // the memo's rate was clamped to the old range
    }

    void RatioPipeline::restart() noexcept
    {
        knots_.clear();
        glide_.reset(0.0);
        now_ = 0;
        fresh_ = true;
        target_ = 0.0;
        rate_ = 1.0;
        memoCents_ = kNoMemo;
    }

    void RatioPipeline::addKnot(double cents) noexcept
    {
        addValue(cents);
    }

    void RatioPipeline::stepTo(double cents) noexcept
    {
        // The value to repeat if this one is NaN is taken before the knots go.
        const double previous = knots_.empty() ? glide_.value() : knots_.back().v;
        knots_.clear();
        addValue(std::isnan(cents) ? previous : cents);
    }

    void RatioPipeline::addValue(double cents) noexcept
    {
        if (std::isnan(cents))
            cents = knots_.empty() ? glide_.value() : knots_.back().v;
        const double v = clampCents(cents);
        // Until a sample has been taken after the first knot, every knot restarts the glide settled at its value,
        // so an empty block's knot followed by its successor's at the same sample leaves only the later value.
        if (fresh_)
            glide_.reset(v);
        knots_.add(now_, v);
    }

    double RatioPipeline::clampCents(double cents) const noexcept
    {
        return std::clamp(cents, minCents_, maxCents_);
    }

    double RatioPipeline::next() noexcept
    {
        // No knot yet: x is where the glide rests, so nothing moves.
        const bool noKnot = knots_.empty();
        const double x = noKnot ? glide_.value() : clampCents(knots_.valueAt(now_ - delay_));
        fresh_ = fresh_ && noKnot;
        const double c = glide_.next(x);
        ++now_;
        target_ = x;
        if (!(c == memoCents_))
        {
            memoCents_ = c;
            memoRate_ = std::clamp(units::ratioFromCents(c), minRatio_, maxRatio_);
        }
        rate_ = memoRate_;
        return rate_;
    }

    void RatioPipeline::process(std::span<double> rates) noexcept
    {
        for (double& r : rates)
            r = next();
    }
}
