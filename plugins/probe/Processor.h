#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include <atomic>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "ProbeParams.h"
#include "support/Clicks.h"
#include "support/ProbeVoices.h"
#include "support/ProbeWriter.h"

namespace spool::probe
{
    // The logging probe of DESIGN 13.2 (PLAN T1.13), built twice from these sources: as an
    // instrument ("Spool Probe Instrument (dev)", JucePlugin_IsSynth = 1) and as an effect ("Spool
    // Probe Effect (dev)"). Development identity only; never installed for normal use.
    //
    // It logs, from its writer thread, everything the host does to it: every block's size, flags,
    // PPQ, tempo, process mode and wall-clock time; the thread of every lifecycle and state call;
    // every getTailSamples and setProcessing(false) call; the track name; parameter changes; MIDI;
    // and the presentation latency. The audio thread only writes records to a lock-free queue. Its
    // message thread also logs the titles of the windows it owns, read with GetWindowText and with
    // InternalGetWindowText (M28).
    //
    // Its test controls (ProbeParams.h): a reported latency that the probe also applies as a real
    // delay, a reported tail, clicks on bars or beats of its own PPQ or a tone, a capture of its
    // input (the effect) to a WAV, and a tag. The effect also finds clicks in its input, so a probe
    // on the Master tells where a generator's clicks arrive against the Master's PPQ (M3, M20).
    //
    // It does not link spool_core: it measures the host, not Spool.
    class Processor final : public juce::AudioProcessor,
                            private juce::AudioProcessorParameter::Listener,
                            private juce::Timer
    {
    public:
        Processor();
        ~Processor() override;

        void prepareToPlay (double sampleRate, int maximumExpectedSamplesPerBlock) override;
        void releaseResources() override;
        void reset() override;
        void setNonRealtime (bool isNonRealtime) noexcept override;
        bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
        void processorLayoutsChanged() override;

        void processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi) override;
        using AudioProcessor::processBlock;

        juce::AudioProcessorEditor* createEditor() override;
        bool hasEditor() const override;

        const juce::String getName() const override;
        bool acceptsMidi() const override;
        bool producesMidi() const override;
        bool isMidiEffect() const override;
        double getTailLengthSeconds() const override;

        int getNumPrograms() override;
        int getCurrentProgram() override;
        void setCurrentProgram (int index) override;
        const juce::String getProgramName (int index) override;
        void changeProgramName (int index, const juce::String& newName) override;

        void getStateInformation (juce::MemoryBlock& destData) override;
        void setStateInformation (const void* data, int sizeInBytes) override;

        void updateTrackProperties (const TrackProperties& properties) override;
        juce::AudioProcessorParameter* getBypassParameter() const override;
        juce::VST3ClientExtensions* getVST3ClientExtensions() override;

        //==========================================================================================
        // For the window

        struct Status
        {
            std::atomic<std::int64_t> blocks { 0 };
            std::atomic<int> lastBlockSize { 0 };
            std::atomic<std::uint32_t> lastThread { 0 };
            std::atomic<double> bpm { 0.0 };
            std::atomic<double> ppq { 0.0 };
            std::atomic<bool> positionValid { false };
            std::atomic<bool> playing { false };
            std::atomic<bool> offline { false };
            std::atomic<bool> capturing { false };
            std::atomic<int> clicksFound { 0 };
        };

        const Status& status() const noexcept { return state; }
        int appliedLatencySamples() const noexcept { return appliedLatency.load (std::memory_order_relaxed); }
        int instanceNumber() const noexcept { return instance; }
        ProbeWriter& log() noexcept { return *writer; }
        juce::RangedAudioParameter& control (int index) const noexcept { return *params[(size_t) index]; }

        // A line from the window (message thread): type and pre-formatted JSON members.
        void logText (std::string_view type, std::string_view fields);

        // The WAV the window's drag tile offers to FL's Playlist (M16), written on first use.
        std::filesystem::path dragTestFile();

    private:
        static BusesProperties makeBuses();

        void parameterValueChanged (int parameterIndex, float newValue) override;
        void parameterGestureChanged (int parameterIndex, bool gestureIsStarting) override;
        void timerCallback() override;

        void applyLatency (std::uint8_t reason); // 0 prepare, 1 parameter moved, 2 state restored
        void logMessageThreadWindows();          // the timer, every 5 s (M28)
        void push (const Event& e) noexcept
        {
            if (writer != nullptr)
                writer->push (e);
        }
        int choiceOf (int index) const noexcept;

        void handleMidi (const std::uint8_t* data, int size) noexcept;
        void addSignal (juce::AudioBuffer<float>& buffer, int numSamples, int numOut, int signal,
                        bool playing, bool ppqValid, bool bpmValid, double ppq, double bpm,
                        double barLength, double barOrigin, std::uint16_t& flags) noexcept;
        int applyDelay (juce::AudioBuffer<float>& buffer, int numSamples, int numOut) noexcept;
        void captureBlock (const juce::AudioBuffer<float>& buffer, int numSamples, int numChannels,
                           std::int64_t blockStart, std::int32_t& captured) noexcept;

        const int instance;
        std::vector<juce::RangedAudioParameter*> params;
        juce::AudioParameterChoice* bypass = nullptr;

        std::shared_ptr<ProbeWriter> writer;
        std::unique_ptr<juce::VST3ClientExtensions> extensions;

        Status state;
        std::atomic<int> appliedLatency { 0 };
        std::atomic<bool> latencyDirty { false };
        std::atomic<bool> latencyMoved { false };  // by the host or the window, not by a restore
        std::atomic<std::uint64_t> lastNonRealtimeCall { 0 }; // (seq << 32) | thread id
        std::atomic<std::uint32_t> nonRealtimeCalls { 0 };
        std::atomic<bool> lastPlaying { false };
        std::atomic<double> preparedRate { 0.0 };
        std::atomic<int> delayCapacity { 0 };   // samples per channel of delayLine

        // Set by prepareToPlay and used by processBlock. The host never runs the two at once
        // (VST3; in FL, JUCE's lock around setActive and process), and JUCE's callback lock
        // orders successive blocks on different threads.
        double sampleRate = 0.0;
        std::int64_t samplesProcessed = 0;
        std::uint32_t lastClaimedNonRealtime = 0;
        bool wasPlaying = false;
        int lastTailChoice = -1;
        double tonePhase = 0.0;
        ClickGrid clickGrid;
        ClickDetector clickDetector;
        ProbeVoices voices;

        std::vector<float> delayLine;   // two channels of delayCapacity samples
        int delayWrite = 0;

        bool capturing = false;
        std::uint32_t captureId = 0;
        std::int64_t captureRetryAt = 0;
        std::int64_t captureFramesPushed = 0;

        // The message thread's window titles (logMessageThreadWindows; the timer only).
        juce::uint32 lastWindowTitlesCheck = 0;
        bool windowTitlesChecked = false;
        std::string lastWindowTitles;

        static constexpr int maxMidiRecordsPerBlock = 256;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Processor)
    };
}
