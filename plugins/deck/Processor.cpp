#include "Processor.h"

#include "Editor.h"

namespace spool::deck
{
    Processor::Processor()
        : AudioProcessor (BusesProperties()
                              .withInput ("Input", juce::AudioChannelSet::stereo(), true)
                              .withOutput ("Output", juce::AudioChannelSet::stereo(), true))
    {
    }

    Processor::~Processor() = default;

    void Processor::prepareToPlay (double, int)
    {
    }

    void Processor::releaseResources()
    {
    }

    bool Processor::isBusesLayoutSupported (const BusesLayout& layouts) const
    {
        // Stereo in and out, mono in and out accepted (DESIGN 6.13).
        const auto& in = layouts.getMainInputChannelSet();
        const auto& out = layouts.getMainOutputChannelSet();

        if (in != out)
            return false;

        return out == juce::AudioChannelSet::mono() || out == juce::AudioChannelSet::stereo();
    }

    void Processor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
    {
        // The input arrives in the buffer the output is read from, so passing the audio through is
        // leaving it alone. Only an output channel with no input behind it would need clearing,
        // and the supported layouts have none.
        for (auto channel = getTotalNumInputChannels(); channel < getTotalNumOutputChannels(); ++channel)
            buffer.clear (channel, 0, buffer.getNumSamples());
    }

    juce::AudioProcessorEditor* Processor::createEditor()
    {
        return new Editor (*this);
    }

    bool Processor::hasEditor() const
    {
        return true;
    }

    const juce::String Processor::getName() const
    {
        return JucePlugin_Name;
    }

    bool Processor::acceptsMidi() const
    {
        return false;
    }

    bool Processor::producesMidi() const
    {
        return false;
    }

    bool Processor::isMidiEffect() const
    {
        return false;
    }

    double Processor::getTailLengthSeconds() const
    {
        return 0.0;
    }

    int Processor::getNumPrograms()
    {
        // JUCE asks for at least one program, and its VST3 wrapper then shows a one-entry program
        // list, which Steinberg's validator wants named. There are no presets (DESIGN 6.13).
        return 1;
    }

    int Processor::getCurrentProgram()
    {
        return 0;
    }

    void Processor::setCurrentProgram (int)
    {
    }

    const juce::String Processor::getProgramName (int)
    {
        return "Default";
    }

    void Processor::changeProgramName (int, const juce::String&)
    {
    }

    void Processor::getStateInformation (juce::MemoryBlock&)
    {
    }

    void Processor::setStateInformation (const void*, int)
    {
    }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new spool::deck::Processor();
}
