#pragma once

// Peak and rms levels, and the residual between two signals in dB (peak and rms), the null test of
// DESIGN 13.3 and 13.4.

#include "spool_testaudio/Samples.h"

#include <cstddef>
#include <span>

namespace spool::testaudio
{
    struct Level
    {
        Range range;               // the measured samples
        double peak = 0.0;         // max |x|
        double rms = 0.0;
        std::size_t peakIndex = 0; // where |x| is largest (the first such sample)

        [[nodiscard]] double peakDb() const noexcept { return amplitudeToDb(peak); } // dBFS
        [[nodiscard]] double rmsDb() const noexcept { return amplitudeToDb(rms); }   // dBFS
    };

    // The level of x over [begin, end), clipped to x.
    [[nodiscard]] Level measureLevel(const Samples& x, std::size_t begin = 0, std::size_t end = kToEnd);

    // test - reference, sample by sample.
    struct Residual
    {
        Range range;                // the compared samples
        double peak = 0.0;          // max |test - reference|
        double rms = 0.0;           // rms of test - reference
        std::size_t peakIndex = 0;  // where |test - reference| is largest (the first such sample)
        double referencePeak = 0.0; // the reference's level over the same samples
        double referenceRms = 0.0;

        // Every compared sample is equal (an empty range counts as exact).
        [[nodiscard]] bool exact() const noexcept { return peak == 0.0; }

        // In dBFS. An exact null gives -inf, the floor.
        [[nodiscard]] double peakDb() const noexcept { return amplitudeToDb(peak); }
        [[nodiscard]] double rmsDb() const noexcept { return amplitudeToDb(rms); }

        // Relative to the reference's own peak and rms over the same samples (-inf for an exact
        // null; +inf if the reference is silent and the test is not).
        [[nodiscard]] double peakDbRelative() const noexcept;
        [[nodiscard]] double rmsDbRelative() const noexcept;
    };

    // The residual over [begin, end), clipped to the shorter of the two signals.
    [[nodiscard]] Residual residual(const Samples& reference, const Samples& test, std::size_t begin = 0,
                                    std::size_t end = kToEnd);

    // Several channels' residuals over the same range as one: the largest peak, and the rms of all
    // their samples together.
    [[nodiscard]] Residual combineResiduals(std::span<const Residual> channels);
}
