#include "spool_testaudio/Signals.h"

#include <cmath>
#include <numbers>
#include <stdexcept>

namespace spool::testaudio
{
    namespace
    {
        constexpr double kTwoPi = 2.0 * std::numbers::pi;

        // sin(2 pi cycles + phase) with the whole cycles removed first, so the argument stays small
        // however long the signal.
        double sineAt(double cycles, double phaseRadians)
        {
            const double fraction = cycles - std::floor(cycles);
            return std::sin(kTwoPi * fraction + phaseRadians);
        }
    }

    double gateGain(const Gate& gate, double t) noexcept
    {
        if (gate.length <= 0.0)
            return 1.0;
        if (t <= 0.0 || t >= gate.length)
            return 0.0;
        // The two fades multiply, so they stay continuous even if they overlap.
        double gain = 1.0;
        if (gate.fadeIn > 0.0 && t < gate.fadeIn)
            gain *= 0.5 - 0.5 * std::cos(std::numbers::pi * t / gate.fadeIn);
        const double untilEnd = gate.length - t;
        if (gate.fadeOut > 0.0 && untilEnd < gate.fadeOut)
            gain *= 0.5 - 0.5 * std::cos(std::numbers::pi * untilEnd / gate.fadeOut);
        return gain;
    }

    std::vector<double> sine(std::size_t frames, double sampleRate, double hz, double amplitude, double phaseRadians,
                             double delaySamples, const Gate& gate)
    {
        const Partial part{hz, amplitude, phaseRadians};
        return partials(frames, sampleRate, std::span<const Partial>(&part, 1), delaySamples, gate);
    }

    std::vector<double> partials(std::size_t frames, double sampleRate, std::span<const Partial> parts,
                                 double delaySamples, const Gate& gate)
    {
        if (!(sampleRate > 0.0))
            throw std::invalid_argument("partials: the sample rate must be positive");
        std::vector<double> out(frames, 0.0);
        for (std::size_t n = 0; n < frames; ++n)
        {
            // One time value per sample, the same for every partial and the gate, so a whole-sample
            // delay reproduces the undelayed samples exactly.
            const double t = static_cast<double>(n) - delaySamples;
            const double gain = gateGain(gate, t);
            if (gain == 0.0)
                continue;
            double sum = 0.0;
            for (const Partial& p : parts)
                sum += p.amplitude * sineAt(p.hz * t / sampleRate, p.phaseRadians);
            out[n] = gain * sum;
        }
        return out;
    }

    std::vector<Partial> randomPartials(std::size_t count, double minHz, double maxHz, double rms, std::uint64_t seed)
    {
        if (count == 0)
            return {};
        if (!(minHz > 0.0) || !(maxHz >= minHz))
            throw std::invalid_argument("randomPartials: need 0 < minHz <= maxHz");
        std::uint64_t state = seed;
        const double amplitude = rms * std::sqrt(2.0 / static_cast<double>(count));
        const double logMin = std::log(minHz);
        const double logSpan = std::log(maxHz) - logMin;
        std::vector<Partial> parts(count);
        for (Partial& p : parts)
        {
            p.hz = std::exp(logMin + logSpan * nextUniform(state));
            p.amplitude = amplitude;
            p.phaseRadians = kTwoPi * nextUniform(state);
        }
        return parts;
    }

    std::vector<double> whiteNoise(std::size_t frames, double amplitude, std::uint64_t seed)
    {
        std::uint64_t state = seed;
        std::vector<double> out(frames);
        for (double& v : out)
            v = amplitude * (2.0 * nextUniform(state) - 1.0);
        return out;
    }

    void applyFades(std::vector<double>& signal, std::size_t fadeInFrames, std::size_t fadeOutFrames)
    {
        const std::size_t n = signal.size();
        for (std::size_t i = 0; i < fadeInFrames && i < n; ++i)
            signal[i] *= 0.5 - 0.5 * std::cos(std::numbers::pi * static_cast<double>(i) / static_cast<double>(fadeInFrames));
        for (std::size_t i = 0; i < fadeOutFrames && i < n; ++i)
            signal[n - 1 - i] *=
                0.5 - 0.5 * std::cos(std::numbers::pi * static_cast<double>(i) / static_cast<double>(fadeOutFrames));
    }

    double nextUniform(std::uint64_t& state) noexcept
    {
        // splitmix64, then the top 53 bits as a fraction.
        state += 0x9E3779B97F4A7C15ULL;
        std::uint64_t z = state;
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
        z ^= z >> 31;
        return static_cast<double>(z >> 11) * 0x1.0p-53;
    }
}
