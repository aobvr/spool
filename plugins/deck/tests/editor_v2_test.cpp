// The Deck window v2 (PLAN T3.07; DESIGN 8.7, 8.8; docs/design/deck-style.md), label "deck":
//   - the look: the embedded faces (Inter, Instrument Sans) are used, the changing numbers have tabular figures;
//   - offscreen snapshots of every state 8.7 and 8.8 name, in the new style, at 100 % and 150 %, written to
//     <build>/snapshots/v2-*.png for a look without FL (the screenshot in FL is taken at the FL session);
//   - every part lies inside the window, and the status line shows its text whole in the busiest states;
//   - the MS3 controls drive the processor: the gesture buttons, hold to hear live, Re-prime, the lookahead, the
//     loop control, the trim, "reopen in TAPE" and PRINT ON EXPORT;
//   - the window opens and closes many times, with the audio running, and leaves nothing behind;
//   - a real loop: the Deck in TAPE at a faster speed on a looping transport reaches LOOP, and the window says so.
// The settings file is the test's own (SPOOL_TEST_SETTINGS, development builds), so nothing of the user's is read or
// written.

#include "DeckStyle.h"
#include "DeckViewModel.h"
#include "Editor.h"
#include "Processor.h"
#include "deck_test_support.h"

#include "common/Notifications.h"
#include "common/Style.h"

#include "spool_core/GesturePlan.h"
#include "spool_core/LoopTracker.h"
#include "spool_core/Units.h"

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

    double cents(double ratio)
    {
        return 1200.0 * std::log2(ratio);
    }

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
            _wputenv_s(L"SPOOL_TEST_SETTINGS", dir.getChildFile("settings.json").getFullPathName().toWideCharPointer());
            if (juce::SystemStats::getEnvironmentVariable("SPOOL_LOG_DIR", {}).isEmpty())
                _wputenv_s(L"SPOOL_LOG_DIR", juce::File(SPOOL_DECK_TEST_DIR).getChildFile("logs").getFullPathName().toWideCharPointer());
        }
        ~OwnSettings() { _wputenv_s(L"SPOOL_TEST_SETTINGS", L""); }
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

    // The window drawn offscreen with JUCE's software renderer, at 100 % and 150 %.
    void snapshots(Editor& editor, const juce::String& name)
    {
        for (const float scale : {1.0f, 1.5f})
        {
            const juce::Image image = editor.createComponentSnapshot(editor.getLocalBounds(), true, scale, juce::SoftwareImageType{});
            CHECK(image.getWidth() == juce::roundToInt(Editor::kWidth * scale));
            const juce::File file = snapshotFolder().getChildFile("v2-" + name + (scale == 1.0f ? "-100" : "-150") + ".png");
            file.deleteFile();
            juce::FileOutputStream out(file);
            REQUIRE(out.openedOk());
            juce::PNGImageFormat png;
            REQUIRE(png.writeImageToStream(image, out));
        }
    }

    // The characters a Label draws, laid out as its paint() does (JUCE 9.0.7, LookAndFeel_V2::drawLabel).
    juce::String drawnText(juce::Label& label)
    {
        auto& lookAndFeel = label.getLookAndFeel();
        const juce::Font font = lookAndFeel.getLabelFont(label);
        const auto area = lookAndFeel.getLabelBorderSize(label).subtractedFrom(label.getLocalBounds());
        juce::GlyphArrangement glyphs;
        glyphs.addFittedText(font, label.getText(), 0.0f, 0.0f, static_cast<float>(area.getWidth()),
                             static_cast<float>(area.getHeight()), label.getJustificationType(),
                             std::max(1, static_cast<int>(static_cast<float>(area.getHeight()) / font.getHeight())),
                             label.getMinimumHorizontalScale());
        juce::String drawn;
        for (int i = 0; i < glyphs.getNumGlyphs(); ++i)
            drawn << juce::String::charToString(glyphs.getGlyph(i).getCharacter());
        return drawn;
    }

    // ---- the states, as the processor would report them ----

    view::Inputs tapeAt(double hostBpm, double resultBpm, EngineState state)
    {
        view::Inputs in;
        auto& b = in.status.block;
        in.status.sampleRate = kRate;
        in.status.maxBlock = kBlock;
        in.status.latencySamples = 66;
        b.hostTempoValid = 1;
        b.hostBpm = hostBpm;
        in.status.effectiveBpm = hostBpm;
        b.restLag = 66;
        in.settings.speedCents = cents(resultBpm / hostBpm);
        in.status.speedCents = in.settings.speedCents;
        in.settings.mode = DeckMode::Tape;
        in.status.mode = static_cast<int>(DeckMode::Tape);
        in.status.tapeEffective = 1;
        b.tapeEngaged = 1;
        b.tapeRequested = 1;
        b.ringReady = 1;
        b.playing = state != EngineState::Stopped ? 1 : 0;
        b.engineState = static_cast<int>(state);
        b.corridor = static_cast<std::int64_t>(60.0 * kRate);
        b.requestedRate = resultBpm / hostBpm;
        b.playedRate = b.requestedRate;
        b.ppqValid = 1;
        b.beatsPerBar = 4.0;
        in.status.placement = static_cast<int>(Placement::Master);
        in.status.trackNameKnown = 1;
        in.status.notificationSeen = 1;
        in.settings.key = "A min";
        in.settings.projectName = "beat";
        return in;
    }

    void loopOf(view::Inputs& in, double bars, double hostBpm)
    {
        auto& b = in.status.block;
        b.loopStatus = static_cast<int>(LoopStatus::Confirmed);
        b.loopSource = static_cast<int>(LoopSource::HostPoints);
        b.loopBeats = 4.0 * bars;
        b.loopSamples = 4.0 * bars * 60.0 * kRate / hostBpm;
        b.loopFitsRing = 1;
        b.loopTempoSteady = 1;
    }

    void hearing(view::Inputs& in, double heardBar, double hostBar)
    {
        auto& b = in.status.block;
        b.heardKnown = 1;
        b.heardHasPpq = 1;
        b.heardPpq = 4.0 * (heardBar - 1.0);
        b.ppq = 4.0 * (hostBar - 1.0);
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

TEST_CASE("editor v2: snapshots of every state 8.7 and 8.8 name at 100 and 150 percent", "[deck][editor][snapshot][window-v2]")
{
    const juce::ScopedJuceInitialiser_GUI juce;
    const OwnSettings settings;
    Deck deck;
    LoopingHead head;
    head.playing = false;
    deck.prepare(head);
    auto editor = deck.openEditor();
    const auto show = [&](const view::Inputs& in, const juce::String& name) {
        editor->showInputs(in);
        // Every part lies inside the window, and the status line is drawn whole.
        for (auto* child : editor->getChildren())
            if (child->isVisible() && child != &editor->questionBox())
            {
                INFO(name.toStdString() << ": a part at " << child->getBounds().toString().toStdString());
                CHECK(editor->getLocalBounds().contains(child->getBounds()));
            }
        INFO(name.toStdString() << ": status line '" << editor->stateLabel().getText().toStdString() << "'");
        CHECK(drawnText(editor->stateLabel()).removeCharacters(" ") == editor->stateLabel().getText().removeCharacters(" "));
        snapshots(*editor, name);
    };

    // 8.7: TAPE on the Master, project at 125, result 140, looping four bars, the print armed.
    view::Inputs loop = tapeAt(125.0, 140.0, EngineState::Loop);
    loopOf(loop, 4.0, 125.0);
    hearing(loop, 37.2, 38.4);
    loop.status.block.lag = 2.3 * kRate - 66.0;
    loop.status.block.nextSpliceIn = static_cast<std::int64_t>(19.0 * kRate);
    loop.status.block.slipReady = 1;
    loop.status.block.reachMaxRate = 2.0;
    loop.status.block.reachUnlimited = 1;
    loop.settings.printArmed = true;
    loop.status.printArmed = 1;
    loop.settings.glideMs = 80.0;
    show(loop, "01-tape-loop");
    CHECK(editor->currentView().state == "LOOP 4 bars - audio 2.3 s old (max 7.7 s) - next splice in 0:19");
    CHECK(editor->corridorMeter().headLabel() == "^ audio 2.30 s old   hearing bar 37.2, FL at 38.4");

    // Hold to hear live, held.
    view::Inputs live = loop;
    live.status.block.hearLive = 1;
    show(live, "02-tape-loop-hear-live");

    // THRU: the calculator at the original tempo, and the Inspector at the new tempo (8.7).
    view::Inputs thru = tapeAt(125.0, 140.0, EngineState::Idle);
    thru.settings.mode = DeckMode::Thru;
    thru.status.mode = 0;
    thru.status.tapeEffective = 0;
    thru.status.block.tapeEngaged = 0;
    show(thru, "03-thru-calculator");
    view::Inputs inspector = thru;
    inspector.settings.tempoRef = DeckSettings::TempoRef::New;
    inspector.settings.originalBpm = 125.0;
    inspector.settings.speedCents = 0.0;
    inspector.status.block.hostBpm = 140.0;
    inspector.status.effectiveBpm = 140.0;
    show(inspector, "04-thru-inspector");

    // 8.8: cannot keep up, with the routes and their figures; the fader shaded.
    view::Inputs starved = tapeAt(125.0, 140.0, EngineState::Starved);
    starved.status.block.playedRate = 1.0;
    starved.settings.lookaheadSec = 2.0;
    show(starved, "05-tape-starved");
    CHECK(editor->currentView().shadeTo > editor->currentView().shadeFrom);

    // BANK counting down; BEHIND with the bar being heard; HOLDING with Return.
    view::Inputs bank = tapeAt(125.0, 140.0, EngineState::Bank);
    bank.status.block.bank = 0.62 * kRate;
    bank.status.block.reachMaxRate = 2.0;
    show(bank, "06-tape-bank");
    view::Inputs behind = tapeAt(150.0, 140.0, EngineState::Behind);
    behind.status.block.lag = 4.0 * kRate;
    hearing(behind, 37.2, 39.7);
    behind.status.block.ringFullIn = static_cast<std::int64_t>(14.0 * 60.0 * kRate);
    behind.settings.key = "A min";
    show(behind, "07-tape-behind");
    CHECK(editor->currentView().state == "BEHIND 4.00 s - hearing bar 37.2, FL at 39.7 - ring full in 14:00");
    view::Inputs holding = tapeAt(150.0, 150.0, EngineState::Holding);
    holding.status.block.lag = 4.0 * kRate;
    show(holding, "08-tape-holding");

    // PRE-ROLL (the loop's, and the lookahead's), PRIMING with its cause, LOOP NOT REPEATING.
    view::Inputs preRoll = tapeAt(140.0, 150.0, EngineState::PreRoll);
    loopOf(preRoll, 4.0, 140.0);
    preRoll.status.block.preRoll = 24275;
    preRoll.status.block.preRollLeft = 24275 - 4000;
    preRoll.status.block.preRollLoop = 1;
    preRoll.status.block.playedRate = 1.0;
    show(preRoll, "09-tape-pre-roll");
    view::Inputs lookahead = tapeAt(140.0, 150.0, EngineState::PreRoll);
    lookahead.settings.lookaheadSec = 2.0;
    lookahead.status.block.preRoll = static_cast<std::int64_t>(2.0 * kRate);
    lookahead.status.block.preRollLeft = static_cast<std::int64_t>(1.4 * kRate);
    lookahead.status.block.lookaheadPending = 1;
    show(lookahead, "10-tape-lookahead-pending");
    view::Inputs priming = tapeAt(140.0, 150.0, EngineState::Priming);
    loopOf(priming, 4.0, 140.0);
    priming.status.block.loopStatus = static_cast<int>(LoopStatus::Provisional);
    priming.status.block.primingLeft = static_cast<std::int64_t>(3.2 * kRate);
    priming.status.block.loopCause = static_cast<int>(LoopCause::HostLoopChanged);
    priming.status.block.playedRate = 1.0;
    show(priming, "11-tape-priming-pattern-changed");
    view::Inputs notRepeating = tapeAt(140.0, 150.0, EngineState::Starved);
    loopOf(notRepeating, 4.0, 140.0);
    notRepeating.status.block.notRepeating = 1;
    notRepeating.status.block.playedRate = 1.0;
    show(notRepeating, "12-tape-loop-not-repeating");

    // The gestures: STOP held, a DIP, RETURN on its way.
    view::Inputs stopped = tapeAt(140.0, 140.0, EngineState::Gesture);
    stopped.status.block.gesture = static_cast<int>(GestureKind::Stopped);
    stopped.status.block.playedRate = 0.0;
    stopped.settings.stop = true;
    show(stopped, "13-gesture-stopped");
    view::Inputs dip = tapeAt(140.0, 140.0, EngineState::Gesture);
    dip.status.block.gesture = static_cast<int>(GestureKind::Dip);
    dip.status.block.gestureLeft = static_cast<std::int64_t>(1.2 * kRate);
    dip.status.block.playedRate = 0.5;
    show(dip, "14-gesture-dip");
    view::Inputs returning = tapeAt(140.0, 140.0, EngineState::Returning);
    returning.status.block.returnPending = 1;
    returning.status.block.returnBeatsLeft = 1.6;
    returning.status.block.lag = 0.8 * kRate;
    returning.status.block.playedRate = 1.0;
    show(returning, "15-returning");

    // STOPPED and LOCKED; a MASTER export.
    show(tapeAt(140.0, 150.0, EngineState::Stopped), "16-tape-stopped");
    show(tapeAt(140.0, 140.0, EngineState::Locked), "17-tape-locked");
    view::Inputs exporting = tapeAt(140.0, 150.0, EngineState::Idle);
    exporting.status.block.rendering = 1;
    exporting.status.block.tapeEngaged = 0;
    exporting.settings.printArmed = true;
    exporting.status.printArmed = 1;
    exporting.exportPrint.status = PrintService::ExportResult::Status::Capturing;
    show(exporting, "18-export-master-capturing");

    // 8.8, impossible to miss: PRINT INCOMPLETE on the tile, the standing line, and the four sticky notes.
    view::Inputs incomplete = tapeAt(140.0, 150.0, EngineState::Locked);
    incomplete.settings.speedCents = cents(150.0 / 140.0);
    incomplete.status.notificationSeen = 0;
    incomplete.status.standingWarning = 1;
    incomplete.status.speedAutomated = 1;
    incomplete.status.notes = kNoteSpeedNotRendered | kNoteLateRenderDetection | kNoteEffectBacklogCut | kNoteEffectStarved;
    incomplete.status.effectCutSeconds = 0.6;
    incomplete.status.effectStarvedBar = 9.0;
    incomplete.settings.printArmed = true;
    incomplete.status.printArmed = 1;
    {
        auto& e = incomplete.exportPrint;
        e.status = PrintService::ExportResult::Status::Incomplete;
        e.file = juce::File("C:\\Prints\\beat\\beat 2026-12-12 1412 [140-150bpm +119c].wav");
        e.message = "PRINT INCOMPLETE: 1.71 s missing at bar 9 (a jump in the PPQ)";
        e.frames = static_cast<std::int64_t>(160.0 * kRate);
        e.sampleRate = 48000;
        e.peak = 0.93;
        e.notes.add("Speed moved during the export at bar 17; this print is at +119.44 c");
    }
    show(incomplete, "19-print-incomplete-notes");
    CHECK(editor->printPanel().exportTileText().contains("PRINT INCOMPLETE: 1.71 s missing at bar 9"));
    CHECK(editor->linesView().placedAreas().size() == editor->currentView().lines.size() + 4);
    for (const auto& area : editor->linesView().placedAreas())
        CHECK(editor->linesView().getLocalBounds().contains(area));

    // No host tempo (8.8): HOST [120.000] MANUAL, and the note after the switch.
    view::Inputs noTempo = thru;
    noTempo.status.block.hostTempoValid = 0;
    noTempo.status.bpmManual = 1;
    show(noTempo, "20-no-host-tempo");

    // Reopened from a TAPE save without "reopen in TAPE": THRU with the resume button; and "reopen in TAPE" on.
    view::Inputs reopened = thru;
    reopened.status.resumePending = 1;
    reopened.status.resumeCents = cents(140.0 / 125.0);
    reopened.status.resumeArmed = 1;
    show(reopened, "21-reopened-resume");
    view::Inputs restore = loop;
    restore.settings.restoreTape = true;
    restore.settings.monitorTrimDb = -3.0;
    show(restore, "22-reopen-in-tape-trim");

    // A question over the window.
    editor->showInputs(thru);
    editor->printPanel().askFormat(false);
    REQUIRE(editor->questionBox().isAsking());
    snapshots(*editor, "23-format-question");
    editor->questionBox().answer(-1);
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
    for (int round = 0; round < 25; ++round)
    {
        {
            auto editor = deck.openEditor();
            CHECK(Editor::liveEditors() == 1);
            CHECK(common::ui::embeddedFaces());
            editor->refresh();
            if (round % 5 == 0)
            {
                editor->holdHearLive(true);
                editor->bendButton().press(-1);  // still held when the window closes
                CHECK(deck.processor->settings().bend == -1.0);
            }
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
    snapshots(*editor, "30-live-priming");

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
    snapshots(*editor, "31-live-loop");
    audio.reset();
}
