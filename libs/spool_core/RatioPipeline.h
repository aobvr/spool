#pragma once

#include "spool_core/ControlKnots.h"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>

namespace spool
{
    // The two-pole glide of DESIGN 7.3: two one-pole filters in cascade on a value in cents,
    //
    //     y1 += a (x - y1);   y2 += a (y1 - y2);   a = 1 - exp(-6 / (Glide * fs))
    //
    // whose output y2 is snapped to x when both stages are within kSettleCents of it. From then on the output
    // is x itself, bit for bit, for as long as x stays ("settled"). A step reaches 99 % in about 1.106 times
    // the Glide, and a ramp comes out 2 (1 - a) / a samples late (about Glide * fs / 3).
    //
    // The output is also snapped when an update would move neither stage. With slow glides at large values
    // double precision runs out before 1e-9 c: an increment a (x - y) below half a unit in the last place of y
    // rounds away, so at 2000 ms and 48 kHz the stages stop 3.6e-9 and 7.3e-9 c short of +2400 c and would
    // never settle (from about 275 ms at 48 kHz, 80 ms at 192 kHz). That stall is a fixed point, reached about
    // when the 1e-9 c test would have passed, and it lies within kStallBoundCents of x for |x| <= 2400 c,
    // Glides up to 2000 ms and sample rates up to 192 kHz. Where the stages can get within 1e-9 c of x before
    // they stall (ulp(x) / a below 1e-9 c: the 20 ms default at 48 kHz, for one), the 1e-9 c test always
    // passes first and this rule changes nothing.
    //
    // next() is noexcept and allocation-free.
    class TwoPoleGlide
    {
    public:
        static constexpr double kSettleCents = 1e-9;
        static constexpr double kStallBoundCents = 3e-8;

        // a = 1 - exp(-6 / (glideMs / 1000 * sampleRate)).
        [[nodiscard]] static double coefficientFor(double glideMs, double sampleRate) noexcept;

        void setCoefficient(double a) noexcept { a_ = a; }
        [[nodiscard]] double coefficient() const noexcept { return a_; }

        // Both stages at `value`: settled there.
        void reset(double value) noexcept;

        // Moves each stage that lies outside [lo, hi] onto the nearer end (a narrower range).
        void clampTo(double lo, double hi) noexcept;

        // One sample: the snap test on the state before the update, as in 7.3.
        double next(double x) noexcept;

        [[nodiscard]] double value() const noexcept { return y2_; }
        [[nodiscard]] bool settled() const noexcept { return settled_; }

    private:
        double snap(double x) noexcept;

        double a_ = 1.0;
        double y1_ = 0.0;
        double y2_ = 0.0;
        bool settled_ = true;
    };

    // The ratio pipeline of DESIGN 7.3, shared by the Host's time map (6.4.3) and the Deck's rate (6.6.1).
    // Every block-rate control value in cents (Host: 1200 log2(Bh / Bs) in TEMPO lock plus the offset; Deck:
    // the speed) enters as a knot at the block's first sample. Per sample:
    //
    //     x    = the knots' straight line, read D samples late     D = the prepared maximum block size, so the
    //                                                               knot after t - D is always known
    //     c    = the two-pole glide of x (5 to 2000 ms), snapped to x when settled
    //     rate = clamp(2^(c / 1200), minRatio, maxRatio)
    //
    // A discontinuity (stepTo: a host PPQ jump, a transport start) drops the earlier knots, so the new value is
    // a step at once, and the glide smooths it from wherever it was. Knot values are clamped to the range (in
    // cents) as they arrive and again as they are read, so a request beyond the range reads as the limit and
    // the glide never runs beyond it. A NaN knot repeats the newest knot's value (or the current c when there
    // is none).
    //
    // The time is the pipeline's own sample count since prepare or restart: each block calls addKnot (or
    // stepTo) once, at its first sample, then takes one rate per sample with next() or process(). After prepare
    // or restart the first knot starts the glide settled at its value, so nothing glides in from 0 (a second
    // knot at that same sample, before any sample is taken, does the same); before the first knot the rate
    // is 1. The Host multiplies the rate by fs_p / fs, which is 1 while it declares the host's rate (7.5).
    //
    // For constant controls the output does not depend on how the blocks are cut: knots of equal value read
    // back exactly and the glide runs per sample. For moving controls the knots sit at the block starts, which
    // is the one block dependence 7.3 names.
    //
    // Everything but prepare is noexcept, allocation-free and lock-free: safe on the audio thread. prepare
    // allocates the knots (16 bytes per sample of D).
    class RatioPipeline
    {
    public:
        static constexpr double kMinGlideMs = 5.0;
        static constexpr double kMaxGlideMs = 2000.0;
        static constexpr double kDefaultGlideMs = 20.0; // the Host's default; the Deck's is 80 ms (6.14)
        static constexpr double kDefaultMinRatio = 0.25; // -2400 c, the end of the `amount` parameter
        static constexpr double kDefaultMaxRatio = 4.0;  // +2400 c
        // A cap on D far above any host's block size (21.8 s at 48 kHz, 16 MiB of knots), so a nonsensical
        // maximum block size cannot make prepare allocate gigabytes. Blocks longer than D hold the newest knot.
        static constexpr std::int64_t kMaxDelay = std::int64_t{1} << 20;

        // D = maxBlockSize, at least 1 and at most kMaxDelay. Keeps the Glide and the range, recomputes the
        // glide coefficient for the sample rate (ignored unless positive and finite), and restarts. Not
        // real-time: it allocates the knots.
        void prepare(double sampleRate, int maxBlockSize);

        // The Glide in ms, clamped to 5 .. 2000 (7.3: the minimum keeps the Host's reader inside the samples
        // that exist). NaN is ignored. Takes effect at the next sample.
        void setGlideMs(double ms) noexcept;

        // The clamp of 7.3: Host [rho_floor, 4], Deck [0.25, 2] (the Deck applies its gesture factor after).
        // Ignored unless 0 < minRatio <= maxRatio, both finite. Takes effect at the next sample; a glide that
        // is beyond a narrower range carries on from its end.
        void setRange(double minRatio, double maxRatio) noexcept;

        // As after prepare: no knots, time 0; the next knot starts the glide settled at its value.
        void restart() noexcept;

        // The control value for the block that starts at the current sample.
        void addKnot(double cents) noexcept;

        // A discontinuity at the current sample: the earlier knots are dropped, and the value steps to `cents`.
        void stepTo(double cents) noexcept;

        // The rate for the current sample; advances the time by one.
        double next() noexcept;

        // next() for each element.
        void process(std::span<double> rates) noexcept;

        [[nodiscard]] std::int64_t now() const noexcept { return now_; }
        [[nodiscard]] std::int64_t delay() const noexcept { return delay_; }
        [[nodiscard]] double sampleRate() const noexcept { return sampleRate_; }
        [[nodiscard]] double glideMs() const noexcept { return glideMs_; }
        [[nodiscard]] double minRatio() const noexcept { return minRatio_; }
        [[nodiscard]] double maxRatio() const noexcept { return maxRatio_; }

        // Of the last sample: the knots' value x, the glide's output c, the rate, and whether c was snapped to x.
        [[nodiscard]] double target() const noexcept { return target_; }
        [[nodiscard]] double cents() const noexcept { return glide_.value(); }
        [[nodiscard]] double rate() const noexcept { return rate_; }
        [[nodiscard]] bool settled() const noexcept { return glide_.settled(); }

        [[nodiscard]] const ControlKnots& knots() const noexcept { return knots_; }

    private:
        static constexpr double kNoMemo = std::numeric_limits<double>::quiet_NaN();

        void addValue(double cents) noexcept;
        [[nodiscard]] double clampCents(double cents) const noexcept;

        ControlKnots knots_;
        TwoPoleGlide glide_;
        double sampleRate_ = 48000.0;
        double glideMs_ = kDefaultGlideMs;
        double minRatio_ = kDefaultMinRatio;
        double maxRatio_ = kDefaultMaxRatio;
        double minCents_ = -2400.0;
        double maxCents_ = 2400.0;
        std::int64_t delay_ = 1;
        std::int64_t now_ = 0;
        bool fresh_ = true; // no sample taken after a knot since prepare or restart
        double target_ = 0.0;
        double rate_ = 1.0;
        double memoCents_ = kNoMemo; // the c whose rate is memoRate_: a settled c skips the exp2
        double memoRate_ = 1.0;
    };
}
