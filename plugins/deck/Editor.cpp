#include "Editor.h"

#include "Processor.h"

#include "spool_core/Version.h"

namespace spool::deck
{
    Editor::Editor (Processor& processor)
        : AudioProcessorEditor (processor)
    {
        setSize (480, 200);
    }

    Editor::~Editor() = default;

    void Editor::paint (juce::Graphics& g)
    {
        g.fillAll (juce::Colours::black);
        g.setColour (juce::Colours::white);

        const auto text = juce::String (JucePlugin_Name) + "\nengine " + spool::version();
        g.drawFittedText (text, getLocalBounds().reduced (16), juce::Justification::centred, 2);
    }

    void Editor::resized()
    {
    }
}
