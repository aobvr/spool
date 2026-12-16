// The Deck window v2 (PLAN T3.07; DESIGN 8.7, 8.8; docs/design/deck-style.md), label "deck":
//   - the look: the embedded faces (Inter, Instrument Sans) are used, the changing numbers have tabular figures;
//   - the MS3 controls drive the processor: the gesture buttons, hold to hear live, Re-prime, the lookahead, the
//     loop control, the trim, "reopen in TAPE" and PRINT ON EXPORT;
//   - the window opens and closes many times, from every tab, with the audio running, and leaves nothing behind;
//   - a real loop: the Deck in TAPE at a faster speed on a looping transport reaches LOOP, and the window says so in
//     its footer and on Live; it is drawn offscreen as it stands then, to <build>/snapshots/tabs-5*.png.
// The snapshots of every state 8.7 and 8.8 name, each on the tab where it shows and checked as it is drawn, are in
// tab_layout_test.cpp.
// The settings file is the test's own (SPOOL_TEST_SETTINGS, development builds), so nothing of the user's is read or
// written.

#include "DeckStyle.h"
#include "DeckViewModel.h"
#include "Editor.h"
#include "Processor.h"
#include "deck_test_support.h"

#include "common/Style.h"

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <cmath>
#include <functional>
#include <memory>
#include <thread>

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter();

using namespace spool;
using namespace spool::deck;

namespace
{
    constexpr double kRate = 48000.0;
    constexpr int kBlock = 512;

    bool waitFor(const std::function<bool()>& condition, int timeoutMs)
    {
        const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
        while (std::chrono::steady_clock::now() < until)
        {
            if (condition())
                return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        return condition();
    }

    // The test's own settings file, the print format already answered.
    class OwnSettings
    {
    public:
        OwnSettings()
            : dir(test::deck::freshDirectory("editor-v2-settings"))
        {
            REQUIRE(dir.getChildFile("settings.json").replaceWithText(R"({"printFormat":"int24","printOvers":"trim"})"));
            spool::test::deck::setTestEnvironment("SPOOL_TEST_SETTINGS", dir.getChildFile("settings.json").getFullPathName());
            if (juce::SystemStats::getEnvironmentVariable("SPOOL_LOG_DIR", {}).isEmpty())
                spool::test::deck::setTestEnvironment("SPOOL_LOG_DIR", juce::File(SPOOL_DECK_TEST_DIR).getChildFile("logs").getFullPathName());
        }
        ~OwnSettings() { spool::test::deck::setTestEnvironment("SPOOL_TEST_SETTINGS", {}); }
        OwnSettings(const OwnSettings&) = delete;
        OwnSettings& operator=(const OwnSettings&) = delete;
        const juce::File dir;
    };

    // The host's transport, read by the audio thread; it can loop a span with loop points, as FL does (M4).
    class LoopingHead final : public juce::AudioPlayHead
    {
    public:
        std::atomic<double> bpm{140.0};
        std::atomic<bool> playing{true};
        std::atomic<double> ppq{0.0};
        std::atomic<bool> looping{false};
        double loopStart = 0.0;
        double loopEnd = 4.0;

        juce::Optional<PositionInfo> getPosition() const override
        {
            PositionInfo info;
            info.setIsPlaying(playing.load());
            info.setBpm(bpm.load());
            info.setPpqPosition(ppq.load());
            info.setTimeSignature(TimeSignature{4, 4});
            if (looping.load())
            {
                info.setIsLooping(true);
                info.setLoopPoints(LoopPoints{loopStart, loopEnd});
            }
            return info;
        }
    };

    // The host's audio thread at real-time pace. The input is a function of the song position, so a looped span
    // repeats exactly, as a loop of FL's does; whole-block wraps, as FL's (M4).
    class AudioThread
    {
    public:
        AudioThread(juce::AudioProcessor& p, LoopingHead& h)
            : processor(p),
              head(h)
        {
            thread = std::thread([this] { run(); });
        }

        ~AudioThread()
        {
            stop.store(true);
            thread.join();
        }

    private:
        void run()
        {
            juce::AudioBuffer<float> buffer(2, kBlock);
            juce::MidiBuffer midi;
            const auto start = std::chrono::steady_clock::now();
            const auto blockTime = std::chrono::duration<double>(kBlock / kRate);
            for (std::int64_t n = 0; !stop.load(); ++n)
            {
                const double bpm = head.bpm.load();
                const double ppq = head.ppq.load();
                const double samplesPerBeat = 60.0 * kRate / bpm;
                for (int i = 0; i < kBlock; ++i)
                {
                    // Position in samples within the song: a chord with a beat on every quarter note.
                    const double at = ppq * samplesPerBeat + i;
                    const double t = at / kRate;
                    const double beatPhase = std::fmod(at, samplesPerBeat) / samplesPerBeat;
                    const double env = std::exp(-8.0 * beatPhase);
                    const float v = static_cast<float>(0.2 * std::sin(2.0 * 3.141592653589793 * 220.0 * t)
                                                       + 0.1 * std::sin(2.0 * 3.141592653589793 * 330.0 * t) + 0.15 * env
                                                           * std::sin(2.0 * 3.141592653589793 * 60.0 * t));
                    buffer.setSample(0, i, v);
                    buffer.setSample(1, i, v);
                }
                {
                    const juce::ScopedLock lock(processor.getCallbackLock());
                    processor.processBlock(buffer, midi);
                }
                if (head.playing.load())
                {
                    double next = ppq + kBlock / samplesPerBeat;
                    if (head.looping.load() && next >= head.loopEnd)
                        next = head.loopStart + (next - head.loopEnd);
                    head.ppq.store(next);
                }
                std::this_thread::sleep_until(start + std::chrono::duration_cast<std::chrono::steady_clock::duration>(blockTime * (n + 1)));
            }
        }

        juce::AudioProcessor& processor;
        LoopingHead& head;
        std::atomic<bool> stop{false};
        std::thread thread;
    };

    struct EditorCloser
    {
        Processor* processor = nullptr;

        void operator()(Editor* editor) const
        {
            if (editor == nullptr)
                return;
            processor->editorBeingDeleted(editor);
            delete editor;
        }
    };

    using EditorPtr = std::unique_ptr<Editor, EditorCloser>;

    struct Deck
    {
        std::unique_ptr<juce::AudioProcessor> owner;
        Processor* processor = nullptr;

        Deck()
        {
            owner.reset(createPluginFilter());
            processor = dynamic_cast<Processor*>(owner.get());
            REQUIRE(processor != nullptr);
        }

        void prepare(juce::AudioPlayHead& head)
        {
            processor->setPlayHead(&head);
            processor->setRateAndBufferSizeDetails(kRate, kBlock);
            processor->prepareToPlay(kRate, kBlock);
        }

        EditorPtr openEditor()
        {
            auto* editor = dynamic_cast<Editor*>(processor->createEditorAndMakeActive());
            REQUIRE(editor != nullptr);
            return EditorPtr(editor, EditorCloser{processor});
        }
    };

    juce::File snapshotFolder()
    {
        const juce::File folder(SPOOL_DECK_SNAPSHOT_DIR);
        folder.createDirectory();
        return folder;
    }

    // The window with a tab chosen, as it stands, drawn offscreen with JUCE's software renderer at 100 % and 150 %:
    // <build>/snapshots/tabs-<name>-<tab>-<scale>.png.
    void snapshots(Editor& editor, Tab tab, const juce::String& name)
    {
        static const char* const tabNames[] = {"speed", "live", "print", "settings"};
        editor.selectTab(tab);
        for (const int percent : {100, 150})
        {
            const juce::Image image = editor.createComponentSnapshot(editor.getLocalBounds(), true, static_cast<float>(percent) / 100.0f,
                                                                     juce::SoftwareImageType{});
            CHECK(image.getWidth() == Editor::kWidth * percent / 100);
            CHECK(image.getHeight() == Editor::kHeight * percent / 100);
            const juce::File file = snapshotFolder().getChildFile("tabs-" + name + "-" + tabNames[static_cast<int>(tab)] + "-"
                                                                  + juce::String(percent) + ".png");
            file.deleteFile();
            {
                juce::FileOutputStream out(file);
                REQUIRE(out.openedOk());
                juce::PNGImageFormat png;
                REQUIRE(png.writeImageToStream(image, out));
            }
            CHECK(file.getSize() > 10000);
        }
    }
}

TEST_CASE("editor v2: the style's faces are embedded and the changing numbers keep their width", "[deck][editor][window-v2]")
{
    const juce::ScopedJuceInitialiser_GUI juce;
    REQUIRE(style::fontsEmbedded());
    const common::ui::StyleUse use(style::fontFiles());
    REQUIRE(common::ui::embeddedFaces());

    // The faces are the files', not Segoe UI.
    CHECK(common::ui::styleFont(common::ui::Face::Medium, 14.0f).getTypefacePtr()->getName().startsWith("Inter"));
    CHECK(common::ui::styleFont(common::ui::Face::Display, 14.0f).getTypefacePtr()->getName().startsWith("Instrument Sans"));

    // deck-style.md: BEHIND, the peaks and the lag must not jitter.
    for (const juce::Font& f : {common::ui::valueFont(14.0f), common::ui::displayFont(16.0f)})
    {
        INFO(f.getTypefacePtr()->getName().toStdString());
        const float ones = juce::GlyphArrangement::getStringWidth(f, "1111.11");
        const float zeros = juce::GlyphArrangement::getStringWidth(f, "0000.00");
        const float eights = juce::GlyphArrangement::getStringWidth(f, "8888.88");
        CHECK(std::abs(ones - zeros) < 0.01f);
        CHECK(std::abs(eights - zeros) < 0.01f);
    }

    // The licences travel with the fonts (SIL OFL 1.1).
    CHECK(style::fontLicences().contains("SIL OPEN FONT LICENSE"));
    CHECK(style::fontLicences().contains("Inter"));
    CHECK(style::fontLicences().contains("Instrument Sans"));
}

TEST_CASE("editor v2: the MS3 controls drive the processor", "[deck][editor][window-v2]")
{
    const juce::ScopedJuceInitialiser_GUI juce;
    const OwnSettings settings;
    Deck deck;
    LoopingHead head;
    deck.prepare(head);
    auto editor = deck.openEditor();
    std::unique_ptr<AudioThread> audio = std::make_unique<AudioThread>(*deck.processor, head);
    editor->applyEdit(view::typeRing(editor->inputs(), "10"));
    editor->pressMode(DeckMode::Tape);
    REQUIRE(waitFor([&] { return deck.processor->status().block.ringReady == 1 && deck.processor->status().block.tapeEngaged == 1; }, 15000));
    editor->refresh();
    REQUIRE(editor->currentView().gesturesEnabled);

    // STOP is a switch: the button turns the parameter on, and off again.
    editor->stopButton().onClick();
    CHECK(deck.processor->gestureSwitch(Processor::GestureButton::Stop));
    REQUIRE(waitFor([&] { return deck.processor->status().block.gestureStops == 1; }, 5000));
    editor->refresh();
    CHECK(editor->currentView().stopOn);
    editor->stopButton().onClick();
    CHECK_FALSE(deck.processor->gestureSwitch(Processor::GestureButton::Stop));
    REQUIRE(waitFor([&] { return deck.processor->status().block.gestureStarts == 1; }, 5000));

    // DIP is a press.
    REQUIRE(waitFor([&] { return deck.processor->status().block.gesture == 0; }, 5000));
    editor->dipButton().onClick();
    CHECK_FALSE(deck.processor->gestureSwitch(Processor::GestureButton::Dip));
    REQUIRE(waitFor([&] { return deck.processor->status().block.dips == 1; }, 5000));

    // BEND is held, and comes back.
    editor->bendButton().press(1);
    CHECK(deck.processor->settings().bend == 1.0);
    REQUIRE(waitFor([&] { return deck.processor->status().block.bendFactor > 1.03; }, 5000));
    editor->bendButton().release();
    CHECK(deck.processor->settings().bend == 0.0);

    // Hold to hear live.
    editor->holdHearLive(true);
    REQUIRE(waitFor([&] { return deck.processor->status().block.hearLive == 1; }, 5000));
    editor->holdHearLive(false);
    REQUIRE(waitFor([&] { return deck.processor->status().block.hearLive == 0; }, 5000));
    // The button itself: held down, it is lit silver and the live signal plays; let go, TAPE again.
    editor->hearLiveButton().setState(juce::Button::buttonDown);
    CHECK(editor->hearLiveButton().getToggleState());
    REQUIRE(waitFor([&] { return deck.processor->status().block.hearLive == 1; }, 5000));
    editor->hearLiveButton().setState(juce::Button::buttonNormal);
    CHECK_FALSE(editor->hearLiveButton().getToggleState());
    REQUIRE(waitFor([&] { return deck.processor->status().block.hearLive == 0; }, 5000));

    // Re-prime.
    const auto reprimes = deck.processor->status().block.reprimes;
    editor->reprimeButton().onClick();
    REQUIRE(waitFor([&] { return deck.processor->status().block.reprimes == reprimes + 1; }, 5000));

    // The lookahead, its report switch, the loop control, the trim and "reopen in TAPE" are stored settings.
    editor->applyEdit(view::typeLookahead(editor->inputs(), "0.25"));
    editor->applyEdit(view::setReportLookahead(editor->inputs(), true));
    editor->applyEdit(view::typeLoopBars(editor->inputs(), "2"));
    editor->applyEdit(view::chooseTrim(editor->inputs(), -1.0));
    editor->applyEdit(view::setRestoreTape(editor->inputs(), true));
    const DeckSettings s = deck.processor->settings();
    CHECK(s.lookaheadSec == 0.25);
    CHECK(s.reportLookahead);
    CHECK(s.loopSlip == DeckSettings::LoopSlip::Typed);
    CHECK(s.loopBars == 2);
    CHECK(s.monitorTrimDb == -1.0);
    CHECK(s.restoreTape);
    REQUIRE(waitFor([&] { return deck.processor->status().block.loopBeats == 8.0; }, 5000));

    // The window's own pills, clicked: "reopen in TAPE" turns restoreTape off, then on again, and each trim pill
    // chooses its own step.
    editor->restoreTapeButton().onClick();
    CHECK_FALSE(deck.processor->settings().restoreTape);
    CHECK_FALSE(editor->restoreTapeButton().getToggleState());
    editor->restoreTapeButton().onClick();
    CHECK(deck.processor->settings().restoreTape);
    CHECK(editor->restoreTapeButton().getToggleState());
    REQUIRE(editor->trimButtons().getNumChildComponents() == 4);
    for (const int i : {3, 0, 2, 1})
    {
        INFO("trim pill " << i);
        auto* pill = dynamic_cast<juce::Button*>(editor->trimButtons().getChildComponent(i));
        REQUIRE(pill != nullptr);
        pill->onClick();
        CHECK(deck.processor->settings().monitorTrimDb == view::kTrimSteps[static_cast<std::size_t>(i)]);
        CHECK(editor->trimButtons().selected() == i);
    }

#if SPOOL_TEST_FEATURES
    // PRINT ON EXPORT: the format was answered (the test's own settings file, development builds), so it arms at once.
    editor->printPanel().armButton().onClick();
    CHECK(deck.processor->effectivePrintArmed());
    editor->refresh();
    CHECK(editor->printPanel().armButton().getToggleState());
    editor->printPanel().armButton().onClick();
    CHECK_FALSE(deck.processor->effectivePrintArmed());
#endif

    audio.reset();
}

TEST_CASE("editor v2: opened and closed many times with the audio running it leaves nothing behind", "[deck][editor][window-v2]")
{
    const juce::ScopedJuceInitialiser_GUI juce;
    const OwnSettings settings;
    Deck deck;
    LoopingHead head;
    deck.prepare(head);
    std::unique_ptr<AudioThread> audio = std::make_unique<AudioThread>(*deck.processor, head);
    // TAPE playing, so the gesture buttons are live (a held bend must be let go when the window closes).
    {
        auto editor = deck.openEditor();
        editor->applyEdit(view::typeRing(editor->inputs(), "10"));
        editor->pressMode(DeckMode::Tape);
    }
    REQUIRE(waitFor([&] { return deck.processor->status().block.ringReady == 1 && deck.processor->status().block.tapeEngaged == 1; }, 15000));
    int closedOn[4] = {0, 0, 0, 0};
    int closedHolding[4] = {0, 0, 0, 0};
    for (int round = 0; round < 25; ++round)
    {
        // A window opens on the tab the last one was closed on; each round closes on the next tab.
        const Tab tab = static_cast<Tab>(round % 4);
        {
            auto editor = deck.openEditor();
            CHECK(Editor::liveEditors() == 1);
            CHECK(common::ui::embeddedFaces());
            if (round > 0)
                CHECK(editor->currentTab() == static_cast<Tab>((round - 1) % 4));
            editor->selectTab(tab);
            CHECK(editor->currentTab() == tab);
            editor->refresh();
            if (round % 5 == 0)
            {
                editor->holdHearLive(true);
                editor->bendButton().press(-1);  // still held when the window closes
                CHECK(deck.processor->settings().bend == -1.0);
                ++closedHolding[round % 4];
            }
            ++closedOn[round % 4];
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        CHECK(Editor::liveEditors() == 0);
        // The faces and the grain go with the last window.
        CHECK_FALSE(common::ui::embeddedFaces());
        // A held button lets go with the window.
        CHECK(deck.processor->settings().bend == 0.0);
    }
    REQUIRE(waitFor([&] { return deck.processor->status().block.hearLive == 0; }, 5000));
    CHECK(deck.processor->getActiveEditor() == nullptr);
    // Every tab was the one showing when a window closed, with a button held at least once.
    for (int i = 0; i < 4; ++i)
    {
        INFO("tab " << i);
        CHECK(closedOn[i] >= 6);
        CHECK(closedHolding[i] >= 1);
    }
    audio.reset();
}

TEST_CASE("editor v2: a real loop at a faster speed reaches LOOP and the window says so", "[deck][editor][snapshot][window-v2]")
{
    // MS3 checklist 1 in process: one bar looped at 140, RESULT 150 in TAPE. FL's loop points come from the first block;
    // the first wrap and the audio confirm the loop, then slip splices it (6.6.4).
    const juce::ScopedJuceInitialiser_GUI juce;
    const OwnSettings settings;
    Deck deck;
    LoopingHead head;
    head.looping = true;
    head.loopStart = 0.0;
    head.loopEnd = 4.0;
    head.playing = false;
    deck.prepare(head);
    auto editor = deck.openEditor();
    std::unique_ptr<AudioThread> audio = std::make_unique<AudioThread>(*deck.processor, head);
    editor->applyEdit(view::typeRing(editor->inputs(), "10"));
    editor->applyEdit(view::typeResult(editor->inputs(), "150"));
    editor->pressMode(DeckMode::Tape);
    REQUIRE(waitFor([&] { return deck.processor->status().block.ringReady == 1; }, 15000));
    head.playing = true;

    // The first play: PRIMING while the loop is not yet usable.
    REQUIRE(waitFor([&] { return deck.processor->status().block.engineState == static_cast<int>(EngineState::Priming); }, 5000));
    editor->refresh();
    CHECK(editor->currentView().state.starts_with("1.00x (PRIMING"));
    CHECK(editor->currentView().badge == "1.00x (PRIMING)");
    CHECK(editor->footer().badgeLabel().getText() == "1.00x (PRIMING)");
    snapshots(*editor, Tab::Live, "50-live-priming");

    // Then LOOP: true varispeed with the audio's age and the bar being heard.
    REQUIRE(waitFor([&] { return deck.processor->status().block.engineState == static_cast<int>(EngineState::Loop)
                                 && deck.processor->status().block.splices >= 1; },
                    20000));
    // The first splice comes from the wall, and the rate then rises to 150/140 over 50 ms: true varispeed from there
    // on, and the badge says so (MS3 checklist 1).
    REQUIRE(waitFor([&] {
        const auto block = deck.processor->status().block;
        return block.engineState == static_cast<int>(EngineState::Loop) && std::abs(block.playedRate - 150.0 / 140.0) < 1e-4;
    }, 5000));
    editor->refresh();
    const view::View v = editor->currentView();
    INFO(v.state);
    CHECK(v.badge == "TRUE VARISPEED");
    CHECK(v.state.starts_with("LOOP 1 bar - audio "));
    CHECK(v.loopText == "one loop = 1.71 s");
    CHECK(v.hearing.starts_with("hearing bar "));
    CHECK(v.shadeFrom >= v.shadeTo);
    // The footer says it on every tab: the badge, and the state beside it, whole.
    CHECK(editor->footer().badgeLabel().getText() == "TRUE VARISPEED");
    CHECK(editor->stateLabel().getText() == juce::String(v.state));
    CHECK(editor->footer().detailShowsWhole());
    snapshots(*editor, Tab::Live, "51-live-loop");
    CHECK(editor->corridorMeter().isVisible());
    snapshots(*editor, Tab::Speed, "51-live-loop");
    CHECK_FALSE(editor->corridorMeter().isVisible());
    audio.reset();
}
