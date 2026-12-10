#pragma once

// Deterministic test signals. Each is computed analytically at every sample, so a signal delayed by a
// fraction of a sample is exact, not interpolated.

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace spool::testaudio
{
    struct Partial
    {
        double hz = 440.0;
        double amplitude = 1.0;
        double phaseRadians = 0.0;
    };

    // A raised-cosine gate in continuous time t, in samples: 0 before 0 and after `length`, rising
    // over [0, fadeIn], falling over [length - fadeOut, length], and 1 between. A length of 0 means
    // no gate (a gain of 1 everywhere). Because it is a function of time, a delayed signal carries a
    // delayed gate, and long fades keep the signal band-limited (a fade of 4096 samples leaves
    // nothing above -200 dB a quarter of the sample rate away).
    struct Gate
    {
        double length = 0.0;
        double fadeIn = 0.0;
        double fadeOut = 0.0;
    };

    [[nodiscard]] double gateGain(const Gate& gate, double t) noexcept;

    // x[n] = amplitude * sin(2 pi hz (n - delaySamples) / sampleRate + phaseRadians)
    //        * gateGain(gate, n - delaySamples).
    [[nodiscard]] std::vector<double> sine(std::size_t frames, double sampleRate, double hz, double amplitude = 1.0,
                                           double phaseRadians = 0.0, double delaySamples = 0.0, const Gate& gate = {});

    // The sum of sines, each as in sine(), all delayed by delaySamples and gated by the same gate.
    [[nodiscard]] std::vector<double> partials(std::size_t frames, double sampleRate, std::span<const Partial> parts,
                                               double delaySamples = 0.0, const Gate& gate = {});

    // count partials with frequencies spread log-uniformly over [minHz, maxHz], random phases, and
    // equal amplitudes scaled so that their sum has the given rms. A broadband signal with an exact delay.
    [[nodiscard]] std::vector<Partial> randomPartials(std::size_t count, double minHz, double maxHz, double rms,
                                                      std::uint64_t seed);

    // Uniform white noise in [-amplitude, amplitude), from a fixed generator (splitmix64), so every
    // run and every platform gives the same samples.
    [[nodiscard]] std::vector<double> whiteNoise(std::size_t frames, double amplitude, std::uint64_t seed);

    // Raised-cosine fades applied in place over the first fadeInFrames and the last fadeOutFrames
    // samples (sample-domain: the gain at sample n of a fade-in of length L is 0.5 - 0.5 cos(pi n / L)).
    void applyFades(std::vector<double>& signal, std::size_t fadeInFrames, std::size_t fadeOutFrames);

    // A uniform random number in [0, 1) from a splitmix64 state, which it advances.
    [[nodiscard]] double nextUniform(std::uint64_t& state) noexcept;
}
