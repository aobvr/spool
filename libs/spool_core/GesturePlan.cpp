#include "spool_core/GesturePlan.h"

#include <algorithm>
#include <cmath>
#include <initializer_list>

namespace spool
{
    namespace
    {
        constexpr Fix kOne{1, 0};

        double saneRate(double fs) noexcept
        {
            return fs > 0.0 && std::isfinite(fs) ? fs : 48000.0;
        }

        double saneBpm(double bpm) noexcept
        {
            return bpm > 0.0 && std::isfinite(bpm) ? bpm : 120.0;
        }

        double clampFinite(double x, double lo, double hi, double fallback) noexcept
        {
            return std::isfinite(x) ? std::clamp(x, lo, hi) : fallback;
        }

        Fix lesser(Fix a, Fix b) noexcept
        {
            return b < a ? b : a;
        }

        Fix greater(Fix a, Fix b) noexcept
        {
            return a < b ? b : a;
        }

        // 6.7: "Below 5 % speed the gain follows the rate, so the stop does not end on a DC step."
        double gainFor(double rate) noexcept
        {
            if (!(rate > 0.0))
                return 0.0;
            return rate >= GesturePlan::kSilentRate ? 1.0 : rate / GesturePlan::kSilentRate;
        }
    }

    const char* toString(GestureKind kind) noexcept
    {
        switch (kind)
        {
        case GestureKind::None:
            return "";
        case GestureKind::Stop:
            return "STOP";
        case GestureKind::Stopped:
            return "STOPPED";
        case GestureKind::Start:
            return "START";
        case GestureKind::Dip:
            return "DIP";
        case GestureKind::CatchUp:
            return "CATCH-UP";
        }
        return "";
    }

    // ---- GestureLatch ----

    GestureLatch::Line& GestureLatch::line(Trigger trigger) noexcept
    {
        switch (trigger)
        {
        case Trigger::Dip:
            return dip_;
        case Trigger::Return:
            return return_;
        case Trigger::Stop:
            break;
        }
        return stop_;
    }

    const GestureLatch::Line& GestureLatch::line(Trigger trigger) const noexcept
    {
        switch (trigger)
        {
        case Trigger::Dip:
            return dip_;
        case Trigger::Return:
            return return_;
        case Trigger::Stop:
            break;
        }
        return stop_;
    }

    void GestureLatch::note(Trigger trigger, bool on) noexcept
    {
        // The exchange makes each off-to-on transition one press, whichever threads note it.
        Line& l = line(trigger);
        const bool was = l.on.exchange(on, std::memory_order_acq_rel);
        if (on && !was && muted_.load(std::memory_order_acquire) == 0)
            l.presses.fetch_add(1, std::memory_order_acq_rel);
    }

    GestureLatch::Edges GestureLatch::take() noexcept
    {
        const auto taken = [](Line& l) {
            const std::uint32_t presses = l.presses.load(std::memory_order_acquire);
            const bool pressed = presses != l.taken;
            l.taken = presses;
            return pressed;
        };
        Edges e;
        e.stopPressed = taken(stop_);
        e.dipPressed = taken(dip_);
        e.returnPressed = taken(return_);
        return e;
    }

    bool GestureLatch::level(Trigger trigger) const noexcept
    {
        return line(trigger).on.load(std::memory_order_acquire);
    }

    void GestureLatch::mute() noexcept
    {
        muted_.fetch_add(1, std::memory_order_acq_rel);
    }

    void GestureLatch::unmute() noexcept
    {
        muted_.fetch_sub(1, std::memory_order_acq_rel);
    }

    void GestureLatch::discard() noexcept
    {
        for (Line* l : {&stop_, &dip_, &return_})
            l->taken = l->presses.load(std::memory_order_acquire);
    }

    // ---- GesturePlan: closed forms ----

    std::int64_t GesturePlan::samplesFor(double ms, double sampleRate) noexcept
    {
        const double samples = (std::isfinite(ms) ? ms : 0.0) / 1000.0 * saneRate(sampleRate);
        return std::max<std::int64_t>(1, std::llround(samples));
    }

    std::int64_t GesturePlan::dipSamples(double beats, double bpm, double sampleRate) noexcept
    {
        const double b = std::isfinite(beats) ? std::max(0.0, beats) : 0.0;
        return std::max<std::int64_t>(1, std::llround(b * 60.0 * saneRate(sampleRate) / saneBpm(bpm)));
    }

    double GesturePlan::rampGround(double a, double b, std::int64_t length, double rate) noexcept
    {
        // Each sample runs at the ramp's value at its middle, so the sum is exact for a straight line.
        return 0.5 * (a + b) * static_cast<double>(std::max<std::int64_t>(0, length)) * rate;
    }

    double GesturePlan::startBank(double rate, std::int64_t startSamples) noexcept
    {
        return rampGround(1.0, 1.0, startSamples, rate) - rampGround(0.0, 1.0, startSamples, rate);
    }

    double GesturePlan::nextGridLine(double ppq, double grid) noexcept
    {
        if (!std::isfinite(ppq) || !(grid > 0.0) || !std::isfinite(grid))
            return ppq;
        return std::ceil((ppq - kGridTolerance) / grid) * grid;
    }

    std::int64_t GesturePlan::findReturnPoint(const TagTable& tags, std::int64_t from, std::int64_t to,
                                              double boundary) noexcept
    {
        const std::int64_t count = tags.size();
        if (count == 0 || !std::isfinite(boundary))
            return -1;
        from = std::max(from, tags.oldest());
        to = std::min(to, tags.next());
        if (from >= to)
            return -1;

        // The entry holding `from`: the last one at or before it (entries are in write order).
        std::int64_t first = 0;
        if (tags.entry(0).w <= from)
        {
            std::int64_t lo = 0;
            std::int64_t hi = count - 1;
            while (lo < hi)
            {
                const std::int64_t mid = lo + (hi - lo + 1) / 2;
                if (tags.entry(mid).w <= from)
                    lo = mid;
                else
                    hi = mid - 1;
            }
            first = lo;
        }

        const double goal = boundary - kGridTolerance;
        const double fs = tags.sampleRate();
        bool havePrevious = false;
        double expected = 0.0; // the previous entry's PPQ carried on to this entry's start
        for (std::int64_t i = first; i < count; ++i)
        {
            const TagTable::Entry& e = tags.entry(i);
            const std::int64_t entryEnd = i + 1 < count ? tags.entry(i + 1).w : tags.next();
            const std::int64_t segmentFrom = std::max(from, e.w);
            const std::int64_t segmentEnd = std::min(entryEnd, to);
            const bool playing = (e.flags & TagTable::kPlaying) != 0;
            const bool hasPpq = (e.flags & TagTable::kHasPpq) != 0;
            const double slope = playing && hasPpq ? static_cast<double>(e.bpm) / (60.0 * fs) : 0.0;
            if (segmentFrom < segmentEnd)
            {
                // The audio stops there, or the heard PPQ steps back (a loop's wrap, or a seek): the loop's start counts
                // as the next bar.
                if (!playing)
                    return segmentFrom;
                if (hasPpq && havePrevious && segmentFrom == e.w && e.ppq < expected - kWrapBeats)
                    return segmentFrom;
                if (hasPpq)
                {
                    const auto ppqAt = [&](std::int64_t w) { return e.ppq + static_cast<double>(w - e.w) * slope; };
                    if (ppqAt(segmentFrom) >= goal)
                        return segmentFrom;
                    if (slope > 0.0)
                    {
                        const double need = (goal - e.ppq) / slope;
                        if (need < static_cast<double>(segmentEnd - e.w))
                        {
                            std::int64_t w = std::max(segmentFrom, e.w + static_cast<std::int64_t>(std::ceil(need)));
                            while (w > segmentFrom && ppqAt(w - 1) >= goal)
                                --w;
                            while (w < segmentEnd && ppqAt(w) < goal)
                                ++w;
                            if (w < segmentEnd)
                                return w;
                        }
                    }
                }
            }
            havePrevious = playing && hasPpq;
            expected = e.ppq + static_cast<double>(entryEnd - e.w) * slope;
            if (segmentEnd >= to)
                break;
        }
        return -1;
    }

    // ---- GesturePlan: state ----

    void GesturePlan::prepare(double sampleRate) noexcept
    {
        fs_ = saneRate(sampleRate);
        stopLength_ = samplesFor(500.0, fs_);
        startLength_ = samplesFor(500.0, fs_);
        bendGlide_ = samplesFor(kBendGlideMs, fs_);
        bend_ = 1.0;
        bendTarget_ = 1.0;
        bendStep_ = 0.0;
        bendLeft_ = 0;
        stopLevel_ = false;
        stops_ = 0;
        starts_ = 0;
        dips_ = 0;
        reset();
    }

    void GesturePlan::reset() noexcept
    {
        stopPress_ = false;
        dipPress_ = false;
        cancel();
    }

    void GesturePlan::cancel() noexcept
    {
        kind_ = GestureKind::None;
        k_ = 0;
        length_ = 0;
        factor_ = 1.0;
    }

    void GesturePlan::control(const GestureControls& controls, double bpm) noexcept
    {
        stopLength_ = samplesFor(clampFinite(controls.stopMs, 20.0, 4000.0, 500.0), fs_);
        startLength_ = samplesFor(clampFinite(controls.startMs, 20.0, 4000.0, 500.0), fs_);
        dipRatio_ = clampFinite(controls.dipRatio, 0.25, 0.9, 0.5);
        dipBeats_ = clampFinite(controls.dipBeats, 1.0, 16.0, 4.0);
        bendRange_ = clampFinite(controls.bendRangePct, 1.0, 16.0, 4.0) / 100.0;
        bpm_ = saneBpm(bpm);
        stopLevel_ = controls.stop;
        stopPress_ = stopPress_ || controls.stopPressed;
        dipPress_ = dipPress_ || controls.dipPressed;

        const double target = 1.0 + clampFinite(controls.bend, -1.0, 1.0, 0.0) * bendRange_;
        if (target != bendTarget_)
        {
            bendTarget_ = target;
            bendLeft_ = bendGlide_;
            bendStep_ = (target - bend_) / static_cast<double>(bendGlide_);
        }
    }

    double GesturePlan::nextBend() noexcept
    {
        if (bendLeft_ > 0)
        {
            --bendLeft_;
            bend_ = bendLeft_ == 0 ? bendTarget_ : bend_ + bendStep_;
        }
        return bend_;
    }

    bool GesturePlan::busy() const noexcept
    {
        return kind_ != GestureKind::None || stopPress_ || dipPress_;
    }

    std::int64_t GesturePlan::remaining() const noexcept
    {
        switch (kind_)
        {
        case GestureKind::Stop:
        case GestureKind::Start:
        case GestureKind::Dip:
            return std::max<std::int64_t>(0, length_ - k_);
        case GestureKind::None:
        case GestureKind::Stopped:
        case GestureKind::CatchUp:
            break;
        }
        return -1;
    }

    void GesturePlan::beginStop(double fromFactor) noexcept
    {
        // From the factor the head has, with the stop's slope: a ramp from 1 takes the stop time.
        ++stops_;
        from_ = clampFinite(fromFactor, 0.0, kMaxRate, 1.0);
        to_ = 0.0;
        k_ = 0;
        length_ = std::max<std::int64_t>(1, std::llround(from_ * static_cast<double>(stopLength_)));
        kind_ = from_ > 0.0 ? GestureKind::Stop : GestureKind::Stopped;
    }

    Fix GesturePlan::beginStart(double rate, const Bounds& bounds) noexcept
    {
        // 6.7: the spin-up covers r T / 2 less than steady playback, so the head starts r T / 2 ahead of it, and no
        // nearer than the wall: this sample reads at most newest - L_D, one before the next sample's wall.
        ++starts_;
        kind_ = GestureKind::Start;
        k_ = 0;
        length_ = startLength_;
        from_ = 0.0;
        to_ = 1.0;
        const Fix ground = fromDouble(rampGround(0.0, 1.0, length_, rate));
        const Fix wallNow = sub(bounds.wall, kOne);
        const Fix place = lesser(add(shadow_, ground), wallNow);
        planEnd_ = add(place, ground);
        return place;
    }

    bool GesturePlan::advance(double requested, Fix p, const Bounds& bounds, Step& step) noexcept
    {
        const double r = clampFinite(requested, 0.0, kMaxRate, 1.0);

        // A press begins a move, or changes the one in progress.
        if (kind_ == GestureKind::None)
        {
            if (stopPress_)
            {
                shadow_ = p;
                beginStop(1.0);
            }
            else if (dipPress_)
            {
                shadow_ = p;
                ++dips_;
                kind_ = GestureKind::Dip;
                k_ = 0;
                length_ = dipSamples(dipBeats_, bpm_, fs_);
            }
            else
                return false;
        }
        else if (stopPress_ && (kind_ == GestureKind::Start || kind_ == GestureKind::Dip || kind_ == GestureKind::CatchUp))
        {
            // A stop during a start, a dip or its catch-up ramps down from the rate the head has; the shadow runs on.
            beginStop(factor_);
        }
        stopPress_ = false;
        dipPress_ = false; // a dip pressed while a move runs is dropped

        // Steady playback at the next sample: at the speed, never past the wall; lost beyond the far wall, it rests.
        Fix shadowNext = lesser(add(shadow_, fromDouble(r)), bounds.wall);
        if (!(bounds.farWall < shadowNext))
            shadowNext = bounds.rest;

        Fix at = p;
        Fix next = p;
        double gain = 1.0;
        bool landed = false;
        double late = 0.0;
        if (kind_ == GestureKind::Stopped && !stopLevel_)
            at = beginStart(r, bounds);
        const GestureKind kind = kind_;
        switch (kind_)
        {
        case GestureKind::Stop:
        case GestureKind::Start:
        {
            const double f = from_ + (to_ - from_) * (static_cast<double>(k_) + 0.5) / static_cast<double>(length_);
            next = lesser(add(at, fromDouble(r * f)), greater(bounds.wall, at));
            gain = gainFor(toDouble(sub(next, at)));
            factor_ = f;
            if (++k_ >= length_)
            {
                if (kind_ == GestureKind::Stop)
                {
                    kind_ = GestureKind::Stopped;
                    factor_ = 0.0;
                }
                else
                {
                    // Landed: on the shadow (the last sub-sample of rounding is taken out), or late, on the plan.
                    landed = true;
                    if (std::abs(toDouble(sub(shadowNext, next))) <= kLandingTolerance)
                        next = shadowNext;
                    else
                    {
                        if (std::abs(toDouble(sub(planEnd_, next))) <= kLandingTolerance &&
                            !(greater(bounds.wall, at) < planEnd_))
                            next = planEnd_;
                        const double behind = toDouble(sub(shadowNext, next));
                        late = behind > kLandingTolerance ? behind : 0.0;
                    }
                    cancel();
                }
            }
            break;
        }
        case GestureKind::Stopped:
            // Silent; the head keeps its lag, so nothing it does not play piles up against the far wall.
            next = add(p, kOne);
            gain = 0.0;
            factor_ = 0.0;
            break;
        case GestureKind::Dip:
            next = lesser(add(p, fromDouble(r * dipRatio_)), greater(bounds.wall, p));
            factor_ = dipRatio_;
            if (++k_ >= length_)
            {
                kind_ = GestureKind::CatchUp;
                k_ = 0;
                length_ = 0;
            }
            break;
        case GestureKind::CatchUp:
        {
            // 6.6.3's Catch-up: no jump, twice the speed (at most 2x) until the head is where steady playback is, landing
            // on it exactly; at the wall if steady playback ran into it.
            const Fix target = lesser(shadowNext, bounds.wall);
            const Fix fast = add(p, fromDouble(std::min(kCatchUp * r, kMaxRate)));
            if (target < fast || target == fast)
            {
                next = target < p ? lesser(add(p, fromDouble(r)), bounds.wall) : target;
                landed = true;
            }
            else
                next = fast;
            factor_ = r > 0.0 ? toDouble(sub(next, p)) / r : 1.0;
            if (landed)
                cancel();
            break;
        }
        case GestureKind::None:
            break;
        }
        shadow_ = shadowNext;

        step.at = at;
        step.next = next;
        step.rate = toDouble(sub(next, at));
        step.gain = gain;
        step.landed = landed;
        step.late = late;
        step.kind = kind;
        return true;
    }
}
