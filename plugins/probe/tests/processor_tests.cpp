// In-process tests of the probe's processor, built twice: against the effect's and against the
// instrument's shared code (JucePlugin_IsSynth tells them apart). Without a host, through a fake play
// head, they reach what Steinberg's validator does not: the latency delay, the clicks on the probe's
// own beats, the click detector, the instrument's notes, the capture, the state and the window; and,
// with this thread's message loop run as JUCE's message thread, the Latency moved while the probe
// processes (M5) and the titles of the windows the message thread owns (M28).
// Label "probe".

#include <catch2/catch_test_macros.hpp>

#include <juce_audio_processors/juce_audio_processors.h>

#include "ProbeParams.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#ifndef NOMINMAX
 #define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
 #define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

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

    // Lines containing every one of the needles.
    int countLinesWithAll (const std::vector<std::string>& lines, std::initializer_list<const char*> needles)
    {
        return (int) std::count_if (lines.begin(), lines.end(), [&] (const std::string& line)
        {
            return std::all_of (needles.begin(), needles.end(), [&] (const char* needle)
            {
                return line.find (needle) != std::string::npos;
            });
        });
    }

    // The index of the first line containing needle, or -1.
    int firstLine (const std::vector<std::string>& lines, const std::string& needle)
    {
        for (std::size_t i = 0; i < lines.size(); ++i)
            if (lines[i].find (needle) != std::string::npos)
                return (int) i;

        return -1;
    }

    // Runs this thread's message loop until done() or the time is up. The test's thread is JUCE's
    // message thread (ScopedJuceInitialiser_GUI made it so), and JUCE's timer thread posts every
    // round of timer callbacks to this loop, as it posts them to FL's main thread in FL.
    template <typename Done>
    bool runMessageLoopUntil (Done&& done, double timeoutMs = 5000.0)
    {
        const auto end = juce::Time::getMillisecondCounterHiRes() + timeoutMs;

        while (! done())
        {
            if (juce::Time::getMillisecondCounterHiRes() > end)
                return false;

            MSG message {};

            while (PeekMessageW (&message, nullptr, 0, 0, PM_REMOVE))
            {
                TranslateMessage (&message);
                DispatchMessageW (&message);
            }

            if (! done())
                MsgWaitForMultipleObjects (0, nullptr, FALSE, 2, QS_ALLINPUT);
        }

        return true;
    }

    // The host's side of a latency change. JUCE's VST3 wrapper is such a listener: it turns
    // audioProcessorChanged with latencyChanged into restartComponent (kLatencyChanged).
    struct HostListener final : juce::AudioProcessorListener
    {
        struct LatencyChange
        {
            int samples = 0;
            bool onMessageThread = false;
        };

        std::vector<LatencyChange> latencyChanges;

        void audioProcessorParameterChanged (juce::AudioProcessor*, int, float) override {}

        void audioProcessorChanged (juce::AudioProcessor* processor, const ChangeDetails& details) override
        {
            if (details.latencyChanged)
                latencyChanges.push_back ({ processor->getLatencySamples(), juce::MessageManager::existsAndIsCurrentThread() });
        }
    };

    // Counts rounds of JUCE's timer callbacks on the message thread.
    struct TickCounter final : juce::Timer
    {
        int count = 0;
        void timerCallback() override { ++count; }
    };

    // Answers WM_GETTEXT itself, with a text other than the title Windows stores for the window.
    LRESULT CALLBACK answeringWindowProc (HWND window, UINT message, WPARAM wParam, LPARAM lParam)
    {
        static constexpr wchar_t answer[] = L"Answered title";
        constexpr auto length = (LRESULT) (std::size (answer) - 1);

        if (message == WM_GETTEXTLENGTH)
            return length;

        if (message == WM_GETTEXT)
        {
            auto* out = reinterpret_cast<wchar_t*> (lParam);
            const auto capacity = (LRESULT) wParam;

            if (out == nullptr || capacity <= 0)
                return 0;

            const auto count = std::min (length, capacity - 1);
            std::copy_n (answer, (std::size_t) count, out);
            out[count] = L'\0';
            return count;
        }

        return DefWindowProcW (window, message, wParam, lParam);
    }

    // Two visible top-level windows of the calling thread: one whose title is the one Windows
    // stores, one that answers WM_GETTEXT with another text. Off-screen tool windows that never
    // take the focus, so nobody sees them.
    struct TestWindows
    {
        static constexpr const wchar_t* storedClass = L"SpoolProbeTestStored";
        static constexpr const wchar_t* answeringClass = L"SpoolProbeTestAnswering";

        HWND plain = nullptr;
        HWND answering = nullptr;

        TestWindows()
        {
            const auto module = GetModuleHandleW (nullptr);

            WNDCLASSEXW windowClass {};
            windowClass.cbSize = sizeof (windowClass);
            windowClass.hInstance = module;
            windowClass.lpfnWndProc = DefWindowProcW;
            windowClass.lpszClassName = storedClass;
            RegisterClassExW (&windowClass);

            windowClass.lpfnWndProc = answeringWindowProc;
            windowClass.lpszClassName = answeringClass;
            RegisterClassExW (&windowClass);

            const auto make = [module] (const wchar_t* className, const wchar_t* title)
            {
                const auto window = CreateWindowExW (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, className, title, WS_POPUP,
                                                     -32000, -32000, 1, 1, nullptr, nullptr, module, nullptr);

                if (window != nullptr)
                    ShowWindow (window, SW_SHOWNOACTIVATE);

                return window;
            };

            plain = make (storedClass, L"Plain title");
            answering = make (answeringClass, L"Stored title");
        }

        ~TestWindows()
        {
            const auto module = GetModuleHandleW (nullptr);

            for (const auto window : { plain, answering })
                if (window != nullptr)
                    DestroyWindow (window);

            UnregisterClassW (storedClass, module);
            UnregisterClassW (answeringClass, module);
        }

        bool shown() const
        {
            return plain != nullptr && answering != nullptr && IsWindowVisible (plain) && IsWindowVisible (answering);
        }

        TestWindows (const TestWindows&) = delete;
        TestWindows& operator= (const TestWindows&) = delete;
    };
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

TEST_CASE (isInstrument ? "instrument processor: Latency moved while processing is applied on the message thread, reported and logged"
                        : "effect processor: Latency moved while processing is applied on the message thread, reported and logged",
           "[probe]")
{
    // M5 moves the Master probe's Latency while FL plays. The path: the parameter moves (host
    // automation on the audio thread, the window on the message thread), the processor's 20 Hz
    // timer on the message thread calls applyLatency, which switches the delay, logs the change and
    // calls setLatencySamples, and JUCE tells the host.
    const juce::ScopedJuceInitialiser_GUI juceRuntime;
    const auto dir = freshDirectory (isInstrument ? "latency-instrument" : "latency-effect");
    constexpr int moveBlock = 20;             // the parameter moves before block 20 (sample 10240)
    constexpr int blocks = 200;               // beat lines at 0, 24000, 48000, 72000, 96000
    constexpr int latency = 1024;             // Latency choice 2
    constexpr int inputClick = 30000;         // the effect's input click, after the switch
    std::vector<float> left;
    HostListener host;

    {
        std::unique_ptr<juce::AudioProcessor> p (createPluginFilter());
        p->addListener (&host);
        setChoice (*p, signalParam, 2);       // a click on every beat

        auto* latencyChoice = dynamic_cast<juce::AudioParameterChoice*> (p->getParameters()[latencyParam]);
        REQUIRE (latencyChoice != nullptr);

        FakePlayHead head;
        p->setPlayHead (&head);
        p->setRateAndBufferSizeDetails (rate, blockSize);
        p->setNonRealtime (false);
        p->prepareToPlay (rate, blockSize);
        REQUIRE (p->getLatencySamples() == 0);

        juce::AudioBuffer<float> buffer (2, blockSize);
        juce::MidiBuffer midi;

        const auto process = [&] (int b)
        {
            buffer.clear();

            if constexpr (! isInstrument)
            {
                const auto offset = inputClick - b * blockSize;

                if (offset >= 0 && offset < blockSize)
                {
                    buffer.setSample (0, offset, 0.5f);
                    buffer.setSample (1, offset, 0.5f);
                }
            }

            p->setNonRealtime (false);
            p->processBlock (buffer, midi);
            head.advance (blockSize);

            for (int i = 0; i < blockSize; ++i)
                left.push_back (buffer.getSample (0, i));
        };

        for (int b = 0; b < moveBlock; ++b)
            process (b);

        // Host automation: the parameter moves on another thread (JUCE's VST3 wrapper sets it on
        // the audio thread, inside process). Nothing changes until the message thread applies it.
        std::thread ([latencyChoice] { latencyChoice->setValueNotifyingHost (latencyChoice->convertTo0to1 (2.0f)); }).join();
        REQUIRE (p->getLatencySamples() == 0);
        process (moveBlock);
        REQUIRE (host.latencyChanges.empty());

        REQUIRE (runMessageLoopUntil ([&] { return p->getLatencySamples() == latency; }));
        REQUIRE (host.latencyChanges.size() == 1);
        REQUIRE (host.latencyChanges[0].samples == latency);
        REQUIRE (host.latencyChanges[0].onMessageThread);

        for (int b = moveBlock + 1; b < blocks; ++b)
            process (b);

        // The window moves it on the message thread, and a restore brings the saved choice back:
        // the timer applies both in the same way.
        juce::MemoryBlock saved;
        p->getStateInformation (saved);       // Latency 1024 smp
        latencyChoice->setValueNotifyingHost (latencyChoice->convertTo0to1 (1.0f));   // 66 smp
        REQUIRE (runMessageLoopUntil ([&] { return p->getLatencySamples() == 66; }));
        p->setStateInformation (saved.getData(), (int) saved.getSize());
        REQUIRE (runMessageLoopUntil ([&] { return p->getLatencySamples() == latency; }));

        REQUIRE (host.latencyChanges.size() == 3);
        REQUIRE (host.latencyChanges[1].samples == 66);
        REQUIRE (host.latencyChanges[2].samples == latency);
        REQUIRE (host.latencyChanges[1].onMessageThread);
        REQUIRE (host.latencyChanges[2].onMessageThread);

        p->releaseResources();
        p->removeListener (&host);
        p->setPlayHead (nullptr);
    }

    // The output: the click of beat 0 came through at latency 0; every later one is 1024 samples late.
    REQUIRE (left.size() == (size_t) (blocks * blockSize));
    REQUIRE (left[0] == clickLevel);

    for (const int beat : { 24000, 48000, 72000, 96000 })
    {
        REQUIRE (left[(size_t) beat] == 0.0f);
        REQUIRE (left[(size_t) (beat + latency)] == clickLevel);
    }

    if constexpr (! isInstrument)
    {
        REQUIRE (left[(size_t) inputClick] == 0.0f);
        REQUIRE (left[(size_t) (inputClick + latency)] == 0.5f);
    }

    // The log: the move on another thread, its application on the message thread, then the
    // window's move and the restore.
    const auto logs = filesWithExtension (dir, ".jsonl");
    REQUIRE (logs.size() == 1);
    const auto lines = readLines (logs[0]);
    REQUIRE (countLines (lines, "\"e\":\"latency\"") == 3);
    REQUIRE (countLines (lines, "\"msg\":0,\"i\":0,\"id\":\"latency\",\"v\":0.25,\"text\":\"1024 smp\"") == 1);
    REQUIRE (countLines (lines, "\"msg\":1,\"smp\":1024,\"choice\":2,\"sr\":48000,\"why\":\"param\"") == 1);
    REQUIRE (countLines (lines, "\"msg\":1,\"smp\":66,\"choice\":1,\"sr\":48000,\"why\":\"param\"") == 1);
    REQUIRE (countLines (lines, "\"msg\":1,\"smp\":1024,\"choice\":2,\"sr\":48000,\"why\":\"restore\"") == 1);

    // Each block's applied latency: 0 up to the block after the move, then 1024. The change is
    // logged between those two blocks.
    REQUIRE (countLinesWithAll (lines, { "\"e\":\"block\"", "\"lat\":0," }) == moveBlock + 1);
    REQUIRE (countLinesWithAll (lines, { "\"e\":\"block\"", "\"lat\":1024," }) == blocks - moveBlock - 1);
    const auto change = firstLine (lines, "\"why\":\"param\"");
    REQUIRE (firstLine (lines, "\"smp\":10240,\"n\":512") >= 0);
    REQUIRE (change > firstLine (lines, "\"smp\":10240,\"n\":512"));
    REQUIRE (change < firstLine (lines, "\"smp\":10752,\"n\":512"));
}

TEST_CASE (isInstrument ? "instrument processor: logs the titles of its message thread's windows with GetWindowText and InternalGetWindowText"
                        : "effect processor: logs the titles of its message thread's windows with GetWindowText and InternalGetWindowText",
           "[probe]")
{
    // M28 (PLAN T1.13 step 7): can FL's main window title be read with GetWindowText? That sends
    // WM_GETTEXT to the window's procedure, which may answer with a text other than the one Windows
    // stores, which the writer's snapshots read with InternalGetWindowText. The probe reads both on
    // its message thread, FL's main thread in FL (M1), as the Deck would. Here: one window that
    // keeps its stored title, one that answers WM_GETTEXT itself.
    const juce::ScopedJuceInitialiser_GUI juceRuntime;
    const auto dir = freshDirectory (isInstrument ? "windows-instrument" : "windows-effect");
    const TestWindows windows;
    REQUIRE (windows.shown());

    {
        std::unique_ptr<juce::AudioProcessor> p (createPluginFilter());
        p->setRateAndBufferSizeDetails (rate, blockSize);
        p->prepareToPlay (rate, blockSize);   // the instance is used, so its log opens

        // The log file appears once the writer has opened it; after a few rounds of JUCE's timers
        // the probe's own timer has looked at the windows with the log open.
        REQUIRE (runMessageLoopUntil ([&] { return ! filesWithExtension (dir, ".jsonl").empty(); }));
        TickCounter ticks;
        ticks.startTimer (50);
        REQUIRE (runMessageLoopUntil ([&] { return ticks.count >= 4; }));
        ticks.stopTimer();

        p->releaseResources();
    }

    const auto logs = filesWithExtension (dir, ".jsonl");
    REQUIRE (logs.size() == 1);
    const auto lines = readLines (logs[0]);

    // One line: the list is logged again only when it changes.
    REQUIRE (countLines (lines, "\"e\":\"msgWindows\"") == 1);
    REQUIRE (countLinesWithAll (lines, {
                 "\"e\":\"msgWindows\"", "\"msg\":1",
                 "\"cls\":\"SpoolProbeTestStored\",\"get\":\"Plain title\",\"internal\":\"Plain title\",\"same\":1}",
                 "\"cls\":\"SpoolProbeTestAnswering\",\"get\":\"Answered title\",\"internal\":\"Stored title\",\"same\":0}" }) == 1);
}

TEST_CASE (isInstrument ? "instrument processor: an instance that is only constructed logs no window titles and writes no file"
                        : "effect processor: an instance that is only constructed logs no window titles and writes no file",
           "[probe]")
{
    // DESIGN 11.4 rule 8: scanners create plugins only to read them, and such an instance writes no
    // log (FL's "Verify plugins" scan would otherwise leave one per scan). The probe's 20 Hz timer
    // runs from the constructor, and the message thread's windows are there to list (M28), but a
    // msgWindows line would open the log: the timer logs them only once the log is open.
    const juce::ScopedJuceInitialiser_GUI juceRuntime;
    const auto dir = freshDirectory (isInstrument ? "constructed-instrument" : "constructed-effect");
    const TestWindows windows;
    REQUIRE (windows.shown());

    {
        std::unique_ptr<juce::AudioProcessor> p (createPluginFilter());

        // Several rounds of JUCE's timers, the probe's own 20 Hz one among them, with no prepare.
        TickCounter ticks;
        ticks.startTimer (50);
        REQUIRE (runMessageLoopUntil ([&] { return ticks.count >= 6; }));
        ticks.stopTimer();
    } // destroyed: the writer's last drain, then its thread is joined

    REQUIRE (filesWithExtension (dir, ".jsonl").empty());
}
