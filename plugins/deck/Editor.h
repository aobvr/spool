#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

namespace spool::deck
{
    class Processor;

    // The empty Deck window of T1.01: the plugin's name and the engine version, nothing else.
    // T1.10 replaces it with the real window (DESIGN 8.7).
    class Editor final : public juce::AudioProcessorEditor
    {
    public:
        explicit Editor (Processor& processor);
        ~Editor() override;

        void paint (juce::Graphics& g) override;
        void resized() override;

    private:
        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Editor)
    };
}
