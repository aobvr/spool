#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include <memory>

namespace spool::deck
{
    class Processor;

    // The Deck's VST3 extensions (JUCE's VST3ClientExtensions), in every build:
    //   - IAudioPresentationLatency (VST3), which JUCE's wrapper does not offer: the host's presentation latency for
    //     the main input is the export print's head trim, source 1 (DESIGN 6.8.3 step 5, FL 26.2 M7). Each call goes
    //     to Processor::notePresentationLatency.
    //   - in development builds, the test channel beside it: every other query goes to `inner` (TestChannel.h), which
    //     the processor owns and which must outlive these extensions.
    // The processor's destructor calls detachVst3Extensions first: a reference the host keeps answers kResultOk and
    // changes nothing from then on.
    std::unique_ptr<juce::VST3ClientExtensions> makeVst3Extensions(Processor& processor, juce::VST3ClientExtensions* inner);
    void detachVst3Extensions(juce::VST3ClientExtensions& extensions) noexcept;
}
