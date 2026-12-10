#include "spool_core/SincReader.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>

// The read of one table resolution is inlined into read() for each of the two resolutions, so neither pays for a
// call, and each runs with its resolution as a compile-time constant: the live kernel's code is what it was
// before the print kernel got its finer table, behind one well-predicted branch.
#if defined(_MSC_VER)
#define SPOOL_READER_INLINE __forceinline
#else
#define SPOOL_READER_INLINE inline __attribute__((always_inline))
#endif

namespace spool
{
    namespace
    {
        constexpr int kLivePoints = SincTable::kLivePointsPerZeroCrossing;   // 512
        constexpr int kPrintPoints = SincTable::kPrintPointsPerZeroCrossing; // 4000
        // The live kernel keeps the polyphase loop it always had: the phase is the top bits of the fraction.
        static_assert(std::has_single_bit(static_cast<unsigned>(kLivePoints)));

        // Stretched loop: table positions in 32.32 fixed point, whole entries above, the interpolation
        // weight below. Each tap adds one fixed step, so no tap converts between integers and doubles; the
        // step's rounding (2^-33 entry) adds up to at most 3e-8 entry over 256 taps.
        constexpr int kPositionBits = 32;
        constexpr double kPositionScale = 0x1p32;
        constexpr double kPositionUnit = 0x1p-32;

        // The widest window a StereoSpan read copies near an edge: ceil(W) + 1 on each side of the whole
        // position, W at most kMaxZeroCrossings * kMaxRate.
        constexpr int kMaxReach = SincTable::kMaxZeroCrossings * static_cast<int>(SincReader::kMaxRate) + 1;
        constexpr int kMaxWindow = 2 * kMaxReach + 1;

        // Linear interpolation between two float table entries, in double.
        inline double lerp(float a, float b, double weight) noexcept
        {
            const double da = static_cast<double>(a);
            return da + weight * (static_cast<double>(b) - da);
        }

        // Products summed in double. Taps alternate between two of these, so the additions form two
        // independent chains instead of one.
        struct Sums
        {
            double left = 0.0;
            double right = 0.0;
            double weights = 0.0;

            inline void add(double c, float l, float r) noexcept
            {
                left += c * static_cast<double>(l);
                right += c * static_cast<double>(r);
                weights += c;
            }
        };

        // The coefficient of the tap at table position `position` (32.32), clamped to g(Z) = 0 beyond the
        // table's end. The clamp never acts for a tap within W; it only keeps memory safe.
        inline double stretchedTap(const float* g, std::uint64_t position, std::uint64_t lastEntry) noexcept
        {
            const auto j = static_cast<std::size_t>(std::min(position >> kPositionBits, lastEntry));
            const double weight = static_cast<double>(static_cast<std::uint32_t>(position)) * kPositionUnit;
            return lerp(g[j], g[j + 1], weight);
        }

        // The table phase floor(f P) and the interpolation weight frac(f P) of a 64-bit fraction f (units of
        // 2^-64), from the 128-bit product fraction * P: its high 64 bits are the phase, its low 64 bits the
        // weight. Formed from two 32 x 32-bit products, exactly.
        inline void phaseAndWeight(std::uint64_t fraction, std::uint32_t points, int& phase, double& weight) noexcept
        {
            const std::uint64_t below = (fraction & 0xFFFFFFFFu) * points;  // the low half of the fraction, times P
            const std::uint64_t above = (fraction >> 32) * points;          // the high half, times P
            const std::uint64_t low = (above << 32) + below;                // fraction * P = above * 2^32 + below
            const std::uint64_t carry = low < below ? 1 : 0;
            phase = static_cast<int>((above >> 32) + carry);
            weight = static_cast<double>(low) * 0x1p-64;
        }

        // One read through a table of Points points per zero crossing, at the kernel rate r (|rate|, NaN as 1, at
        // most kMaxRate).
        template <int Points>
        SPOOL_READER_INLINE StereoFrame readThrough(const float* g, int z, const float* left, const float* right,
                                                    std::uint64_t fraction, double r) noexcept
        {
            constexpr int kPoints = Points;

            Sums even;
            Sums odd;

            if (r >= 0.9 && r <= 1.0)
            {
                // Cutoff 1 and no stretch: every tap is a whole number of samples from the position, so all taps
                // share one table phase j and one interpolation weight w (the polyphase form of 7.1).
                if (fraction == 0)
                {
                    // A whole position meets the kernel's zero crossings: a unit impulse. Copied, so unity is
                    // bit-exact.
                    return {left[0], right[0]};
                }
                // The phase j = floor(f P) and the weight w = frac(f P). For a power of two (the live table) they
                // are the top bits of the fraction and the bits below them.
                int phase = 0;
                double w = 0.0;
                if constexpr (std::has_single_bit(static_cast<unsigned>(kPoints)))
                {
                    constexpr int kWeightBits = 64 - std::countr_zero(static_cast<unsigned>(kPoints));
                    constexpr std::uint64_t kWeightMask = (std::uint64_t{1} << kWeightBits) - 1;
                    constexpr double kWeightUnit = 1.0 / static_cast<double>(std::uint64_t{1} << kWeightBits);
                    phase = static_cast<int>(fraction >> kWeightBits);
                    w = static_cast<double>(fraction & kWeightMask) * kWeightUnit;
                }
                else
                {
                    phaseAndWeight(fraction, static_cast<std::uint32_t>(kPoints), phase, w);
                }

                // Taps at and before the position, k = -a for a = 0 .. Z - 1, at u = a + f: entries a * P + j and
                // the one after it, weight w.
                const float* back = g + phase;
                int a = 0;
                for (; a + 1 < z; a += 2)
                {
                    const float* e0 = back + a * kPoints;
                    const float* e1 = e0 + kPoints;
                    even.add(lerp(e0[0], e0[1], w), left[-a], right[-a]);
                    odd.add(lerp(e1[0], e1[1], w), left[-a - 1], right[-a - 1]);
                }
                for (; a < z; ++a)
                {
                    const float* e0 = back + a * kPoints;
                    even.add(lerp(e0[0], e0[1], w), left[-a], right[-a]);
                }
                // Taps after it, k = 1 .. Z, at u = k - f = (k * P - j - w) / P: entries k * P - j and the one
                // before it, weight w.
                int k = 1;
                for (; k + 1 <= z; k += 2)
                {
                    const float* e0 = g + (k * kPoints - phase);
                    const float* e1 = e0 + kPoints;
                    even.add(lerp(e0[0], e0[-1], w), left[k], right[k]);
                    odd.add(lerp(e1[0], e1[-1], w), left[k + 1], right[k + 1]);
                }
                for (; k <= z; ++k)
                {
                    const float* e0 = g + (k * kPoints - phase);
                    even.add(lerp(e0[0], e0[-1], w), left[k], right[k]);
                }
            }
            else
            {
                // The kernel stretched by 1 / fc: tap k sits at u = |k - f| * fc, and each tap interpolates its
                // own table entry. The taps run over |k - f| <= W, entering and leaving at zero crossings. Going
                // outwards from the position on either side, the table position grows by P * fc per tap.
                const double sigma = SincReader::stretch(r);
                const double halfWidth = static_cast<double>(z) * sigma;
                const double entriesPerSample = static_cast<double>(kPoints) / sigma;
                const double f = static_cast<double>(fraction) * 0x1p-64;
                const auto first = static_cast<int>(std::ceil(f - halfWidth)); // <= 0
                const auto last = static_cast<int>(std::floor(f + halfWidth));  // >= 1
                const auto lastEntry = static_cast<std::uint64_t>(z) * kPoints; // g(Z) = 0; the guard entry follows
                const auto step = static_cast<std::uint64_t>(entriesPerSample * kPositionScale + 0.5);

                // Taps at and before the position, k = 0, -1, ..., first, at distances f, f + 1, ...
                std::uint64_t position = static_cast<std::uint64_t>(f * entriesPerSample * kPositionScale);
                int k = 0;
                for (; k - 1 >= first; k -= 2)
                {
                    even.add(stretchedTap(g, position, lastEntry), left[k], right[k]);
                    odd.add(stretchedTap(g, position + step, lastEntry), left[k - 1], right[k - 1]);
                    position += 2 * step;
                }
                for (; k >= first; --k)
                {
                    even.add(stretchedTap(g, position, lastEntry), left[k], right[k]);
                    position += step;
                }
                // Taps after it, k = 1 .. last, at distances 1 - f, 2 - f, ...
                position = static_cast<std::uint64_t>((1.0 - f) * entriesPerSample * kPositionScale);
                k = 1;
                for (; k + 1 <= last; k += 2)
                {
                    even.add(stretchedTap(g, position, lastEntry), left[k], right[k]);
                    odd.add(stretchedTap(g, position + step, lastEntry), left[k + 1], right[k + 1]);
                    position += 2 * step;
                }
                for (; k <= last; ++k)
                {
                    even.add(stretchedTap(g, position, lastEntry), left[k], right[k]);
                    position += step;
                }
            }

            // y = sum x h / sum h: the normalisation removes the last ripple of the DC gain.
            const double weights = even.weights + odd.weights;
            return {static_cast<float>((even.left + odd.left) / weights),
                    static_cast<float>((even.right + odd.right) / weights)};
        }
    }

    StereoFrame SincReader::read(const float* left, const float* right, std::uint64_t fraction,
                                 double rate) const noexcept
    {
        const double r = kernelRate(rate);
        const float* const g = table_->data();
        const int z = table_->zeroCrossings();
        if (table_->pointsPerZeroCrossing() == SincTable::kPrintPointsPerZeroCrossing)
            return readThrough<kPrintPoints>(g, z, left, right, fraction, r);
        return readThrough<kLivePoints>(g, z, left, right, fraction, r);
    }

    StereoFrame SincReader::read(const StereoSpan& source, Fix position, double rate) const noexcept
    {
        // A read touches samples within ceil(W) + 1 of the whole position.
        const std::int64_t reach = static_cast<std::int64_t>(std::ceil(halfWidth(rate))) + 1;
        const std::int64_t i = position.i;

        // Nothing of the source within reach: silence.
        if (i < -reach || i - reach >= source.frames)
            return {};

        // Entirely inside: read in place.
        if (i >= reach && i + reach < source.frames)
            return read(source.left + i, source.right + i, position.f, rate);

        // Across an edge: read from a copy of the window with zeros outside the source.
        float windowLeft[kMaxWindow];
        float windowRight[kMaxWindow];
        for (std::int64_t k = -reach; k <= reach; ++k)
        {
            const std::int64_t at = i + k;
            const bool inside = at >= 0 && at < source.frames;
            const auto slot = static_cast<std::size_t>(k + reach);
            windowLeft[slot] = inside ? source.left[at] : 0.0f;
            windowRight[slot] = inside ? source.right[at] : 0.0f;
        }
        return read(windowLeft + reach, windowRight + reach, position.f, rate);
    }
}
