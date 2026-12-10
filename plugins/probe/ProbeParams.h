#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <string>
#include <string_view>

namespace spool::probe
{
    // The probe's parameters, in host index order (DESIGN 13.2, PLAN T1.13). The processor builds
    // them from this table and the log writer uses it to name parameter changes, so both always
    // agree. Both probe plugins have the same list.
    //
    //   0..4    the probe's own test controls: latency, tail, signal, capture, tag
    //   5..132  128 inert slots, "slot001" .. "slot128": somewhere for an FL automation link to land
    //           after a channel's generator is replaced (M12), logged like every other change
    //   133     bypass (the probe's own, so JUCE adds none)
    //
    // Parameter IDs and the choice lists never change, so the FL test projects made with the probe
    // (tests\fl\probe_*.flp) keep their links and values.
    enum ParamIndex : int
    {
        latencyParam = 0,
        tailParam,
        signalParam,
        captureParam,
        tagParam,
        firstSlotParam
    };

    inline constexpr int numSlots = 128;
    inline constexpr int bypassParam = firstSlotParam + numSlots;
    inline constexpr int numParams = bypassParam + 1;

    // Reported latency: a fixed number of samples plus a number of seconds at the current rate.
    // The probe really delays its output by this amount, as an honest latent plugin does, so
    // whether FL compensates it shows in where the probe's clicks land (M3, M5, M20).
    struct LatencyChoice
    {
        std::string_view name;
        int samples;
        double seconds;
    };

    inline constexpr std::array<LatencyChoice, 9> latencyChoices { {
        { "0", 0, 0.0 },
        { "66 smp", 66, 0.0 },        // the Deck's latency
        { "1024 smp", 1024, 0.0 },
        { "0.25 s", 0, 0.25 },        // a bus lookahead (DESIGN 6.6.2)
        { "0.5 s", 0, 0.5 },
        { "1 s", 0, 1.0 },            // M5: 1, 5, 12 and 30 s on the Master
        { "5 s", 0, 5.0 },
        { "12 s", 0, 12.0 },
        { "30 s", 0, 30.0 },
    } };

    // The delay line holds this much at any rate, so every choice works without a re-prepare.
    inline constexpr double maxLatencySeconds = 30.0;

    inline int latencySamplesFor (int choice, double sampleRate) noexcept
    {
        if (choice < 0 || choice >= (int) latencyChoices.size() || ! (sampleRate > 0.0))
            return 0;

        const auto& c = latencyChoices[(size_t) choice];
        return c.samples + (int) std::lround (c.seconds * sampleRate);
    }

    // Reported tail. The instrument's notes also ring out for this long after their note-off (10 s
    // for "infinite"), so a generator with a long tail exists for M6.
    inline constexpr std::array<std::string_view, 4> tailChoices { "0", "2 s", "10 s", "infinite" };

    inline double tailSecondsFor (int choice) noexcept
    {
        switch (choice)
        {
            case 1:  return 2.0;
            case 2:  return 10.0;
            case 3:  return std::numeric_limits<double>::infinity();
            default: return 0.0;
        }
    }

    // How long a released note rings: the tail, with "infinite" ringing 10 s and "0" 20 ms.
    inline double releaseSecondsFor (int choice) noexcept
    {
        const auto tail = tailSecondsFor (choice);
        return std::isinf (tail) ? 10.0 : std::max (tail, 0.02);
    }

    // What the probe adds to its output. A click is one sample at -6 dBFS on the first sample at
    // or after each bar or beat line of the probe's own PPQ, before the latency delay. The tone is
    // 1 kHz at -30 dBFS, whatever the input (an effect that sounds over silence, for M6 and M27).
    enum SignalChoice : int
    {
        signalOff = 0,
        signalClickBars,
        signalClickBeats,
        signalTone
    };

    inline constexpr std::array<std::string_view, 4> signalChoices { "off", "click on bars", "click on beats", "tone" };
    inline constexpr std::array<std::string_view, 2> offOnChoices { "off", "on" };

    inline constexpr float clickLevel = 0.5f;     // -6 dBFS
    inline constexpr float toneLevel = 0.0316f;   // -30 dBFS
    inline constexpr double toneHz = 1000.0;

    // A label the user gives an instance, so the report can tell several probes apart even if FL
    // sends no track names.
    inline constexpr std::array<std::string_view, 9> tagChoices { "-", "A", "B", "C", "D", "E", "F", "G", "H" };

    // The probe's state: "SPRB", a format version, the parameter count, then each normalised value
    // as a float, all little-endian.
    inline constexpr std::uint32_t stateMagic = 0x42525053u; // "SPRB"
    inline constexpr std::int32_t stateVersion = 1;

    // The choice a normalised value selects, as JUCE's AudioParameterChoice maps it:
    // index = round(v * (count - 1)).
    inline int choiceIndex (float normalised, std::size_t count) noexcept
    {
        const auto last = (long) count - 1;
        return (int) std::clamp (std::lround ((double) normalised * (double) last), 0L, last);
    }

    inline std::string paramId (int index)
    {
        switch (index)
        {
            case latencyParam: return "latency";
            case tailParam:    return "tail";
            case signalParam:  return "signal";
            case captureParam: return "capture";
            case tagParam:     return "tag";
            case bypassParam:  return "bypass";
            default:           break;
        }

        if (index >= firstSlotParam && index < firstSlotParam + numSlots)
        {
            char text[16];
            std::snprintf (text, sizeof (text), "slot%03d", index - firstSlotParam + 1);
            return text;
        }

        return "?";
    }

    inline std::string paramName (int index)
    {
        switch (index)
        {
            case latencyParam: return "Latency";
            case tailParam:    return "Tail";
            case signalParam:  return "Signal";
            case captureParam: return "Capture";
            case tagParam:     return "Tag";
            case bypassParam:  return "Bypass";
            default:           break;
        }

        if (index >= firstSlotParam && index < firstSlotParam + numSlots)
        {
            char text[16];
            std::snprintf (text, sizeof (text), "Slot %03d", index - firstSlotParam + 1);
            return text;
        }

        return "?";
    }

    // The number of steps of a parameter (choices), or 0 for a continuous one.
    inline int paramSteps (int index) noexcept
    {
        switch (index)
        {
            case latencyParam: return (int) latencyChoices.size();
            case tailParam:    return (int) tailChoices.size();
            case signalParam:  return (int) signalChoices.size();
            case captureParam: return (int) offOnChoices.size();
            case tagParam:     return (int) tagChoices.size();
            case bypassParam:  return (int) offOnChoices.size();
            default:           return 0;
        }
    }

    // The value text of a normalised value, as the host would show it.
    inline std::string paramText (int index, float normalised)
    {
        switch (index)
        {
            case latencyParam: return std::string (latencyChoices[(size_t) choiceIndex (normalised, latencyChoices.size())].name);
            case tailParam:    return std::string (tailChoices[(size_t) choiceIndex (normalised, tailChoices.size())]);
            case signalParam:  return std::string (signalChoices[(size_t) choiceIndex (normalised, signalChoices.size())]);
            case captureParam: return std::string (offOnChoices[(size_t) choiceIndex (normalised, offOnChoices.size())]);
            case tagParam:     return std::string (tagChoices[(size_t) choiceIndex (normalised, tagChoices.size())]);
            case bypassParam:  return std::string (offOnChoices[(size_t) choiceIndex (normalised, offOnChoices.size())]);
            default:           break;
        }

        char text[32];
        std::snprintf (text, sizeof (text), "%.4f", (double) normalised);
        return text;
    }
}
