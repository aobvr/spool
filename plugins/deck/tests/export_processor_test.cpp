// The Deck processor's export print wiring (T3.05; DESIGN 6.8.3, 6.8.5), in process:
//   - an armed MASTER-role render found at once captures the Deck's input from its first block at the start's speed,
//     while FL's file stays the delayed input; the head comes from the input presentation latency (source 1) only when
//     it is fresh, the output's value is ignored; a speed move is noted on the tile;
//   - the project field takes the name in FL's main window title at a file print and at a render's offline prepare,
//     never during a project load (construction, a state restore, the first prepare), and never over a typed name.
// The processor is driven on this thread, the message thread, so a playing block is a render found by detector 2
// (process() on the message thread). SPOOL_TEST_SETTINGS points the Print service at a settings file of the test's own.

#include "Processor.h"
#include "deck_test_support.h"

#include "spool_core/Units.h"

#include <catch2/catch_test_macros.hpp>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include <chrono>
#include <cmath>
#include <functional>
#include <memory>
#include <thread>

using namespace spool::deck;
using namespace spool::test::deck;
namespace units = spool::units;

namespace
{
    constexpr double kFs = 48000.0;
    constexpr int kBlock = 480;
    const double kUp = units::centsFromRatio(15.0 / 14.0);

    class Head final : public juce::AudioPlayHead
    {
    public:
        bool playing = false;
        double ppq = 0.0;

        juce::Optional<PositionInfo> getPosition() const override
        {
            PositionInfo info;
            info.setIsPlaying(playing);
            info.setPpqPosition(ppq);
            info.setBpm(140.0);
            return info;
        }
    };

    // SPOOL_TEST_SETTINGS for one test, put back after it.
    class TestSettings
    {
    public:
        explicit TestSettings(const juce::File& dir) : file(dir.getChildFile("settings.json"))
        {
            REQUIRE(file.replaceWithText(R"({"printFormat":"float32"})"));
            spool::test::deck::setTestEnvironment("SPOOL_TEST_SETTINGS", file.getFullPathName());
        }

        ~TestSettings()
        {
            spool::test::deck::setTestEnvironment("SPOOL_TEST_SETTINGS", {});
        }

        TestSettings(const TestSettings&) = delete;
        TestSettings& operator=(const TestSettings&) = delete;

        const juce::File file;
    };

#if defined(_WIN32)
    class FlMainWindow
    {
    public:
        explicit FlMainWindow(const wchar_t* title)
        {
            WNDCLASSW c{};
            c.lpfnWndProc = DefWindowProcW;
            c.hInstance = GetModuleHandleW(nullptr);
            c.lpszClassName = L"TFruityLoopsMainForm";
            RegisterClassW(&c);
            window = CreateWindowExW(0, L"TFruityLoopsMainForm", title, WS_OVERLAPPEDWINDOW, 0, 0, 100, 100, nullptr, nullptr,
                                     GetModuleHandleW(nullptr), nullptr);
        }

        ~FlMainWindow()
        {
            if (window != nullptr)
                DestroyWindow(window);
        }

        FlMainWindow(const FlMainWindow&) = delete;
        FlMainWindow& operator=(const FlMainWindow&) = delete;

        void setTitle(const wchar_t* title) { SetWindowTextW(window, title); }

        HWND window = nullptr;
    };
#endif

    bool apply(Processor& p, const juce::String& json)
    {
        return p.applySettings(juce::JSON::parse(json));
    }

    // One block of `input` from `first`, through the processor; returns the block's output.
    Channels block(Processor& p, Head& head, const Channels& input, std::int64_t first)
    {
        juce::AudioBuffer<float> buffer(2, kBlock);
        for (int c = 0; c < 2; ++c)
            for (int n = 0; n < kBlock; ++n)
                buffer.setSample(c, n, input[static_cast<std::size_t>(c)][static_cast<std::size_t>(first + n)]);
        juce::MidiBuffer midi;
        {
            const juce::ScopedLock lock(p.getCallbackLock());
            p.processBlock(buffer, midi);
        }
        if (head.playing)
            head.ppq += kBlock * 140.0 / 60.0 / kFs;
        Channels out(2, std::vector<float>(kBlock));
        for (int c = 0; c < 2; ++c)
            for (int n = 0; n < kBlock; ++n)
                out[static_cast<std::size_t>(c)][static_cast<std::size_t>(n)] = buffer.getSample(c, n);
        return out;
    }

    bool waitFor(const std::function<bool()>& condition, int timeoutMs)
    {
        const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
        while (std::chrono::steady_clock::now() < until)
        {
            if (condition())
                return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        return condition();
    }

    Channels from(const Channels& input, std::int64_t first, std::int64_t count)
    {
        Channels out;
        for (const auto& c : input)
            out.emplace_back(c.begin() + first, c.begin() + first + count);
        return out;
    }
}

TEST_CASE("Deck export print: an armed MASTER render found at once prints the input at the start's speed", "[deck][export]")
{
    const juce::ScopedJuceInitialiser_GUI juceRuntime;
    const juce::File dir = freshDirectory("export-processor");
    const TestSettings settings(dir);
    const juce::File prints = dir.getChildFile("prints");
    LogFolder logs("export-processor-logs");

    Head head;
    auto p = std::make_unique<Processor>();
    p->setPlayHead(&head);
    REQUIRE(apply(*p, R"({"printArmed":true,"projectName":"proc test","printFolder":")" + prints.getFullPathName().replace("\\", "\\\\") + R"("})"));
    p->prepareToPlay(kFs, kBlock);
    p->setSpeedCents(kUp);
    CHECK(p->status().printArmed == 1);

    const std::int64_t blocks = 25 * 100;  // 25 s of 480-frame blocks
    const Channels input = {noise(static_cast<std::size_t>(blocks * kBlock), 0.5, 601), noise(static_cast<std::size_t>(blocks * kBlock), 0.5, 602)};

    SECTION("source 1 when fresh; the output's value is ignored")
    {
        // FL gives the input value (the frames before the song) and the output value (the device's latency, M7); the
        // output's comes last here, and is not taken.
        p->notePresentationLatency(true, 0, 4800);
        p->notePresentationLatency(false, 0, 3291);
        p->notePresentationLatency(true, 1, 777);  // not the main input
        head.playing = true;
        Channels output(2);
        for (std::int64_t b = 0; b < blocks; ++b)
        {
            if (b == 1500)
                p->setSpeedCents(300.0);  // moved at 15 s: the print stays at the start's speed
            const Channels out = block(*p, head, input, b * kBlock);
            for (int c = 0; c < 2; ++c)
                output[static_cast<std::size_t>(c)].insert(output[static_cast<std::size_t>(c)].end(), out[static_cast<std::size_t>(c)].begin(),
                                                           out[static_cast<std::size_t>(c)].end());
        }
        CHECK(p->status().block.lastRenderDetector == static_cast<int>(RenderDetector::MessageThread));
        // FL's file: the delayed input, the speed ignored (6.8.4).
        bool delayed = true;
        for (std::size_t n = 66; n < output[0].size() && delayed; ++n)
            delayed = output[0][n] == input[0][n - 66] && output[1][n] == input[1][n - 66];
        CHECK(delayed);
        // The transport stops: the render ends, and the print is written.
        head.playing = false;
        block(*p, head, input, 0);
        REQUIRE(waitFor([&p] { return p->status().exportStatus == static_cast<int>(ExportPrintStatus::Done); }, 60000));
        const auto e = p->printService().exportResult();
        CHECK(e.head == PrintService::HeadSource::PresentationLatency);
        CHECK(e.headFrames == 4800);
        CHECK(e.cents == kUp);
        CHECK(e.notes.contains("speed moved during the export at bar 9; this print is at +119.44 c"));
        CHECK(e.file.getParentDirectory() == prints.getChildFile("proc test"));
        const auto wav = readWav(e.file);
        const Channels expected = resample(from(input, 4800, blocks * kBlock - 4800), 15.0 / 14.0);
        REQUIRE(wav.audio.frames() == expected[0].size());
        std::size_t mismatches = 0;
        for (std::size_t c = 0; c < 2; ++c)
            for (std::size_t n = 0; n < expected[c].size(); ++n)
                mismatches += wav.audio.channels[c][n] != static_cast<double>(expected[c][n]) ? 1u : 0u;
        CHECK(mismatches == 0);
        CHECK((p->status().notes & kNoteSpeedNotRendered) != 0);
    }

    SECTION("a stale value is not taken: the head comes from the PPQ")
    {
        p->notePresentationLatency(true, 0, 4800);
        std::this_thread::sleep_for(std::chrono::milliseconds(static_cast<int>(Processor::kPresentationLatencyFreshSeconds * 1000) + 300));
        head.playing = true;
        for (std::int64_t b = 0; b < 1200; ++b)
            block(*p, head, input, b * kBlock);
        head.playing = false;
        block(*p, head, input, 0);
        REQUIRE(waitFor([&p] { return p->status().exportStatus == static_cast<int>(ExportPrintStatus::Done); }, 60000));
        CHECK(p->status().exportHead == static_cast<int>(ExportHeadSource::Ppq));
        CHECK(p->status().exportHeadFrames == 0);
    }

    SECTION("a reopened THRU save keeps its arming suspended: no capture until armed again (11.2)")
    {
        juce::MemoryBlock state;
        p->getStateInformation(state);  // saved in THRU, armed
        p->setStateInformation(state.getData(), static_cast<int>(state.getSize()));
        CHECK(p->settings().printArmed);
        CHECK(p->status().printArmed == 0);
        head.playing = true;
        for (std::int64_t b = 0; b < 1200; ++b)
            block(*p, head, input, b * kBlock);
        head.playing = false;
        block(*p, head, input, 0);
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        CHECK(p->status().exportStatus == static_cast<int>(ExportPrintStatus::None));
        CHECK_FALSE(prints.exists());
    }

    SECTION("disarmed: no capture")
    {
        REQUIRE(apply(*p, R"({"printArmed":false})"));
        head.playing = true;
        for (std::int64_t b = 0; b < 1200; ++b)
            block(*p, head, input, b * kBlock);
        head.playing = false;
        block(*p, head, input, 0);
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        CHECK(p->status().exportStatus == static_cast<int>(ExportPrintStatus::None));
        CHECK_FALSE(prints.exists());
    }
    p.reset();
}

TEST_CASE("Deck export print: the project field takes FL's title, never during a load and never over a typed name", "[deck][export]")
{
#if !defined(_WIN32)
    SKIP("FL's main window title is read on Windows only so far: on macOS the project field is never prefilled");
#else
    const juce::ScopedJuceInitialiser_GUI juceRuntime;
    const juce::File dir = freshDirectory("export-title");
    const TestSettings settings(dir);
    LogFolder logs("export-title-logs");
    FlMainWindow fl(L"my beat.flp - FL Studio 2026");
    REQUIRE(fl.window != nullptr);

    auto p = std::make_unique<Processor>();
    // Construction and the first prepare are a project load: the title may still name the previous project (M28).
    CHECK_FALSE(p->prefillProjectName());
    p->prepareToPlay(kFs, kBlock);
    CHECK_FALSE(p->prefillProjectName());
    CHECK(p->settings().projectName.isEmpty());

    std::this_thread::sleep_for(std::chrono::milliseconds(static_cast<int>(Processor::kTitleSettleSeconds * 1000) + 100));
    // At a file print.
    CHECK(p->makePrintRequest().project == "my beat");
    CHECK(p->settings().projectName == "my beat");
    // Filled once: a later title does not replace it.
    fl.setTitle(L"other.flp - FL Studio 2026");
    CHECK(p->makePrintRequest().project == "my beat");

    // A state restore is part of a load; the restored (empty) field is filled only after it settles, at a render's
    // offline prepare.
    juce::MemoryBlock state;
    REQUIRE(apply(*p, R"({"projectName":""})"));
    p->getStateInformation(state);
    p->setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    p->releaseResources();
    p->setNonRealtime(true);
    p->prepareToPlay(kFs, kBlock);
    CHECK(p->settings().projectName.isEmpty());
    p->releaseResources();
    std::this_thread::sleep_for(std::chrono::milliseconds(static_cast<int>(Processor::kTitleSettleSeconds * 1000) + 100));
    p->prepareToPlay(kFs, kBlock);  // the render's offline prepare
    CHECK(p->settings().projectName == "other");
    p->releaseResources();
    p->setNonRealtime(false);

    // No name in the title: "FL Studio 2026" (never saved), "Rendering: 1/4" (a command-line render).
    REQUIRE(apply(*p, R"({"projectName":""})"));
    fl.setTitle(L"FL Studio 2026");
    CHECK_FALSE(p->prefillProjectName());
    fl.setTitle(L"Rendering: 1/4");
    CHECK(p->makePrintRequest().project.isEmpty());

    // A typed name is never replaced.
    REQUIRE(apply(*p, R"({"projectName":"typed"})"));
    fl.setTitle(L"my beat.flp - FL Studio 2026");
    CHECK_FALSE(p->prefillProjectName());
    CHECK(p->makePrintRequest().project == "typed");
    p.reset();
#endif
}
