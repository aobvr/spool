#pragma once

// Synthetic audio for the key analysis tests (T3.06; DESIGN 9.3, 9.4), shared by tests/core and the Deck's tests in
// plugins/deck/tests. The signals follow the research prototype (key.py): triads with a bass note, harmonics at 1/k
// with random phases, short ramps and an exponential decay, at a tuning of A4 = 440 * 2^(cents / 1200).

#include "spool_core/KeyMath.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <vector>

namespace spool::test::analysis
{
    inline constexpr double kTwoPi = 2.0 * std::numbers::pi;

    // splitmix64, as a uniform double in [0, 1).
    struct Random
    {
        std::uint64_t state;

        double next()
        {
            state += 0x9E3779B97F4A7C15ull;
            std::uint64_t z = state;
            z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
            z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
            z ^= z >> 31;
            return static_cast<double>(z >> 11) * 0x1p-53;
        }
    };

    inline double midiHz(double midi, double cents = 0.0)
    {
        return 440.0 * std::pow(2.0, (midi - 69.0) / 12.0 + cents / 1200.0);
    }

    // One note added into `out` from `start`: `harmonics` partials at 1/k (above 0.45 fs left out), 5 ms linear
    // ramps at both ends, and e^(-decay t). Each partial is a rotating phasor, renormalised every 4096 samples, so
    // its frequency is exact to about 1e-12.
    inline void addNote(std::vector<double>& out, double fs, std::size_t start, double seconds, double hz, double amplitude,
                        int harmonics, double decay, Random& random)
    {
        const auto frames = std::min(static_cast<std::size_t>(std::llround(seconds * fs)), out.size() > start ? out.size() - start : 0);
        const double fall = std::exp(-decay / fs);
        const double rampFrames = 0.005 * fs;
        const auto edge = static_cast<std::size_t>(std::ceil(rampFrames));
        double* y = out.data() + start;
        for (int k = 1; k <= harmonics; ++k)
        {
            const double f = hz * k;
            const double phase0 = kTwoPi * random.next();
            if (f >= 0.45 * fs)
                continue;
            const double step = kTwoPi * f / fs;
            const double cs = std::cos(step);
            const double sn = std::sin(step);
            double re = std::cos(phase0);
            double im = std::sin(phase0);
            double envelope = amplitude / k;
            const double total = seconds * fs;
            for (std::size_t n = 0; n < frames; ++n)
            {
                double ramp = 1.0;
                if (n < edge || n + edge >= frames)
                    ramp = std::max(0.0, std::min({1.0, static_cast<double>(n) / rampFrames, (total - static_cast<double>(n)) / rampFrames}));
                y[n] += ramp * envelope * im;
                const double nextRe = re * cs - im * sn;
                im = re * sn + im * cs;
                re = nextRe;
                envelope *= fall;
                if ((n & 4095u) == 4095u)
                {
                    const double phase = phase0 + step * static_cast<double>(n + 1);
                    re = std::cos(phase);
                    im = std::sin(phase);
                }
            }
        }
    }

    inline std::vector<float> normalised(const std::vector<double>& x, double peak)
    {
        double largest = 0.0;
        for (const double v : x)
            largest = std::max(largest, std::abs(v));
        std::vector<float> out(x.size());
        for (std::size_t i = 0; i < x.size(); ++i)
            out[i] = static_cast<float>(largest > 0.0 ? x[i] * peak / largest : 0.0);
        return out;
    }

    struct ProgressionOptions
    {
        double cents = 0.0;     // the tuning: A4 = 440 * 2^(cents / 1200)
        int bars = 4;           // one chord per bar, cycling through the four
        double bpm = 120.0;
        int harmonics = 4;
        std::uint64_t seed = 1;
        double peak = 0.5;
    };

    // I - IV - V - I in major, i - iv - V - i in minor (the V major, with the raised leading tone), one chord per
    // bar: the triad from the tonic in C3 .. B3 (MIDI 48 + tonic) at 0.3, and the chord's root an octave lower at
    // 0.6, then one second of tail.
    inline std::vector<float> progression(double fs, keys::Key key, const ProgressionOptions& o = {})
    {
        const bool minor = key.mode == keys::Mode::Minor;
        const int chords[4][3] = {{0, minor ? 3 : 4, 7}, {5, minor ? 8 : 9, 12}, {7, 11, 14}, {0, minor ? 3 : 4, 7}};
        const double barSeconds = 4.0 * 60.0 / o.bpm;
        std::vector<double> y(static_cast<std::size_t>(std::llround((o.bars * barSeconds + 1.0) * fs)), 0.0);
        Random random{o.seed};
        const int root = 48 + key.pitchClass;
        for (int bar = 0; bar < o.bars; ++bar)
        {
            const auto& chord = chords[bar % 4];
            const auto start = static_cast<std::size_t>(std::llround(bar * barSeconds * fs));
            addNote(y, fs, start, barSeconds, midiHz(root + chord[0] - 12, o.cents), 0.6, o.harmonics, 0.5, random);
            for (const int interval : chord)
                addNote(y, fs, start, barSeconds, midiHz(root + interval, o.cents), 0.3, o.harmonics, 0.7, random);
        }
        return normalised(y, o.peak);
    }

    // A steady tonic triad of pure sines with its root an octave below, for `seconds`: the "synthetic tones" of
    // PLAN T3.06's tuning check.
    inline std::vector<float> steadyTriad(double fs, keys::Key key, double cents, double seconds, std::uint64_t seed = 7)
    {
        const bool minor = key.mode == keys::Mode::Minor;
        const int root = 48 + key.pitchClass;  // C3 .. B3
        std::vector<double> y(static_cast<std::size_t>(std::llround(seconds * fs)), 0.0);
        Random random{seed};
        addNote(y, fs, 0, seconds, midiHz(root - 12, cents), 0.6, 1, 0.0, random);
        for (const int interval : {0, minor ? 3 : 4, 7})
            addNote(y, fs, 0, seconds, midiHz(root + interval, cents), 0.3, 1, 0.0, random);
        return normalised(y, 0.5);
    }

    inline std::vector<float> sine(double fs, double hz, double seconds, double amplitude, double phase = 0.3)
    {
        std::vector<float> x(static_cast<std::size_t>(std::llround(seconds * fs)));
        for (std::size_t n = 0; n < x.size(); ++n)
            x[n] = static_cast<float>(amplitude * std::sin(phase + kTwoPi * hz * static_cast<double>(n) / fs));
        return x;
    }
}
