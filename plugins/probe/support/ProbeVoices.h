#pragma once

#include <array>
#include <cmath>
#include <cstdint>

namespace spool::probe
{
    // The instrument's sound: one sine per note, with a 2 ms attack and an exponential release that
    // falls 60 dB over the release time (the tail setting). Pitch bend moves a channel's notes by up
    // to 2 semitones, so FL's Main pitch, which reaches VST generators as pitch bend, is audible as
    // well as logged (M11). Real-time safe: fixed voices, no allocation.
    class ProbeVoices
    {
    public:
        static constexpr int maxVoices = 16;

        void prepare (double newSampleRate) noexcept
        {
            sampleRate = newSampleRate > 0.0 ? newSampleRate : 48000.0;
            allNotesOff (true);
            bends.fill (0.0);
            setReleaseSeconds (releaseSeconds);
        }

        void setReleaseSeconds (double seconds) noexcept
        {
            releaseSeconds = seconds > 0.0 ? seconds : 0.02;
            // level *= coefficient per sample reaches -60 dB after releaseSeconds
            releaseCoefficient = std::exp (std::log (0.001) / (releaseSeconds * sampleRate));
        }

        void noteOn (int channel, int note, float velocity) noexcept
        {
            auto* voice = &voices[0];

            for (auto& v : voices)
            {
                if (! v.active)
                {
                    voice = &v;
                    break;
                }

                if (v.age > voice->age)
                    voice = &v; // steal the oldest
            }

            voice->active = true;
            voice->held = true;
            voice->channel = channel;
            voice->note = note;
            voice->phase = 0.0;
            voice->level = 0.0;
            voice->target = 0.125 * (double) velocity;
            voice->attackStep = voice->target / (0.002 * sampleRate);
            voice->age = 0;
            voice->increment = incrementFor (channel, note);
        }

        void noteOff (int channel, int note) noexcept
        {
            for (auto& v : voices)
                if (v.active && v.held && v.channel == channel && v.note == note)
                    v.held = false;
        }

        void allNotesOff (bool immediately) noexcept
        {
            for (auto& v : voices)
            {
                v.held = false;

                if (immediately)
                    v.active = false;
            }
        }

        // value: the 14-bit pitch wheel position, 8192 = centre.
        void pitchBend (int channel, int value) noexcept
        {
            if (channel < 0 || channel >= (int) bends.size())
                return;

            bends[(size_t) channel] = 2.0 * ((double) value - 8192.0) / 8192.0;

            for (auto& v : voices)
                if (v.active && v.channel == channel)
                    v.increment = incrementFor (v.channel, v.note);
        }

        // Adds numSamples of every active voice to left and right (right may be null).
        void render (float* left, float* right, int numSamples) noexcept
        {
            constexpr double twoPi = 6.283185307179586;

            for (auto& v : voices)
            {
                if (! v.active)
                    continue;

                for (int i = 0; i < numSamples; ++i)
                {
                    if (v.held)
                        v.level = v.level + v.attackStep < v.target ? v.level + v.attackStep : v.target;
                    else
                        v.level *= releaseCoefficient;

                    const auto sample = (float) (v.level * std::sin (v.phase * twoPi));
                    left[i] += sample;

                    if (right != nullptr)
                        right[i] += sample;

                    v.phase += v.increment;
                    v.phase -= std::floor (v.phase);
                }

                v.age += numSamples;

                if (! v.held && v.level < 1.0e-5)
                    v.active = false;
            }
        }

        bool anyActive() const noexcept
        {
            for (const auto& v : voices)
                if (v.active)
                    return true;

            return false;
        }

    private:
        struct Voice
        {
            bool active = false;
            bool held = false;
            int channel = 0;
            int note = 0;
            double phase = 0.0;
            double increment = 0.0;
            double level = 0.0;
            double target = 0.0;
            double attackStep = 0.0;
            std::int64_t age = 0;
        };

        double incrementFor (int channel, int note) const noexcept
        {
            const auto bend = (channel >= 0 && channel < (int) bends.size()) ? bends[(size_t) channel] : 0.0;
            return 440.0 * std::pow (2.0, ((double) note - 69.0 + bend) / 12.0) / sampleRate;
        }

        std::array<Voice, maxVoices> voices {};
        std::array<double, 16> bends {};
        double sampleRate = 48000.0;
        double releaseSeconds = 0.02;
        double releaseCoefficient = 0.999;
    };
}
