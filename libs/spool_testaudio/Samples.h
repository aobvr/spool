#pragma once

// spool_testaudio: the measurement code shared by the tests and the test tools (DESIGN 12.2, 13.3,
// 13.5; PLAN T1.02). Plain C++20, double precision throughout, never linked into a plugin.
//
// This header holds what every part uses: the Samples view, sample ranges and the level helpers.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <span>
#include <vector>

namespace spool::testaudio
{
    // A read-only view of one channel of samples, as doubles. It is built implicitly from float or
    // double vectors and spans, so every measurement accepts either; float input is converted to
    // double once, on entry. It only lives as a function parameter (const Samples&), so it can be
    // neither copied nor moved.
    class Samples
    {
    public:
        Samples(std::span<const double> samples) noexcept : view_(samples) {}
        Samples(const std::vector<double>& samples) noexcept : view_(samples) {}
        Samples(std::span<const float> samples) : copy_(samples.begin(), samples.end()), view_(copy_) {}
        Samples(const std::vector<float>& samples) : copy_(samples.begin(), samples.end()), view_(copy_) {}

        Samples(const Samples&) = delete;
        Samples& operator=(const Samples&) = delete;

        [[nodiscard]] std::span<const double> span() const noexcept { return view_; }
        [[nodiscard]] std::size_t size() const noexcept { return view_.size(); }
        [[nodiscard]] bool empty() const noexcept { return view_.empty(); }
        [[nodiscard]] double operator[](std::size_t i) const noexcept { return view_[i]; }

    private:
        std::vector<double> copy_; // declared before view_: it is constructed first
        std::span<const double> view_;
    };

    // "To the end of the signal", as the end of a sample range [begin, end).
    inline constexpr std::size_t kToEnd = std::numeric_limits<std::size_t>::max();

    // A sample range [begin, end).
    struct Range
    {
        std::size_t begin = 0;
        std::size_t end = kToEnd;

        [[nodiscard]] std::size_t size() const noexcept { return end > begin ? end - begin : 0; }
    };

    // [begin, end) clipped to a signal of `size` samples; empty (begin == end) when nothing is left.
    [[nodiscard]] inline Range clipRange(std::size_t begin, std::size_t end, std::size_t size) noexcept
    {
        const std::size_t e = std::min(end, size);
        const std::size_t b = std::min(begin, e);
        return {b, e};
    }

    inline constexpr double negativeInfinity = -std::numeric_limits<double>::infinity();

    // 20 log10 of an amplitude ratio. A ratio of 0 (an exact null) gives -inf, the floor.
    [[nodiscard]] inline double amplitudeToDb(double ratio) noexcept
    {
        return ratio > 0.0 ? 20.0 * std::log10(ratio) : negativeInfinity;
    }

    [[nodiscard]] inline double dbToAmplitude(double db) noexcept
    {
        return std::pow(10.0, db / 20.0);
    }

    // The interval from referenceHz up to hz, in cents.
    [[nodiscard]] inline double centsBetween(double hz, double referenceHz) noexcept
    {
        return 1200.0 * std::log2(hz / referenceHz);
    }

    [[nodiscard]] inline std::vector<double> toDouble(std::span<const float> samples)
    {
        return std::vector<double>(samples.begin(), samples.end());
    }

    [[nodiscard]] inline std::vector<float> toFloat(std::span<const double> samples)
    {
        std::vector<float> out(samples.size());
        for (std::size_t i = 0; i < samples.size(); ++i)
            out[i] = static_cast<float>(samples[i]);
        return out;
    }
}
