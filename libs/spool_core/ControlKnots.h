#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace spool
{
    // Control knots (DESIGN 7.3). Hosts deliver tempo and automation once per block, so every block-rate
    // control value is a knot at its true time, the block's first sample, and the value in between is the
    // straight line through the two knots around it:
    //
    //     x(t) = v_k + (v_k+1 - v_k) (t - t_k) / (t_k+1 - t_k),    t_k <= t < t_k+1
    //
    // computed in the slope form of numpy's interp, which the DSP review's model used [rev-dsp F5]. Before
    // the first knot the value is the first knot's, and at or after the last knot it is the last knot's. At a
    // knot's own time the value is that knot's value exactly, and between two equal knots it is that value
    // exactly, so a constant control reads back bit for bit.
    //
    // The ratio pipeline reads the knots a fixed delay D (the prepared maximum block size) behind the newest
    // one, so the knot after the time it reads is always known. Queries go forward in time, and a query drops
    // the knots that only earlier times needed. Knots are at least one sample apart, so a query at t0 - D, made
    // after the knot at t0 was added, can need at most the D + 1 knots at t0 - D .. t0; one more, the knot the
    // previous query stood on, is still held when the new knot arrives. prepare(D) makes room for D + 2, which
    // is enough for any block partition, down to one-sample blocks.
    //
    // A discontinuity (a host PPQ jump, a transport start) clears the knots before the new one is added, so the
    // new value is a step rather than a line from the old value.
    //
    // add, clear and valueAt are noexcept, allocation-free and lock-free: safe on the audio thread. prepare
    // allocates.
    class ControlKnots
    {
    public:
        struct Knot
        {
            std::int64_t t = 0; // the sample time of the block's first sample
            double v = 0.0;     // the control value, in cents
        };

        // Room for the knots that queries `delay` samples behind the newest knot can need (delay + 2; a delay
        // below 0 counts as 0). Clears. Not real-time.
        void prepare(std::int64_t delay);

        // Drops every knot. Used at a discontinuity, just before the new knot is added.
        void clear() noexcept;

        // Appends the knot (t, v). A knot at the time of the newest knot replaces its value (an empty block
        // followed by the block that starts at the same sample). A knot earlier than the newest one means the
        // caller's clock went back: the knots restart at it, as after clear(). When the room is full (only if
        // queries fall more than the prepared delay behind) the oldest knot is dropped. Before prepare there is
        // room for none, and the knot is ignored.
        void add(std::int64_t t, double v) noexcept;

        // The value at time t, as above. Queries must not go back in time; knots before the one at or before t
        // are dropped. With no knots the value is 0.
        [[nodiscard]] double valueAt(std::int64_t t) noexcept;

        [[nodiscard]] bool empty() const noexcept { return count_ == 0; }
        [[nodiscard]] std::size_t size() const noexcept { return count_; }
        [[nodiscard]] std::size_t capacity() const noexcept { return knots_.size(); }

        // The oldest and the newest knot. Not to be called when empty().
        [[nodiscard]] const Knot& front() const noexcept { return knots_[head_]; }
        [[nodiscard]] const Knot& back() const noexcept { return knots_[indexOf(count_ - 1)]; }

    private:
        [[nodiscard]] std::size_t indexOf(std::size_t i) const noexcept
        {
            const std::size_t j = head_ + i;
            return j < knots_.size() ? j : j - knots_.size();
        }

        void popFront() noexcept;

        std::vector<Knot> knots_; // a ring of capacity() knots, the oldest at head_
        std::size_t head_ = 0;
        std::size_t count_ = 0;
    };
}
