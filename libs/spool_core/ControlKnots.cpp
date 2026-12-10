#include "spool_core/ControlKnots.h"

#include <algorithm>

namespace spool
{
    void ControlKnots::prepare(std::int64_t delay)
    {
        const std::int64_t d = std::max<std::int64_t>(delay, 0);
        knots_.assign(static_cast<std::size_t>(d) + 2, Knot{});
        head_ = 0;
        count_ = 0;
    }

    void ControlKnots::clear() noexcept
    {
        head_ = 0;
        count_ = 0;
    }

    void ControlKnots::add(std::int64_t t, double v) noexcept
    {
        if (knots_.empty())
            return;
        if (count_ > 0)
        {
            Knot& newest = knots_[indexOf(count_ - 1)];
            if (t == newest.t)
            {
                newest.v = v;
                return;
            }
            if (t < newest.t)
                clear();
        }
        if (count_ == knots_.size())
            popFront();
        knots_[indexOf(count_)] = Knot{t, v};
        ++count_;
    }

    double ControlKnots::valueAt(std::int64_t t) noexcept
    {
        if (count_ == 0)
            return 0.0;
        // Drop the knots that only earlier times needed: keep the newest knot at or before t.
        while (count_ >= 2 && knots_[indexOf(1)].t <= t)
            popFront();
        const Knot& k0 = knots_[head_];
        if (count_ == 1 || t <= k0.t)
            return k0.v;
        // k0.t < t < k1.t: numpy's interp, slope * (t - t0) + v0, which is v0 exactly when v1 == v0.
        const Knot& k1 = knots_[indexOf(1)];
        const double slope = (k1.v - k0.v) / static_cast<double>(k1.t - k0.t);
        return slope * static_cast<double>(t - k0.t) + k0.v;
    }

    void ControlKnots::popFront() noexcept
    {
        head_ = indexOf(1);
        --count_;
    }
}
