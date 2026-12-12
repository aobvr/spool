// The Deck's window (PLAN T1.10), label "deck": the editor opens and closes with its processor and leaves nothing
// behind; its buttons drive the processor as the view-model says (mode, the "FL is at" question, typing, a fader drag
// as one gesture); MS1's most crowded instruction lines and both sticky notes fit inside the window (8.8); the hint
// after a host tempo step in TAPE (6.2); and offscreen snapshots of the window in the MS1 checklist's states, written as
// PNG files to <build>/snapshots for a look without FL (the FL screenshot of T1.10's done criteria is taken at the FL
// session).
//
// The audio runs on its own thread at real-time pace, as a host's would: on the message thread, or faster than real
// time, the Deck would take the blocks for an export (6.8.4).
//
// Release builds compile these tests too. The file print of the snapshots uses the Print service's test request, which
// only development builds have (SPOOL_TEST_FEATURES), so a release build skips that part.

#include "DeckViewModel.h"
#include "Editor.h"
#include "Processor.h"
#include "deck_test_support.h"

#include "common/Notifications.h"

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

    // The host's transport, read by the audio thread.
    class TestPlayHead final : public juce::AudioPlayHead
    {
    public:
        std::atomic<double> bpm{140.0};
        std::atomic<bool> playing{true};
        std::atomic<bool> hasTempo{true};
        std::atomic<double> ppq{0.0};

        juce::Optional<PositionInfo> getPosition() const override
        {
            PositionInfo info;
            info.setIsPlaying(playing.load());
            if (hasTempo.load())
                info.setBpm(bpm.load());
            info.setPpqPosition(ppq.load());
            info.setTimeSignature(TimeSignature{4, 4});
            return info;
        }
    };

    // The host's audio thread: 512-sample blocks of a 220 Hz tone at -12 dBFS, at real-time pace.
    class AudioThread
    {
    public:
        AudioThread(juce::AudioProcessor& p, TestPlayHead& h)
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

        std::atomic<std::int64_t> blocks{0};

    private:
        void run()
        {
            juce::AudioBuffer<float> buffer(2, kBlock);
            juce::MidiBuffer midi;
            double phase = 0.0;
            const auto start = std::chrono::steady_clock::now();
            const auto blockTime = std::chrono::duration<double>(kBlock / kRate);
            for (std::int64_t n = 0; !stop.load(); ++n)
            {
                for (int i = 0; i < kBlock; ++i)
                {
                    const float v = static_cast<float>(0.25 * std::sin(phase));
                    phase += 2.0 * 3.141592653589793 * 220.0 / kRate;
                    buffer.setSample(0, i, v);
                    buffer.setSample(1, i, v);
                }
                {
                    const juce::ScopedLock lock(processor.getCallbackLock());
                    processor.processBlock(buffer, midi);
                }
                if (head.playing.load())
                    head.ppq.store(head.ppq.load() + kBlock * head.bpm.load() / (60.0 * kRate));
                blocks.fetch_add(1);
                std::this_thread::sleep_until(start + std::chrono::duration_cast<std::chrono::steady_clock::duration>(blockTime * (n + 1)));
            }
        }

        juce::AudioProcessor& processor;
        TestPlayHead& head;
        std::atomic<bool> stop{false};
        std::thread thread;
    };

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

    juce::File snapshotFolder()
    {
        const juce::File folder(SPOOL_DECK_SNAPSHOT_DIR);
        folder.createDirectory();
        return folder;
    }

    // The window as it would be on screen, drawn offscreen with JUCE's software renderer. It reads the processor first
    // unless told not to (when a test has set a part's content itself).
    juce::File snapshot(Editor& editor, const juce::String& name, float scale = 1.0f, bool readProcessor = true)
    {
        if (readProcessor)
            editor.refresh();
        const juce::Image image = editor.createComponentSnapshot(editor.getLocalBounds(), true, scale, juce::SoftwareImageType{});
        const juce::File file = snapshotFolder().getChildFile(name + ".png");
        file.deleteFile();
        {
            juce::FileOutputStream out(file);
            REQUIRE(out.openedOk());
            juce::PNGImageFormat png;
            REQUIRE(png.writeImageToStream(image, out));
        }
        CHECK(file.getSize() > 10000);
        return file;
    }

    // Closing a window as JUCE's VST3 wrapper does: the processor is told first, then the editor goes.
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
            if (juce::SystemStats::getEnvironmentVariable("SPOOL_LOG_DIR", {}).isEmpty())
                _wputenv_s(L"SPOOL_LOG_DIR", juce::File(SPOOL_DECK_TEST_DIR).getChildFile("logs").getFullPathName().toWideCharPointer());
            owner.reset(createPluginFilter());
            processor = dynamic_cast<Processor*>(owner.get());
            REQUIRE(processor != nullptr);
        }

        void prepare(TestPlayHead& head)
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

        [[nodiscard]] DeckStatus status() const { return processor->status(); }
        [[nodiscard]] EngineState engine() const { return static_cast<EngineState>(status().block.engineState); }
    };

    view::Inputs inputsOf(Editor& editor)
    {
        return editor.inputs();
    }

    // MS1's most crowded lines area (6.8.4, 8.8): TAPE with a speed before any notified render (the standing export
    // warning), the speed automated while playing (MASTER role), and both sticky notes left by an export FL did not
    // announce. That is what FL's tempo must be, the export line, the standing warning and the automated-speed line,
    // then the two notes.
    view::Inputs crowded(double hostBpm, double resultBpm, EngineState state, Placement placement)
    {
        view::Inputs in;
        in.status.sampleRate = kRate;
        in.status.maxBlock = kBlock;
        in.status.latencySamples = 66;
        in.status.block.hostTempoValid = 1;
        in.status.block.hostBpm = hostBpm;
        in.status.effectiveBpm = hostBpm;
        in.status.block.restLag = 66;
        in.settings.speedCents = 1200.0 * std::log2(resultBpm / hostBpm);
        in.status.speedCents = in.settings.speedCents;
        in.settings.mode = DeckMode::Tape;
        in.status.mode = static_cast<int>(DeckMode::Tape);
        in.status.tapeEffective = 1;
        in.status.block.tapeRequested = 1;
        in.status.block.tapeEngaged = 1;
        in.status.block.ringReady = 1;
        in.status.block.playing = 1;
        in.status.block.engineState = static_cast<int>(state);
        in.status.block.corridor = static_cast<std::int64_t>(60.0 * kRate);
        in.status.block.requestedRate = resultBpm / hostBpm;
        in.status.block.playedRate = state == EngineState::Starved ? 1.0 : in.status.block.requestedRate;
        in.status.block.lag = state == EngineState::Behind ? 4.0 * kRate : 0.0;
        in.status.block.bank = state == EngineState::Bank ? 2.0 * kRate : 0.0;
        in.status.placement = static_cast<int>(placement);
        in.status.standingWarning = 1;
        in.status.speedAutomated = 1;
        in.status.notes = kNoteSpeedNotRendered | kNoteLateRenderDetection;
        return in;
    }

    // Every line and note as placed, and every dismiss button shown, lies inside the lines area, which lies inside the
    // window.
    void checkAllInside(Editor& editor, std::size_t placedCount, std::size_t buttonCount)
    {
        LinesView& lines = editor.linesView();
        const auto inside = lines.getLocalBounds();
        INFO("lines area " << lines.getBounds().toString().toStdString() << " in a window of " << editor.getWidth() << " x "
                           << editor.getHeight());
        CHECK(editor.getLocalBounds().contains(lines.getBounds()));
        const auto placed = lines.placedAreas();
        CHECK(placed.size() == placedCount);
        for (const auto& area : placed)
        {
            INFO("placed at " << area.toString().toStdString());
            CHECK(inside.contains(area));
        }
        const auto buttons = lines.dismissAreas();
        CHECK(buttons.size() == buttonCount);
        for (const auto& area : buttons)
        {
            INFO("dismiss button at " << area.toString().toStdString());
            CHECK(inside.contains(area));
        }
    }

    // The characters a Label draws, laid out as its paint() does it (JUCE 9.0.7, LookAndFeel_V2::drawLabel):
    // Graphics::drawFittedText in the label's bounds less its border, with as many lines as the font's height allows
    // and the label's minimum horizontal scale. A text that does not fit comes back cut short (its last line ends in an
    // ellipsis), so this is the text the user can read.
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

    // Text without its spaces and line breaks, to compare a drawn text (wrapped into lines) with the label's text.
    juce::String withoutSpaces(const juce::String& text)
    {
        return text.removeCharacters(" \t\r\n");
    }

    // One block on the calling thread, stopped, so the processor publishes the host's tempo (or its absence) without
    // counting as a render.
    void processOneBlock(Processor& processor)
    {
        juce::AudioBuffer<float> buffer(2, kBlock);
        buffer.clear();
        juce::MidiBuffer midi;
        const juce::ScopedLock lock(processor.getCallbackLock());
        processor.processBlock(buffer, midi);
    }
}

namespace
{
    juce::MouseEvent mouseAt(juce::Component& c, float x, juce::ModifierKeys mods, int clicks = 1)
    {
        const juce::Point<float> at{x, 30.0f};
        const juce::Time now = juce::Time::getCurrentTime();
        return juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), at, mods, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                                &c, &c, now, at, now, clicks, false);
    }
}

TEST_CASE("strip fader: linear in percent with Shift fine steps the wheel and a double-click reset", "[deck][editor]")
{
    const juce::ScopedJuceInitialiser_GUI juce;
    common::ui::StripFader fader;
    fader.setBounds(0, 0, 680, 44);
    fader.setRange(-10.0, 10.0, 0.05);
    fader.setValue(0.0);
    std::vector<double> moves;
    int starts = 0;
    int ends = 0;
    int resets = 0;
    fader.onDragStart = [&] { ++starts; };
    fader.onMove = [&](double p) {
        moves.push_back(p);
        fader.setValue(common::strip::onGrid(p, 0.05));  // as the window does after the view-model
    };
    fader.onDragEnd = [&] { ++ends; };
    fader.onReset = [&] { ++resets; };
    const auto left = juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier);
    const auto shiftLeft = juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier | juce::ModifierKeys::shiftModifier);

    // Linear in percent: the middle of the track is 0, three quarters along is +5.
    CHECK(std::abs(fader.percentForX(fader.xForPercent(5.0)) - 5.0) < 1e-6);
    const auto track = fader.trackArea();
    CHECK(std::abs(fader.xForPercent(0.0) - track.getCentreX()) < 0.01f);

    // A press on the track jumps there; a drag follows; the release ends the gesture.
    fader.mouseDown(mouseAt(fader, fader.xForPercent(5.0), left));
    REQUIRE(moves.size() == 1);
    CHECK(std::abs(moves.back() - 5.0) < 0.02);
    fader.mouseDrag(mouseAt(fader, fader.xForPercent(-2.5), left));
    CHECK(std::abs(moves.back() + 2.5) < 0.02);
    fader.mouseUp(mouseAt(fader, fader.xForPercent(-2.5), left));
    CHECK(starts == 1);
    CHECK(ends == 1);

    // Shift: one fine step (0.05 %) every kPixelsPerFineStep pixels, from where the fader is, whatever the pointer's
    // distance along the track.
    fader.setValue(1.0);
    const float x0 = fader.xForPercent(1.0);
    moves.clear();
    fader.mouseDown(mouseAt(fader, x0, shiftLeft));
    CHECK(moves.empty());  // on the thumb: no jump
    fader.mouseDrag(mouseAt(fader, x0 + 3.0f * common::ui::StripFader::kPixelsPerFineStep, shiftLeft));
    REQUIRE_FALSE(moves.empty());
    CHECK(std::abs(moves.back() - 1.15) < 1e-9);
    fader.mouseDrag(mouseAt(fader, x0 - 2.0f * common::ui::StripFader::kPixelsPerFineStep, shiftLeft));
    CHECK(std::abs(moves.back() - 0.9) < 1e-9);
    fader.mouseUp(mouseAt(fader, x0, shiftLeft));

    // The wheel: one fine step per notch, each its own gesture.
    fader.setValue(2.0);
    juce::MouseWheelDetails wheel{};
    wheel.deltaY = 0.1f;
    fader.mouseWheelMove(mouseAt(fader, x0, juce::ModifierKeys()), wheel);
    CHECK(std::abs(moves.back() - 2.05) < 1e-9);
    wheel.deltaY = -0.1f;
    fader.mouseWheelMove(mouseAt(fader, x0, juce::ModifierKeys()), wheel);
    CHECK(std::abs(moves.back() - 2.0) < 1e-9);
    CHECK(starts == ends);

    // A double-click asks for 0.
    fader.mouseDoubleClick(mouseAt(fader, x0, left, 2));
    CHECK(resets == 1);

    // The range's ends hold whatever the pointer does.
    fader.setValue(0.0);
    fader.mouseDown(mouseAt(fader, fader.xForPercent(0.0) + 2000.0f, left));
    CHECK(moves.back() == 10.0);
    fader.mouseUp(mouseAt(fader, 0.0f, left));
}

TEST_CASE("editor: opens and closes with its processor and leaves nothing behind", "[deck][editor]")
{
    const juce::ScopedJuceInitialiser_GUI juce;
    for (int round = 0; round < 3; ++round)
    {
        Deck deck;
        TestPlayHead head;
        deck.prepare(head);
        {
            auto editor = deck.openEditor();
            CHECK(Editor::liveEditors() == 1);
            CHECK(editor->getWidth() == Editor::kWidth);
            CHECK(editor->getHeight() == Editor::kHeight);
            CHECK(deck.processor->getActiveEditor() == editor.get());
            editor->refresh();
            CHECK(editor->currentView().latency == "66 smp 1.38 ms");
        }
        CHECK(Editor::liveEditors() == 0);
        CHECK(deck.processor->getActiveEditor() == nullptr);
    }
}

TEST_CASE("editor: the buttons drive the processor as the view-model says", "[deck][editor]")
{
    const juce::ScopedJuceInitialiser_GUI juce;
    Deck deck;
    TestPlayHead head;
    head.bpm = 140.0;
    deck.prepare(head);
    auto editor = deck.openEditor();
    AudioThread audio(*deck.processor, head);
    REQUIRE(waitFor([&] { return deck.status().block.hostTempoValid == 1; }, 5000));

    // RESULT 150 at 140, typed: the speed, and SOURCE still follows FL.
    editor->applyEdit(view::typeResult(inputsOf(*editor), "150"));
    CHECK(std::abs(deck.processor->settings().speedCents - 1200.0 * std::log2(150.0 / 140.0)) < 1e-9);
    CHECK_FALSE(deck.processor->settings().sourceBpm.has_value());
    editor->refresh();
    CHECK(editor->currentView().totals.percent == "+7.143");

    // A fader drag is one gesture, and its values count as the window's, not as automation.
    deck.processor->beginSpeedGesture();
    for (const double cents : {10.0, 20.0, 30.0})
        deck.processor->dragSpeedCents(cents);
    deck.processor->endSpeedGesture();
    CHECK(deck.processor->settings().speedCents == 30.0);
    REQUIRE(waitFor([&] { return deck.status().block.speedCents == 30.0; }, 2000));
    CHECK(deck.status().speedAutomated == 0);

    // The mode buttons, and the "FL is at" switch: refused in TAPE, asked in THRU.
    editor->pressMode(DeckMode::Tape);
    CHECK(deck.status().tapeEffective == 1);
    editor->pressTempoRef(true);
    CHECK_FALSE(editor->questionBox().isAsking());
    CHECK(editor->hintText().contains("TAPE needs FL at the original tempo"));
    editor->pressMode(DeckMode::Thru);
    CHECK(deck.status().tapeEffective == 0);

    editor->pressTempoRef(true);
    REQUIRE(editor->questionBox().isAsking());
    CHECK(editor->questionBox().question() == view::kFlipQuestion);
    editor->questionBox().answer(1);  // "No, I am about to change it"
    CHECK(deck.processor->settings().tempoRef == DeckSettings::TempoRef::New);
    CHECK(deck.processor->settings().originalBpm == 140.0);
    CHECK(deck.processor->settings().speedCents == 0.0);
    CHECK(editor->hintText() == "now set FL's tempo to " + juce::String(units::formatBpm(140.0 * units::ratioFromCents(30.0))));

    // FL moves to the new tempo: the hint goes, and the total is what it was.
    head.bpm = 140.0 * units::ratioFromCents(30.0);
    REQUIRE(waitFor([&] { return std::abs(deck.status().block.hostBpm - head.bpm.load()) < 1e-9; }, 2000));
    editor->refresh();
    CHECK(editor->hintText().isEmpty());
    CHECK(editor->currentView().totals.cents == "+30.00");

    // Back to the original tempo: the total is kept in the speed.
    editor->pressTempoRef(false);
    CHECK(deck.processor->settings().tempoRef == DeckSettings::TempoRef::Original);
    CHECK(std::abs(deck.processor->settings().speedCents - 30.0) < 1e-9);
    CHECK(editor->hintText() == "set FL back to 140.000");

    // A typed text that is not understood changes nothing and says why.
    const double before = deck.processor->settings().speedCents;
    editor->applyEdit(view::typeTotal(inputsOf(*editor), common::strip::Field::Percent, "lots"));
    CHECK(deck.processor->settings().speedCents == before);
    CHECK(editor->hintText().startsWith("not a percent"));
}

TEST_CASE("editor: MS1's most crowded instruction lines and both sticky notes fit the window", "[deck][editor]")
{
    // 8.8: the standing export line and the sticky notes are among the states that "must be impossible to miss". The
    // most MS1 shows at once is four lines in TAPE and both notes. Each of TAPE's first lines is tried: slower, faster
    // with nothing banked, faster from a bank, and on a track.
    const juce::ScopedJuceInitialiser_GUI juce;
    Deck deck;
    TestPlayHead head;
    deck.prepare(head);
    auto editor = deck.openEditor();
    CHECK(editor->linesView().getHeight() >= LinesView::heightFor(LinesView::kMostLines + LinesView::kMaxNotes));

    // The PRINT panel gave the lines only its unused height: its rows, three tiles, the rule note and the folder line lay
    // out exactly as they do with plenty of room, so none of them is squeezed.
    {
        PrintPanel& panel = editor->printPanel();
        std::vector<juce::Rectangle<int>> asShown;
        for (const auto* child : panel.getChildren())
            asShown.push_back(child->getBounds());
        const auto shownBounds = panel.getBounds();
        panel.setSize(panel.getWidth(), panel.getHeight() + 200);
        for (std::size_t i = 0; i < asShown.size(); ++i)
        {
            INFO("print panel part at " << asShown[i].toString().toStdString());
            CHECK(panel.getChildren()[static_cast<int>(i)]->getBounds() == asShown[i]);
        }
        panel.setBounds(shownBounds);
    }

    struct Crowd
    {
        const char* name;
        double host;
        double result;
        EngineState state;
        Placement placement;
    };
    for (const Crowd& c : {Crowd{"slower on the Master", 150.0, 140.0, EngineState::Behind, Placement::Master},
                           Crowd{"faster with nothing banked", 150.0, 160.0, EngineState::Starved, Placement::Master},
                           Crowd{"faster from a bank", 150.0, 160.0, EngineState::Bank, Placement::Master},
                           Crowd{"on a track", 140.0, 150.0, EngineState::Starved, Placement::Track}})
    {
        INFO(c.name);
        const view::View v = view::makeView(crowded(c.host, c.result, c.state, c.placement));
        REQUIRE(v.lines.size() == 4);
        REQUIRE(v.notes.size() == 2);
        editor->linesView().setContent(v.lines, v.notes);
        checkAllInside(*editor, 6, 2);
    }

    // THRU at the new tempo with both notes: the Inspector's line keeps two rows if it needs them.
    view::Inputs inspector;
    inspector.status.sampleRate = kRate;
    inspector.status.latencySamples = 66;
    inspector.status.block.hostTempoValid = 1;
    inspector.status.block.hostBpm = 140.0;
    inspector.status.effectiveBpm = 140.0;
    inspector.settings.tempoRef = DeckSettings::TempoRef::New;
    inspector.settings.originalBpm = 125.0;
    inspector.status.notes = kNoteSpeedNotRendered | kNoteLateRenderDetection;
    const view::View v = view::makeView(inspector);
    REQUIRE(v.lines.size() == 1);
    editor->linesView().setContent(v.lines, v.notes);
    checkAllInside(*editor, 3, 2);
    const bool longer = juce::GlyphArrangement::getStringWidth(common::ui::font(13.5f), juce::String(v.lines.front().text))
                        > static_cast<float>(editor->linesView().getWidth() - 16);
    CHECK(editor->linesView().placedAreas().front().getHeight() == (longer ? 2 : 1) * LinesView::kRowHeight);
}

TEST_CASE("editor: a long instruction line gives up its second row before a note is pushed out", "[deck][editor]")
{
    const juce::ScopedJuceInitialiser_GUI juce;
    // A line longer than the window is wide (MS3's window is wider than MS1's, so the Inspector's own line now fits).
    const view::Line inspector{"FL is at 140.000, original 125.000. Resample clips are already varispeeded; this plugin passes "
                               "audio through. Sampler one-shot channels: set their pitch to +196 c. For a pitch shifter on the "
                               "master (an approximation): +196.20 c. This sentence makes the line longer than the window is wide.",
                               common::strip::Tone::Normal};
    const view::Line export_{"Export: FL's file is the 125.000 BPM original. Drop it on Print for the 140.000 BPM file.",
                             common::strip::Tone::Normal};
    const view::Note first{kNoteSpeedNotRendered, common::notifications::kSpeedNotRenderedNote};
    const view::Note second{kNoteLateRenderDetection, common::notifications::kLateRenderDetectionNote};

    LinesView lines;
    lines.setBounds(0, 0, Editor::kWidth - 24, LinesView::heightFor(4));

    // Room for it: the long line wraps to two rows.
    lines.setContent({inspector, export_}, {first});
    auto placed = lines.placedAreas();
    REQUIRE(placed.size() == 3);
    CHECK(placed[0].getHeight() == 2 * LinesView::kRowHeight);
    for (const auto& area : placed)
        CHECK(lines.getLocalBounds().contains(area));

    // No room: it keeps to one row, and both notes and their buttons stay inside.
    lines.setContent({inspector, export_}, {first, second});
    placed = lines.placedAreas();
    REQUIRE(placed.size() == 4);
    CHECK(placed[0].getHeight() == LinesView::kRowHeight);
    for (const auto& area : placed)
        CHECK(lines.getLocalBounds().contains(area));
    const auto buttons = lines.dismissAreas();
    CHECK(buttons.size() == 2);
    for (const auto& area : buttons)
        CHECK(lines.getLocalBounds().contains(area));
}

TEST_CASE("editor: with no host tempo the tempo-step hint shows whole, beside the note", "[deck][editor]")
{
    // 6.2's hint after a tempo step in TAPE, and 8.8's "the host sends no tempo", at once: the manual tempo is typed
    // while TAPE has a speed. The hint must keep the width it has with a host tempo (two lines at full size), so its
    // key words "applies both" are read, and the note must show whole where nothing else is.
    const juce::ScopedJuceInitialiser_GUI juce;
    Deck deck;
    TestPlayHead head;
    head.playing = false;  // stopped: the blocks this test makes on the message thread are no render
    deck.prepare(head);
    auto editor = deck.openEditor();
    const auto in = [&] { return inputsOf(*editor); };

    // TAPE with a speed: RESULT 140 at the manual 120, SOURCE on "= host".
    editor->pressMode(DeckMode::Tape);
    editor->applyEdit(view::typeResult(in(), "140"));

    // Where the hint goes with a host tempo.
    processOneBlock(*deck.processor);
    REQUIRE(deck.status().block.hostTempoValid == 1);
    editor->refresh();
    CHECK(editor->currentView().tempoNote.empty());
    const juce::Rectangle<int> hintWithTempo = editor->hintLabel().getBounds();

    // The host stops sending a tempo: HOST [120.000] MANUAL, and the note.
    head.hasTempo = false;
    processOneBlock(*deck.processor);
    REQUIRE(deck.status().block.hostTempoValid == 0);
    editor->refresh();
    REQUIRE(editor->currentView().tempoNote == "the host sends no tempo");
    REQUIRE(editor->currentView().leftTag == "MANUAL");

    // The manual tempo typed as 128: a tempo step while TAPE has a speed.
    editor->applyEdit(view::typeLeft(in(), "128"));
    const juce::String held = units::formatCents(deck.processor->settings().speedCents);
    const juce::String hint = "RESULT follows FL's tempo; speed held at " + held
                              + " c. Changing FL's tempo and the Deck's speed at the same time applies both";
    REQUIRE(editor->hintText() == hint);

    // The whole hint is drawn, in the place it has with a host tempo.
    juce::Label& hintLabel = editor->hintLabel();
    INFO("hint at " << hintLabel.getBounds().toString().toStdString() << ", drawn as '" << drawnText(hintLabel).toStdString() << "'");
    CHECK(withoutSpaces(drawnText(hintLabel)) == withoutSpaces(hint));
    CHECK(hintLabel.getBounds() == hintWithTempo);

    // The note is drawn whole too, inside the window, over nothing else that shows.
    juce::Label& note = editor->tempoNoteLabel();
    INFO("note at " << note.getBounds().toString().toStdString());
    CHECK(note.isVisible());
    CHECK(withoutSpaces(drawnText(note)) == withoutSpaces("the host sends no tempo"));
    CHECK(editor->getLocalBounds().contains(note.getBounds()));
    for (auto* child : editor->getChildren())
    {
        if (child == &note || !child->isVisible())
            continue;
        INFO("beside " << child->getName().toStdString() << " at " << child->getBounds().toString().toStdString());
        CHECK_FALSE(child->getBounds().intersects(note.getBounds()));
    }
    snapshot(*editor, "12-no-host-tempo-step-hint", 1.0f, false);
}

TEST_CASE("editor: snapshots of the MS1 window in the checklist's states", "[deck][editor][snapshot]")
{
    const juce::ScopedJuceInitialiser_GUI juce;
    Deck deck;
    TestPlayHead head;
    head.bpm = 140.0;
    deck.prepare(head);
    auto editor = deck.openEditor();
    std::unique_ptr<AudioThread> audio = std::make_unique<AudioThread>(*deck.processor, head);
    REQUIRE(waitFor([&] { return deck.status().block.hostTempoValid == 1; }, 5000));
    const auto in = [&] { return inputsOf(*editor); };

    // Checklist 2: at 140, RESULT 150 and the key A min (THRU, the calculator).
    snapshot(*editor, "01-thru-default");
    editor->applyEdit(view::typeResult(in(), "150"));
    editor->applyEdit(view::typeKey(in(), "A min"));
    editor->applyEdit(view::typeProject(in(), "beat"));
    snapshot(*editor, "02-thru-result150-key");
    CHECK(editor->currentView().totals.percent == "+7.143");
    CHECK(editor->currentView().totals.cents == "+119.44");
    CHECK(editor->currentView().totals.semitones == "+1.194");
    // The window opens with the user's own key notation from the settings file (9.1), which these tests only read.
    const bool camelotFirst = editor->inputs().window.notation == keys::Notation::CamelotFirst;
    CHECK(editor->currentView().reading == (camelotFirst ? "3A (Bb min) +19.4 c" : "Bb min (3A) +19.4 c"));
    CHECK(editor->currentView().a4 == "A4 = 445.0");

    // The Hz preset 440 -> 432 gives -31.77 c; the range buttons set the fader's span.
    editor->applyEdit(view::chooseHzPreset(in(), 0));
    editor->applyEdit(view::chooseRange(in(), 3));
    snapshot(*editor, "03-thru-hz432-range16");
    CHECK(editor->currentView().totals.cents == "-31.77");
    CHECK(editor->currentView().faderHighText == "+16");

    // Checklist 4: TAPE at RESULT 160 with FL at 150: STARVED, the fader's upper part shaded.
    head.bpm = 150.0;
    REQUIRE(waitFor([&] { return deck.status().block.hostBpm == 150.0; }, 2000));
    editor->applyEdit(view::chooseRange(in(), 2));
    editor->applyEdit(view::typeResult(in(), "160"));
    editor->pressMode(DeckMode::Tape);
    REQUIRE(waitFor([&] { return deck.status().block.ringReady == 1 && deck.engine() == EngineState::Starved; }, 15000));
    snapshot(*editor, "04-tape-starved");
    CHECK(editor->currentView().state == "1.00x (STARVED) - nothing banked");
    CHECK(editor->currentView().shadeTo > editor->currentView().shadeFrom);

    // Checklist 3: a slow-down: BEHIND grows with true varispeed. RESULT 100 at 150 so the lag grows 1/3 s per second.
    editor->applyEdit(view::typeResult(in(), "100"));
    REQUIRE(waitFor([&] { return deck.engine() == EngineState::Behind && deck.status().block.lag >= 1.0 * kRate; }, 15000));
    snapshot(*editor, "05-tape-behind");
    snapshot(*editor, "05-tape-behind-2x", 2.0f);
    CHECK(editor->currentView().state.starts_with("BEHIND "));
    CHECK(editor->currentView().badge == "TRUE VARISPEED");

    // 6.2: a host tempo step while TAPE has a speed. With SOURCE on "= host", RESULT follows FL's tempo and the window
    // says so; with a typed SOURCE (an unsynced track) RESULT stays, and in both cases the hint says that changing FL's
    // tempo and the Deck's speed at the same time applies both.
    {
        const juce::String both = "Changing FL's tempo and the Deck's speed at the same time applies both";
        head.bpm = 152.0;
        REQUIRE(waitFor([&] { return deck.status().block.hostBpm == 152.0; }, 2000));
        snapshot(*editor, "05-tape-tempo-step-hint");
        const juce::String held = units::formatCents(deck.processor->settings().speedCents);
        CHECK(editor->hintText() == "RESULT follows FL's tempo; speed held at " + held + " c. " + both);

        editor->applyEdit(view::typeSource(in(), "128"));
        head.bpm = 150.0;
        REQUIRE(waitFor([&] { return deck.status().block.hostBpm == 150.0; }, 2000));
        editor->refresh();
        CHECK(editor->hintText() == both);
        editor->applyEdit(view::sourceEqualsHost(in()));
        CHECK(editor->hintText().isEmpty());
    }

    // 8.8: the most crowded lines area of MS1 in this state, with the speed automated as well and both sticky notes
    // left by an export FL did not announce. Every line and both dismiss buttons stay inside the window.
    {
        view::Inputs busy = in();
        busy.status.speedAutomated = 1;
        busy.status.notes = kNoteSpeedNotRendered | kNoteLateRenderDetection;
        const view::View v = view::makeView(busy);
        REQUIRE(v.lines.size() == 4);
        REQUIRE(v.notes.size() == 2);
        editor->linesView().setContent(v.lines, v.notes);
        checkAllInside(*editor, 6, 2);
        snapshot(*editor, "05-tape-behind-crowded-lines", 1.0f, false);
    }

    // Speed back to 0: HOLDING with Return.
    editor->applyEdit(view::faderReset(in()));
    REQUIRE(waitFor([&] { return deck.engine() == EngineState::Holding; }, 15000));
    snapshot(*editor, "06-tape-holding");
    CHECK(editor->currentView().state.starts_with("HOLDING "));
    CHECK(editor->currentView().returnEnabled);

    // Return: LOCKED.
    deck.processor->requestReturn();
    REQUIRE(waitFor([&] { return deck.engine() == EngineState::Locked; }, 15000));
    snapshot(*editor, "07-tape-locked");

    // Checklist 5: Stop: STOPPED: 1.00x.
    head.playing = false;
    REQUIRE(waitFor([&] { return deck.engine() == EngineState::Stopped; }, 15000));
    snapshot(*editor, "08-tape-stopped");
    CHECK(editor->currentView().badge == "STOPPED: 1.00x");
    head.playing = true;

    // On a track: the drift line, with a slow-down.
    editor->applyEdit(view::choosePlacement(in(), PlacementSetting::Track));
    editor->applyEdit(view::typeResult(in(), "140"));
    // Past the glide, so "ring full in" reads the speed's own rate rather than a moment of the glide (7.3).
    REQUIRE(waitFor([&] { return deck.engine() == EngineState::Behind
                                 && std::abs(deck.status().block.requestedRate - 140.0 / 150.0) < 1e-6; },
                    15000));
    snapshot(*editor, "09-tape-on-a-track");
    {
        // A 60 s ring filling at 1/15 s per second: 15:00 at the start, less as the lag grows; more only mid-glide.
        const std::string& state = editor->currentView().state;
        CHECK((state.ends_with(" - ring full in 15:00") || state.find(" - ring full in 14:") != std::string::npos));
    }
    editor->applyEdit(view::choosePlacement(in(), PlacementSetting::Auto));

    // Checklist 2: flipping "FL is at" asks its question; then the Inspector at the new tempo.
    editor->pressMode(DeckMode::Thru);
    editor->applyEdit(view::faderReset(in()));
    head.bpm = 140.0;
    REQUIRE(waitFor([&] { return deck.status().block.hostBpm == 140.0; }, 2000));
    editor->pressTempoRef(true);
    REQUIRE(editor->questionBox().isAsking());
    snapshot(*editor, "10-flip-question");
    editor->questionBox().answer(0);  // "Yes": FL is already at the new tempo
    editor->applyEdit(view::typeOriginal(in(), "125"));
    editor->applyEdit(view::chooseSnap(in(), DeckSettings::Snap::Semitone));
    snapshot(*editor, "11-thru-new-tempo");
    CHECK(editor->currentView().totals.cents == "+196.20");
    editor->applyEdit(view::chooseSnap(in(), DeckSettings::Snap::Off));
    editor->pressTempoRef(false);

    // No host tempo (8.8): HOST [120.000] MANUAL.
    head.hasTempo = false;
    REQUIRE(waitFor([&] { return deck.status().block.hostTempoValid == 0; }, 2000));
    snapshot(*editor, "12-no-host-tempo");
    CHECK(editor->currentView().leftTag == "MANUAL");
    head.hasTempo = true;
    REQUIRE(waitFor([&] { return deck.status().block.hostTempoValid == 1; }, 2000));

    // Checklist 7: a file print, through the Print service's test request (development builds only: it neither reads
    // nor writes the settings file).
#if SPOOL_TEST_FEATURES
    {
        const juce::File work = test::deck::freshDirectory("editor-print");
        const juce::File sourceFile = work.getChildFile("beat export.wav");
        const auto toneSamples = test::deck::tone(static_cast<std::size_t>(10.0 * kRate), kRate, 440.0, 0.7);
        test::deck::writeWav(sourceFile, {toneSamples, toneSamples}, kRate, testaudio::SampleFormat::Int24);
        const juce::File prints = work.getChildFile("Prints");
        juce::DynamicObject::Ptr folder = new juce::DynamicObject();
        folder->setProperty("printFolder", prints.getFullPathName());
        deck.processor->applySettings(juce::var(folder.get()));
        editor->applyEdit(view::typeResult(in(), "156.8"));  // 140 -> 156.8: +196.20 c

        // A crash's leftover, listed as incomplete (6.8.1).
        const juce::File projectFolder = prints.getChildFile("beat");
        projectFolder.createDirectory();
        const std::vector<float> leftover(static_cast<std::size_t>(83.25 * kRate), 0.0f);
        test::deck::writeWav(projectFolder.getChildFile("beat 2026-12-09 1200 [140-150bpm +119c].partial.wav"), {leftover, leftover},
                             kRate, testaudio::SampleFormat::Int24);

        const juce::File request = work.getChildFile("request.txt");
        const juce::File result = work.getChildFile("result.txt");
        request.replaceWithText("source=" + sourceFile.getFullPathName() + "\nfolder=" + prints.getFullPathName()
                                + "\nproject=beat\nsourceBpm=140\nkey=A min\ntuning=0\nformat=int24\novers=trim\nspeeds="
                                + juce::String(1200.0 * std::log2(156.8 / 140.0), 12) + ",0\nresult=" + result.getFullPathName() + "\n");
        REQUIRE(deck.processor->printService().startTestRequest(request));
        REQUIRE(waitFor([&] { return result.existsAsFile(); }, 60000));
        editor->printPanel().setFolderForDisplay(projectFolder);
        snapshot(*editor, "13-print-tile");
        const auto results = deck.processor->printService().results();
        REQUIRE(results.size() == 2);
        CHECK(results[0].status == PrintService::PrintResult::Status::Done);
        CHECK(results[1].status == PrintService::PrintResult::Status::Refused);
    }
#endif

    // The format question (6.8.5), cancelled: the settings file is not touched.
    editor->printPanel().askFormat(false);
    REQUIRE(editor->questionBox().isAsking());
    CHECK(editor->questionBox().question() == PrintService::kFormatQuestion);
    snapshot(*editor, "14-format-question");
    editor->questionBox().answer(-1);
    CHECK_FALSE(editor->questionBox().isAsking());
    audio.reset();

    // Checklist 8: reopened from a TAPE save: THRU with "TAPE ...: resume".
    juce::MemoryBlock saved;
    editor->pressMode(DeckMode::Tape);
    deck.processor->getStateInformation(saved);
    editor.reset();
    {
        Deck reopened;
        TestPlayHead head2;
        reopened.prepare(head2);
        reopened.processor->setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));
        auto again = reopened.openEditor();
        snapshot(*again, "15-reopened-resume");
        CHECK(again->currentView().resume == "TAPE +196.20 c: resume");
        CHECK_FALSE(again->currentView().tape);
    }
}
