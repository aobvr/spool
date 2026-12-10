#pragma once

#include <cstddef>
#include <vector>

namespace spool
{
    // The coefficient tables of the reader (DESIGN 7.1): the Kaiser-windowed sinc prototype
    //
    //     g(u) = sinc(u) * kaiser(u / Z),   kaiser(v) = I0(beta sqrt(1 - v^2)) / I0(beta),
    //     beta = 0.1102 (A - 8.7)
    //
    // with Z zero crossings per side and a stopband of A dB, stored for u >= 0 at P points per zero crossing, in
    // float, for linear interpolation between entries. The error of the interpolation falls with P^2:
    //   - the live kernel's table has P = 512. With interpolation, 128 points already reach a 32-tap kernel's floor
    //     (R-dsp 1.4); 512 reach the 64-tap kernel's.
    //   - the print kernel's table has P = 4000. Through 512 points its 128 taps were held to about -120 dB at 15 to
    //     20 kHz by the interpolation; through 4000 they read within about 1 dB of the exact kernel down to about
    //     -140 dB. Below that the float table's own rounding (about -144 to -150 dB) adds up to 2 dB.
    //     Why 4000 and not 4096: the polyphase loop steps P floats from one tap to the next, and with P a power of
    //     two (16 KiB) every tap of a read falls into the same few cache sets. Through 4096 points the print kernel
    //     ran 1.6 times slower at 14/15 (1.5 times at 2x, where the stretched loop's step is 8 KiB); through 4000
    //     it runs as fast as through 512.
    //
    // Entry j is g(j / P) for j = 0 .. Z * P - 1; then come g(Z) = 0 and one guard zero, so an interpolation at
    // any u in [0, Z] reads inside the table. g(0) is exactly 1 and g at every other whole u exactly 0, so a whole
    // position at the native cutoff meets the kernel's zero crossings.
    //
    // A table is immutable once built and may be shared by any number of readers on any threads. Building one
    // allocates and computes one Bessel value per entry: about 16,000 for the live table (under 1 ms) and 256,000
    // for the print table (about 9 ms).
    //
    // Threads: never call live() or print() on an audio thread, not even once the table exists. Each is a
    // function-local static: the first call allocates and builds its table, and with MSVC's thread-safe statics
    // every thread's first call, even after the table is built, takes the C++ runtime's process-wide
    // initialisation lock. Get the table, or construct a SincReader (a one-pointer view of it), in prepare or a
    // constructor, and keep it. The Deck's engine fetches live() in its constructor; a print resampler fetches
    // print() when it is constructed, on the print worker.
    class SincTable
    {
    public:
        // The two resolutions, the only ones the reader has inner loops for.
        static constexpr int kLivePointsPerZeroCrossing = 512;    // 2^9: the 64-tap live and offline kernel
        static constexpr int kPrintPointsPerZeroCrossing = 4000;  // the 128-tap print kernel (not 2^12, see above)
        // The widest kernel a table may hold: 128 taps, the print kernel's.
        static constexpr int kMaxZeroCrossings = 64;

        // Throws std::invalid_argument unless 1 <= zeroCrossings <= kMaxZeroCrossings, attenuationDb is positive
        // and finite, and pointsPerZeroCrossing is kLivePointsPerZeroCrossing or kPrintPointsPerZeroCrossing.
        SincTable(int zeroCrossings, double attenuationDb, int pointsPerZeroCrossing = kLivePointsPerZeroCrossing);

        // The two kernels of 7.1, built on first use and shared for the life of the module (see Threads above).
        // live():  64 taps, Kaiser 100 dB (beta 10.06), 512 points: 16,386 floats (64 KiB). The Host and the
        //          Deck, live and offline.
        // print(): 128 taps, Kaiser 120 dB (beta 12.27), 4000 points: 256,002 floats (1,024,008 bytes, about
        //          1 MB). Print.
        [[nodiscard]] static const SincTable& live();
        [[nodiscard]] static const SincTable& print();

        [[nodiscard]] int zeroCrossings() const noexcept { return zeroCrossings_; } // Z
        [[nodiscard]] int taps() const noexcept { return 2 * zeroCrossings_; }      // 2Z, at rates at or below 1
        [[nodiscard]] int pointsPerZeroCrossing() const noexcept { return pointsPerZeroCrossing_; } // P
        [[nodiscard]] double attenuationDb() const noexcept { return attenuationDb_; }
        [[nodiscard]] double beta() const noexcept { return beta_; }

        // Z * P + 2 entries, as above.
        [[nodiscard]] const float* data() const noexcept { return table_.data(); }
        [[nodiscard]] std::size_t size() const noexcept { return table_.size(); }

    private:
        int zeroCrossings_;
        int pointsPerZeroCrossing_;
        double attenuationDb_;
        double beta_;
        std::vector<float> table_;
    };
}
