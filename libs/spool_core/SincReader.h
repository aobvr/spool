#pragma once

#include "spool_core/Fix.h"
#include "spool_core/SincTable.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace spool
{
    struct StereoFrame
    {
        float left = 0.0f;
        float right = 0.0f;
    };

    // A stereo source in contiguous memory: frame n is left[n], right[n] for n in [0, frames).
    struct StereoSpan
    {
        const float* left = nullptr;
        const float* right = nullptr;
        std::int64_t frames = 0;
    };

    // The position-addressed, variable-cutoff, Kaiser-windowed sinc reader of DESIGN 7.1. One reader serves
    // the Host (over its source ring), the Deck (over its capture ring) and Print (over a stream): the same
    // kernel live and offline, 64 taps on SincTable::live() (512 points per zero crossing) and 128 on
    // SincTable::print() (4000 points). Each resolution has its own inner loops, with the resolution a
    // compile-time constant; a read picks them by its table's resolution.
    //
    //     s     = 1 for rate >= 0.9; linear from 1 down to 0.95 between rate 0.9 and 0.8; 0.95 below 0.8
    //     fc    = min(1, 1 / rate) * s                rate = source samples advanced per output sample
    //     h(t)  = fc * g(fc * t)                      t = tap index - read position, |t| <= Z / fc (= W)
    //     y     = sum_k x[k] h(k - p) / sum_k h(k - p)
    //
    // The scaled cutoff fc = 1 / rate removes what a speed-up would fold back (7.2); the scale s keeps the
    // images of content near the source Nyquist out of the audible band at deep slow-downs. Taps enter and
    // leave at the kernel's zero crossings, so the rate, and with it the cutoff, may change every sample.
    //
    // The reader holds no state: one read depends only on the samples, the position and the rate.
    //   - The rate is read by its magnitude (a backward read has the cutoff of a forward one), NaN as 1,
    //     and above kMaxRate as kMaxRate: the kernel stretches no further, and faster content would alias.
    //   - At rates 0.9 to 1 the kernel is not stretched and all taps share one table phase: the polyphase
    //     loop, two adjacent phase rows and one interpolation weight. Elsewhere each tap does its own
    //     interpolated lookup.
    //   - At a whole position with cutoff 1 (rates 0.9 to 1, unity included) the kernel is a unit impulse,
    //     and the sample is copied: unity is bit-exact.
    //   - Products are summed in double and the result rounded to float once.
    //
    // read() is noexcept, allocation-free and lock-free: safe on the audio thread. A read touches only the
    // samples k with ceil(f - W) <= k <= floor(f + W) relative to the whole part of its position, f being the
    // fraction as a double (fraction * 2^-64) and W = halfWidth(rate). So a source needs at most ceil(W) + 1
    // samples of history and of lookahead around the whole position; for the live kernel that is 33 at rates
    // 0.9 to 1, 35 below them, 65 at 2x and maxHalfWidth() + 1 = 129 at 4x. A caller that keeps p + W at or
    // below its newest sample index (the Host's debug assertion of 6.4.3) never has a sample read beyond it.
    //
    // A SincReader is a one-pointer view of its table. Construct it where the table is fetched, in prepare or a
    // constructor, and keep it: SincTable::live() and print() are never called on an audio thread (SincTable.h).
    class SincReader
    {
    public:
        static constexpr double kMaxRate = 4.0;

        explicit SincReader(const SincTable& table) noexcept : table_(&table) {}

        [[nodiscard]] const SincTable& table() const noexcept { return *table_; }

        // The rate a read uses for its kernel: |rate|, NaN as 1, at most kMaxRate.
        [[nodiscard]] static double kernelRate(double rate) noexcept
        {
            if (std::isnan(rate))
                return 1.0;
            return std::min(std::abs(rate), kMaxRate);
        }

        // s(rate), the slow-down cutoff scale.
        [[nodiscard]] static double cutoffScale(double rate) noexcept
        {
            const double r = kernelRate(rate);
            if (r >= 0.9)
                return 1.0;
            if (r <= 0.8)
                return 0.95;
            return 0.95 + 0.5 * (r - 0.8);
        }

        // fc = min(1, 1 / rate) * s(rate), as a fraction of the source Nyquist.
        [[nodiscard]] static double cutoff(double rate) noexcept
        {
            const double r = kernelRate(rate);
            return (r > 1.0 ? 1.0 / r : 1.0) * cutoffScale(r);
        }

        // The kernel's stretch, max(1, rate) / s(rate) = 1 / fc: 1 at rates 0.9 to 1.
        [[nodiscard]] static double stretch(double rate) noexcept
        {
            const double r = kernelRate(rate);
            return std::max(1.0, r) / cutoffScale(r);
        }

        // W = Z max(1, rate) / s(rate) = Z / fc: the half width in source samples. 32 at unity for the live
        // kernel, 32 / 0.95 below 0.8, 32 r above 1, at most 128.
        [[nodiscard]] double halfWidth(double rate) const noexcept
        {
            return static_cast<double>(table_->zeroCrossings()) * stretch(rate);
        }

        // 2W, the taps a read uses: 64 at unity, 67 below 0.8, 69 at 150/140, 72 at 1.12, 128 at 2x, 256 at
        // 4x for the live kernel (7.1), twice that for Print.
        [[nodiscard]] double taps(double rate) const noexcept { return 2.0 * halfWidth(rate); }

        // The widest half width, at kMaxRate: Z * 4.
        [[nodiscard]] double maxHalfWidth() const noexcept
        {
            return static_cast<double>(table_->zeroCrossings()) * kMaxRate;
        }

        // Reads one stereo frame at index + fraction / 2^64, where left[0] and right[0] are the samples at
        // `index` (the whole part of the position, which the caller resolves, for example inside a ring with
        // guard zones). left[k] and right[k] must be valid for every k the read touches (see above).
        [[nodiscard]] StereoFrame read(const float* left, const float* right, std::uint64_t fraction,
                                       double rate) const noexcept;

        // Reads one stereo frame at an absolute position in a contiguous source, which reads as zeros
        // outside [0, frames).
        [[nodiscard]] StereoFrame read(const StereoSpan& source, Fix position, double rate) const noexcept;

    private:
        const SincTable* table_;
    };
}
