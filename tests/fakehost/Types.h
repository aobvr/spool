#pragma once

// Plain data shared by the fake host's builders and the host itself.

#include <cstdint>
#include <string>
#include <vector>

namespace spool::fakehost
{
    // What prepare() sets up: the buses and the processing setup.
    struct Setup
    {
        double sampleRate = 48000.0;
        std::int32_t maxBlock = 512;      // ProcessSetup::maxSamplesPerBlock
        bool offline = false;             // ProcessSetup::processMode kOffline (an export) instead of kRealtime
        std::int32_t inputChannels = 2;   // the main audio input bus: 1 or 2 (0 deactivates it)
        std::int32_t outputChannels = 2;  // the main audio output bus: 1 or 2 (0 deactivates it)
        bool inPlace = false;             // the main output's buffers are the main input's, as some hosts pass them
    };

    // A plugin's state as a host stores it: the component's stream and the controller's.
    struct PluginState
    {
        std::vector<std::uint8_t> component;
        std::vector<std::uint8_t> controller;
        bool hasController = false;  // the controller wrote a state (JUCE's controllers write none)

        friend bool operator==(const PluginState&, const PluginState&) = default;
    };

    // One automation point: the parameter takes `value` (normalised) at timeline sample `sample`.
    struct ParamPoint
    {
        std::int64_t sample = 0;
        std::uint32_t id = 0;  // the VST3 ParamID
        double value = 0.0;
    };

    // One note event at a timeline sample.
    struct NoteEvent
    {
        std::int64_t sample = 0;
        bool on = true;
        std::int16_t channel = 0;
        std::int16_t pitch = 69;
        float velocity = 0.8f;
        std::int32_t noteId = -1;
    };

    // How fast a run calls process().
    struct Pace
    {
        // 0: as fast as possible (an offline render); 1: real time; 2: twice real time, and so on.
        double speed = 0.0;

        [[nodiscard]] static Pace fastest() noexcept { return {0.0}; }
        [[nodiscard]] static Pace realTime(double speed = 1.0) noexcept { return {speed}; }
    };
}
