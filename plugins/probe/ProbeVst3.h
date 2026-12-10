#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include <memory>

namespace spool::probe
{
    class ProbeWriter;

    // The VST3-only part of the probe, through JUCE's VST3ClientExtensions:
    //   - it implements IAudioPresentationLatency, which JUCE does not, and logs every
    //     setAudioPresentationLatencySamples call (M7: the presentation-latency values on the Master,
    //     DESIGN 6.8.3 head trim);
    //   - it logs setIComponentHandler and setIHostApplication, with the name the host gives itself.
    //
    // The interface object is reference counted and holds only a weak reference to the log, so a
    // host that keeps it past the processor's life calls into nothing.
    std::unique_ptr<juce::VST3ClientExtensions> makeVst3Extensions (std::weak_ptr<ProbeWriter> writer);
}
