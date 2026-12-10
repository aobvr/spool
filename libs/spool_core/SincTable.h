#pragma once

#include <cstddef>
#include <vector>

namespace spool
{
    // The coefficient table of the reader (DESIGN 7.1): the Kaiser-windowed sinc prototype
    //
    //     g(u) = sinc(u) * kaiser(u / Z),   kaiser(v) = I0(beta sqrt(1 - v^2)) / I0(beta),
    //     beta = 0.1102 (A - 8.7)
    //
    // with Z zero crossings per side and a stopband of A dB, stored for u >= 0 at 512 points per zero
    // crossing, in float, for linear interpolation between entries (R-dsp 1.4: with interpolation, 128
    // points already reach a 32-tap kernel's floor; without it, even 4096 do not).
    //
    // Entry j is g(j / 512) for j = 0 .. Z * 512 - 1; then come g(Z) = 0 and one guard zero, so an
    // interpolation at any u in [0, Z] reads inside the table. g(0) is exactly 1 and g at every other whole
    // u exactly 0, so a whole position at the native cutoff meets the kernel's zero crossings.
    //
    // A table is immutable once built and may be shared by any number of readers on any threads. Building
    // one allocates and computes about 16,000 to 33,000 Bessel values: do it off the audio thread.
    class SincTable
    {
    public:
        static constexpr int kPointsPerZeroCrossing = 512;
        // The widest kernel a table may hold: 128 taps, the print kernel's.
        static constexpr int kMaxZeroCrossings = 64;

        // Throws std::invalid_argument unless 1 <= zeroCrossings <= kMaxZeroCrossings and attenuationDb is
        // positive and finite.
        SincTable(int zeroCrossings, double attenuationDb);

        // The two kernels of 7.1, built on first use and shared for the life of the module. The first call
        // allocates and builds: make it from prepare or a constructor, never from the audio thread.
        // live():  64 taps, Kaiser 100 dB (beta 10.06), 16,384 floats. The Host and the Deck, live and offline.
        // print(): 128 taps, Kaiser 120 dB (beta 12.27), 32,768 floats. Print.
        [[nodiscard]] static const SincTable& live();
        [[nodiscard]] static const SincTable& print();

        [[nodiscard]] int zeroCrossings() const noexcept { return zeroCrossings_; } // Z
        [[nodiscard]] int taps() const noexcept { return 2 * zeroCrossings_; }      // 2Z, at rates at or below 1
        [[nodiscard]] double attenuationDb() const noexcept { return attenuationDb_; }
        [[nodiscard]] double beta() const noexcept { return beta_; }

        // Z * 512 + 2 entries, as above.
        [[nodiscard]] const float* data() const noexcept { return table_.data(); }
        [[nodiscard]] std::size_t size() const noexcept { return table_.size(); }

    private:
        int zeroCrossings_;
        double attenuationDb_;
        double beta_;
        std::vector<float> table_;
    };
}
