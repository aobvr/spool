// In-process tests of the probe's processor, built twice: against the effect's and against the
// instrument's shared code (JucePlugin_IsSynth tells them apart). Without a host, through a fake play
// head, they reach what Steinberg's validator does not: the latency delay, the clicks on the probe's
// own beats, the click detector, the instrument's notes, the capture, the state and the window.
// Label "probe".

#include <catch2/catch_test_macros.hpp>

#include <juce_audio_processors/juce_audio_processors.h>

#include "ProbeParams.h"

#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter();

using namespace spool::probe;

namespace
{
    constexpr double rate = 48000.0;
    constexpr double bpm = 120.0;          // 24000 samples per beat
    constexpr int blockSize = 512;
    constexpr bool isInstrument = JucePlugin_IsSynth != 0;

    struct FakePlayHead final : juce::AudioPlayHead
    {
        double ppq = 0.0;
        bool playing = true;

        juce::Optional<PositionInfo> getPosition() const override
        {
            PositionInfo info;
            info.setIsPlaying (playing);
            info.setBpm (bpm);
            info.setPpqPosition (ppq);
            info.setPpqPositionOfLastBarStart (std::floor (ppq / 4.0) * 4.0);
            info.setTimeSignature (TimeSignature { 4, 4 });
            info.setTimeInSamples ((int64_t) std::llround (ppq * 60.0 * rate / bpm));
            return info;
        }

        void advance (int samples)
        {
            if (playing)
                ppq += samples * bpm / 60.0 / rate;
        }
    };

    std::filesystem::path freshDirectory (const char* name)
    {
        const auto dir = std::filesystem::path (SPOOL_PROBE_TEST_DIR) / name;
        std::error_code ec;
        std::filesystem::remove_all (dir, ec);
        std::filesystem::create_directories (dir, ec);
        _wputenv_s (L"SPOOL_PROBE_DIR", dir.c_str());
        return dir;
    }

    std::vector<std::filesystem::path> filesWithExtension (const std::filesystem::path& dir, const char* extension)
    {
        std::vector<std::filesystem::path> found;

        for (const auto& entry : std::filesystem::directory_iterator (dir))
            if (entry.path().extension() == extension)
                found.push_back (entry.path());

        return found;
    }

    std::vector<std::string> readLines (const std::filesystem::path& path)
    {
        std::vector<std::string> lines;
        std::ifstream in (path);

        for (std::string line; std::getline (in, line);)
            lines.push_back (line);

        return lines;
    }

    int countLines (const std::vector<std::string>& lines, const std::string& needle)
    {
        int count = 0;

        for (const auto& line : lines)
            if (line.find (needle) != std::string::npos)
                ++count;

        return count;
    }

    void setChoice (juce::AudioProcessor& p, int index, int choice)
    {
        auto* parameter = dynamic_cast<juce::AudioParameterChoice*> (p.getParameters()[index]);
        REQUIRE (parameter != nullptr);
        parameter->setValueNotifyingHost (parameter->convertTo0to1 ((float) choice));
    }
}

TEST_CASE (isInstrument ? "instrument processor: notes, delayed clicks, capture, state and window"
                        : "effect processor: delay, clicks, detector, capture, state and window", "[probe]")
{
    const juce::ScopedJuceInitialiser_GUI juceRuntime;
    const auto dir = freshDirectory (isInstrument ? "processor-instrument" : "processor-effect");
    constexpr int blocks = 200;               // 102400 samples: beat lines at 0, 24000, 48000, 72000, 96000
    constexpr int latency = 1024;
    constexpr int inputClick = 5000;
    std::vector<float> left;

    {
        std::unique_ptr<juce::AudioProcessor> p (createPluginFilter());
        REQUIRE (p->getParameters().size() == numParams);
        REQUIRE (p->getBypassParameter() == p->getParameters()[bypassParam]);

        setChoice (*p, latencyParam, 2);      // 1024 smp
        setChoice (*p, signalParam, 2);       // click on beats
        setChoice (*p, captureParam, 1);

        FakePlayHead head;
        p->setPlayHead (&head);
        p->setRateAndBufferSizeDetails (rate, blockSize);
        p->setNonRealtime (false);
        p->prepareToPlay (rate, blockSize);
        REQUIRE (p->getLatencySamples() == latency);

        juce::AudioBuffer<float> buffer (2, blockSize);
        juce::MidiBuffer midi;

        for (int b = 0; b < blocks; ++b)
        {
            buffer.clear();
            midi.clear();

            if constexpr (isInstrument)
            {
                if (b == 10)
                    midi.addEvent (juce::MidiMessage::noteOn (1, 69, (juce::uint8) 127), 100);
                if (b == 20)
                    midi.addEvent (juce::MidiMessage::noteOff (1, 69), 0);
            }
            else
            {
                const auto offset = inputClick - b * blockSize;

                if (offset >= 0 && offset < blockSize)
                {
                    buffer.setSample (0, offset, 0.5f);
                    buffer.setSample (1, offset, 0.5f);
                }
            }

            p->setNonRealtime (false);   // as JUCE's VST3 wrapper does before every block
            p->processBlock (buffer, midi);
            head.advance (blockSize);

            for (int i = 0; i < blockSize; ++i)
                left.push_back (buffer.getSample (0, i));
        }

        // The state is the parameters, and a restore keeps them.
        juce::MemoryBlock state;
        p->getStateInformation (state);
        REQUIRE (state.getSize() == 12u + 4u * (size_t) numParams);
        setChoice (*p, tagParam, 3);
        p->setStateInformation (state.getData(), (int) state.getSize());
        REQUIRE (dynamic_cast<juce::AudioParameterChoice*> (p->getParameters()[tagParam])->getIndex() == 0);
        REQUIRE (dynamic_cast<juce::AudioParameterChoice*> (p->getParameters()[latencyParam])->getIndex() == 2);

        // The window opens and closes.
        {
            std::unique_ptr<juce::AudioProcessorEditor> editor (p->createEditorAndMakeActive());
            REQUIRE (editor != nullptr);
            REQUIRE (editor->getWidth() > 0);
        }

        REQUIRE (std::isinf (p->getTailLengthSeconds()) == false);
        p->releaseResources();
        p->setPlayHead (nullptr);
    }

    // The probe's own clicks: one sample at -6 dBFS on each beat line, delayed by the latency (the
    // instrument's note has long died away by the second one).
    for (const int beat : { 0, 24000, 48000, 72000, 96000 })
        REQUIRE (std::abs (left[(size_t) (beat + latency)] - clickLevel) < 1.0e-6f);

    if constexpr (isInstrument)
    {
        // A4 from block 10, delayed by the latency: silence between the first click and the note,
        // sound after the note's 2 ms attack.
        const auto onset = 10 * blockSize + 100 + latency;
        float before = 0.0f, after = 0.0f;
        for (int i = latency + 1; i < onset; ++i)
            before = std::max (before, std::abs (left[(size_t) i]));
        for (int i = onset + 200; i < onset + 2000; ++i)
            after = std::max (after, std::abs (left[(size_t) i]));
        REQUIRE (before < 1.0e-6f);
        REQUIRE (after > 0.05f);
    }
    else
    {
        // The input click, delayed by the latency; silence elsewhere.
        REQUIRE (left[(size_t) (inputClick + latency)] == 0.5f);
        REQUIRE (left[(size_t) (inputClick + latency + 1)] == 0.0f);
        REQUIRE (left[(size_t) (inputClick + latency - 1)] == 0.0f);
    }

    // The log: written by the writer thread, which the destructor joined.
    const auto logs = filesWithExtension (dir, ".jsonl");
    REQUIRE (logs.size() == 1);
    const auto lines = readLines (logs[0]);
    REQUIRE (countLines (lines, "\"e\":\"open\"") == 1);
    REQUIRE (countLines (lines, "\"e\":\"ptab\"") == numParams);
    REQUIRE (countLines (lines, "\"e\":\"construct\"") == 1);
    REQUIRE (countLines (lines, "\"e\":\"prepare\"") == 1);
    REQUIRE (countLines (lines, "\"e\":\"latency\"") >= 1);
    REQUIRE (countLines (lines, "\"smp\":1024,\"choice\":2") >= 1);
    REQUIRE (countLines (lines, "\"e\":\"block\"") == blocks);
    REQUIRE (countLines (lines, "\"clk\":1") == 5);
    REQUIRE (countLines (lines, "\"e\":\"capStart\"") == 1);
    REQUIRE (countLines (lines, "\"e\":\"capStop\"") == 1);
    REQUIRE (countLines (lines, "\"frames\":102400") == 1);
    REQUIRE (countLines (lines, "\"e\":\"getState\"") == 1);
    REQUIRE (countLines (lines, "\"e\":\"setState\"") == 1);
    REQUIRE (countLines (lines, "\"e\":\"editorOpen\"") == 1);
    REQUIRE (countLines (lines, "\"e\":\"editorClose\"") == 1);
    REQUIRE (countLines (lines, "\"e\":\"getTail\"") == 1);
    REQUIRE (countLines (lines, "\"e\":\"release\"") == 1);
    REQUIRE (countLines (lines, "\"e\":\"destruct\"") == 1);
    REQUIRE (countLines (lines, "\"e\":\"close\"") == 1);
    REQUIRE (countLines (lines, "\"e\":\"lost\"") == 0);
    REQUIRE (countLines (lines, "\"perBlockNonrt\":200") == 1); // every per-block call paired and dropped

    if constexpr (isInstrument)
    {
        REQUIRE (countLines (lines, "\"e\":\"midi\"") == 2);
        REQUIRE (countLines (lines, "\"b\":[144,69,127]") == 1);
    }
    else
    {
        REQUIRE (countLines (lines, "\"e\":\"click\"") == 1);
        REQUIRE (countLines (lines, "\"smp\":5000,\"bs\":4608,\"o\":392") == 1);
    }

    // The capture: 102400 stereo float frames.
    const auto wavs = filesWithExtension (dir, ".wav");
    REQUIRE (wavs.size() == 1);
    REQUIRE (std::filesystem::file_size (wavs[0]) == 44u + 102400u * 2u * 4u);
}
