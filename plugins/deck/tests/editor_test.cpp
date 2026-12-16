// The Deck's window (PLAN T1.10; the tab layout of docs/design/deck-layout.md), label "deck": the speed fader (a drag,
// Shift's fine steps, the wheel's steps, one for a notch that comes in pieces and Shift's sideways wheel on a Mac read
// as it was, a double-click); the editor opens and closes with its processor and leaves nothing behind; its buttons
// drive the processor as the view-model says (mode,
// the "FL is at" question, typing, a fader drag as one gesture); MS1's most crowded lines and both sticky notes show
// whole on every tab (8.8); the hint after a host tempo step in TAPE (6.2); and the window follows a running processor
// through the MS1 checklist's states. The states the processor reaches there that tab_layout_test.cpp's set-up
// snapshots do not have are drawn offscreen, on the tab where each shows, to <build>/snapshots/tabs-*.png for a look
// without FL.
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
#include <utility>
#include <vector>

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

    // The window as it would be on screen with a tab chosen, drawn offscreen with JUCE's software renderer at 100 % and
    // 150 %: <build>/snapshots/tabs-<name>-<tab>-<scale>.png. It reads the processor first.
    void snapshots(Editor& editor, Tab tab, const juce::String& name)
    {
        static const char* const tabNames[] = {"speed", "live", "print", "settings"};
        editor.selectTab(tab);
        editor.refresh();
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
                spool::test::deck::setTestEnvironment("SPOOL_LOG_DIR", juce::File(SPOOL_DECK_TEST_DIR).getChildFile("logs").getFullPathName());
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

    // The footer as it stands: at the window's bottom and as tall as it needs, its status whole, and under the status
    // `lineCount` warning lines and `noteCount` sticky notes, each whole and inside the window, each note with its
    // dismiss button.
    void checkFooter(Editor& editor, std::size_t lineCount, std::size_t noteCount)
    {
        StatusFooter& footer = editor.footer();
        LinesView& lines = editor.linesView();
        const auto window = editor.getLocalBounds();
        INFO("the footer at " << footer.getBounds().toString().toStdString() << ", its lines at "
                              << lines.getBounds().toString().toStdString() << ", in a window of " << editor.getWidth()
                              << " x " << editor.getHeight());
        CHECK(window.contains(footer.getBounds()));
        CHECK(footer.getBottom() == editor.getHeight());
        CHECK(footer.getHeight() == footer.heightNeeded(editor.getWidth()));
        CHECK(footer.detailShowsWhole());
        CHECK(lines.showsWhole());
        const auto inside = lines.getLocalBounds();
        const auto placed = lines.placedAreas();
        CHECK(placed.size() == lineCount + noteCount);
        for (const auto& area : placed)
        {
            INFO("placed at " << area.toString().toStdString());
            CHECK(inside.contains(area));
            CHECK(window.contains(editor.getLocalArea(&lines, area)));
        }
        const auto buttons = lines.dismissAreas();
        CHECK(buttons.size() == noteCount);
        for (const auto& area : buttons)
        {
            INFO("dismiss button at " << area.toString().toStdString());
            CHECK(inside.contains(area));
            CHECK(window.contains(editor.getLocalArea(&lines, area)));
        }
    }

    // A label of a tab, by the ID the window gives it; none if the tab has no such label.
    juce::Label* labelOn(Editor& editor, Tab tab, const char* id)
    {
        for (auto* part : editor.controlsOn(tab))
            if (part->getComponentID() == id)
                return dynamic_cast<juce::Label*>(part);
        return nullptr;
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
    std::vector<bool> fineMoves;
    std::vector<std::pair<int, bool>> steps;
    int starts = 0;
    int ends = 0;
    int resets = 0;
    fader.onDragStart = [&] { ++starts; };
    fader.onMove = [&](double p, bool fine) {
        moves.push_back(p);
        fineMoves.push_back(fine);
        fader.setValue(common::strip::onGrid(p, 0.05));  // as the window does after the view-model
    };
    fader.onDragEnd = [&] { ++ends; };
    fader.onStep = [&](int direction, bool fine) { steps.emplace_back(direction, fine); };
    fader.onReset = [&] { ++resets; };
    CHECK_FALSE(fader.getWantsKeyboardFocus());  // a drag never takes FL's keys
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
    CHECK_FALSE(fineMoves.back());
    fader.mouseDrag(mouseAt(fader, fader.xForPercent(-2.5), left));
    CHECK(std::abs(moves.back() + 2.5) < 0.02);
    CHECK_FALSE(fineMoves.back());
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
    CHECK(fineMoves.back());  // the owner does not snap it (8.5: Shift leaves the grid)
    fader.mouseDrag(mouseAt(fader, x0 - 2.0f * common::ui::StripFader::kPixelsPerFineStep, shiftLeft));
    CHECK(std::abs(moves.back() - 0.9) < 1e-9);
    CHECK(fineMoves.back());
    // Shift let go mid-drag: the drag carries on from where the fader is, no longer fine.
    fader.mouseDrag(mouseAt(fader, fader.xForPercent(3.0), left));
    CHECK_FALSE(fineMoves.back());
    fader.mouseUp(mouseAt(fader, x0, shiftLeft));
    CHECK(starts == ends);

    // The wheel: a notch is one step of the owner's grid, up or down, and with Shift one fine step. The fader moves
    // nothing itself and opens no gesture: each step is the owner's one edit.
    using common::ui::StripFader;
#if JUCE_WINDOWS
    // A notch as JUCE reports it on Windows: WHEEL_DELTA (120), halved, over 256.
    CHECK(StripFader::kWheelNotch == 60.0f / 256.0f);
#endif
    // One whole notch of this system's wheel (a Mac's line, 10 / 256, where each event is a notch).
    const float notch = StripFader::kWheelNotch > 0.0f ? StripFader::kWheelNotch : 10.0f / 256.0f;
    fader.setValue(2.0);
    moves.clear();
    const int startsBefore = starts;
    juce::MouseWheelDetails wheel{};
    wheel.deltaY = notch;
    fader.mouseWheelMove(mouseAt(fader, x0, juce::ModifierKeys()), wheel);
    wheel.deltaY = -notch;
    fader.mouseWheelMove(mouseAt(fader, x0, juce::ModifierKeys()), wheel);
    const auto shift = juce::ModifierKeys(juce::ModifierKeys::shiftModifier);
    wheel.deltaY = notch;
    fader.mouseWheelMove(mouseAt(fader, x0, shift), wheel);
    wheel.deltaY = -notch;
    fader.mouseWheelMove(mouseAt(fader, x0, shift), wheel);
    // A wheel tilted sideways: right is up, as JUCE's sliders read it (a negative deltaX is a push to the right).
    wheel.deltaY = 0.0f;
    wheel.deltaX = -notch;
    fader.mouseWheelMove(mouseAt(fader, x0, juce::ModifierKeys()), wheel);
    wheel.deltaX = 0.0f;
    // A wheel the system reverses (natural scrolling) is read back the right way round, as JUCE's sliders read it.
    wheel.isReversed = true;
    wheel.deltaY = -notch;
    fader.mouseWheelMove(mouseAt(fader, x0, juce::ModifierKeys()), wheel);
    wheel.isReversed = false;
    CHECK(steps == std::vector<std::pair<int, bool>>{{1, false}, {-1, false}, {1, true}, {-1, true}, {1, false}, {1, false}});
    CHECK(moves.empty());
    CHECK(starts == startsBefore);

    // Shift with a notched wheel on a Mac: the system turns the wheel sideways, a deltaX of the sign the deltaY would
    // have had (wheel up: deltaX +1 line, deltaY 0; checked on macOS 15.7). The fader reads it as the wheel it was, so
    // Shift and up is still one fine step up. A trackpad is not turned, nor is any wheel elsewhere: there a push to the
    // left stays down.
    {
        juce::MouseWheelDetails turned{};
        turned.deltaX = notch;
        CHECK(StripFader::wheelTurn(turned, true, true) == notch);
        CHECK(StripFader::wheelTurn(turned, false, true) == -notch);
        CHECK(StripFader::wheelTurn(turned, true, false) == -notch);
        turned.isReversed = true;  // natural scrolling turns it back as it turns the wheel
        CHECK(StripFader::wheelTurn(turned, true, true) == -notch);
        turned.isReversed = false;
        turned.isSmooth = true;
        CHECK(StripFader::wheelTurn(turned, true, true) == -notch);
        turned.isSmooth = false;
        turned.deltaY = notch;
        turned.deltaX = 0.0f;
        CHECK(StripFader::wheelTurn(turned, true, true) == notch);
        CHECK(StripFader::wheelTurn(turned, true, false) == notch);

        steps.clear();
        turned.deltaY = 0.0f;
        turned.deltaX = notch;
        fader.mouseWheelMove(mouseAt(fader, x0, shift), turned);
        CHECK(steps == std::vector<std::pair<int, bool>>{{StripFader::kShiftTurnsWheelSideways ? 1 : -1, true}});
#if JUCE_MAC
        CHECK(StripFader::kShiftTurnsWheelSideways);
#else
        CHECK_FALSE(StripFader::kShiftTurnsWheelSideways);
#endif
    }

    // A notch that comes in pieces (a high-resolution wheel spinning free, or a Windows precision touchpad, which send
    // a notch as many small messages, none of them smooth) makes one step when a whole notch has come, not one for
    // each piece: one swipe does not run through several semitones. A fast spin that comes as one message of several
    // notches is one step. Turning back starts the count again.
    if constexpr (StripFader::kWheelNotch > 0.0f)
    {
        steps.clear();
        wheel.deltaY = StripFader::kWheelNotch / 8.0f;
        for (int i = 0; i < 7; ++i)
            fader.mouseWheelMove(mouseAt(fader, x0, juce::ModifierKeys()), wheel);
        CHECK(steps.empty());
        fader.mouseWheelMove(mouseAt(fader, x0, juce::ModifierKeys()), wheel);
        CHECK(steps == std::vector<std::pair<int, bool>>{{1, false}});
        wheel.deltaY = 3.0f * StripFader::kWheelNotch;
        fader.mouseWheelMove(mouseAt(fader, x0, juce::ModifierKeys()), wheel);
        CHECK(steps.size() == 2);
        // Half a notch up, then down: nothing until a whole notch down has come.
        steps.clear();
        wheel.deltaY = StripFader::kWheelNotch * 0.5f;
        fader.mouseWheelMove(mouseAt(fader, x0, juce::ModifierKeys()), wheel);
        wheel.deltaY = -StripFader::kWheelNotch * 0.5f;
        fader.mouseWheelMove(mouseAt(fader, x0, juce::ModifierKeys()), wheel);
        CHECK(steps.empty());
        fader.mouseWheelMove(mouseAt(fader, x0, juce::ModifierKeys()), wheel);
        CHECK(steps == std::vector<std::pair<int, bool>>{{-1, false}});
        // A piece of a notch sideways (right is up) counts towards the same notch.
        steps.clear();
        wheel.deltaY = StripFader::kWheelNotch * 0.75f;
        fader.mouseWheelMove(mouseAt(fader, x0, juce::ModifierKeys()), wheel);
        wheel.deltaY = 0.0f;
        wheel.deltaX = -StripFader::kWheelNotch * 0.25f;
        fader.mouseWheelMove(mouseAt(fader, x0, juce::ModifierKeys()), wheel);
        wheel.deltaX = 0.0f;
        CHECK(steps == std::vector<std::pair<int, bool>>{{1, false}});
    }
    else
    {
        // Each event of a notched wheel is one notch here, however small its delta (a Mac's slow line).
        steps.clear();
        wheel.deltaY = notch * 0.25f;
        fader.mouseWheelMove(mouseAt(fader, x0, juce::ModifierKeys()), wheel);
        CHECK(steps == std::vector<std::pair<int, bool>>{{1, false}});
    }
    wheel.deltaY = 0.0f;

    // A trackpad's smooth scroll is many small deltas: a step for each notch's worth of them, so a swipe does not run
    // through the grid; its momentum after the fingers leave moves nothing.
    steps.clear();
    wheel.isSmooth = true;
    for (int i = 0; i < 20; ++i)
    {
        wheel.deltaY = 0.01f;
        fader.mouseWheelMove(mouseAt(fader, x0, juce::ModifierKeys()), wheel);
    }
    CHECK(steps.size() == 1);
    CHECK((steps.empty() || steps.front() == std::pair<int, bool>{1, false}));
    wheel.isInertial = true;
    for (int i = 0; i < 50; ++i)
        fader.mouseWheelMove(mouseAt(fader, x0, juce::ModifierKeys()), wheel);
    CHECK(steps.size() == 1);
    wheel.isSmooth = false;
    wheel.isInertial = false;

    // While a drag is under way the wheel is ignored.
    steps.clear();
    fader.mouseDown(mouseAt(fader, fader.xForPercent(2.0), left));
    wheel.deltaY = notch;
    fader.mouseWheelMove(mouseAt(fader, x0, juce::ModifierKeys()), wheel);
    fader.mouseUp(mouseAt(fader, fader.xForPercent(2.0), left));
    CHECK(steps.empty());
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

TEST_CASE("editor: MS1's most crowded lines and both sticky notes show whole on every tab", "[deck][editor]")
{
    // 8.8: the standing export line and the sticky notes are among the states that "must be impossible to miss". The
    // most MS1 shows at once is four lines in TAPE and both notes. In the tabbed window the four lines have three
    // places: the footer's status says what the Deck is doing while the tape plays and what FL's tempo must be
    // otherwise; the export line is, in short, the sentence beside PRINT ON EXPORT on Speed and on Print; and the
    // standing warning and the automated-speed line stand in the footer, over the two notes, on every tab. The footer
    // grows over the tab for them, so the sentence is checked where the footer does not reach it: at the top of Print.
    // Each of TAPE's first lines is tried: slower, faster with nothing banked, faster from a bank, and on a track.
    const juce::ScopedJuceInitialiser_GUI juce;
    Deck deck;
    TestPlayHead head;
    deck.prepare(head);
    auto editor = deck.openEditor();
    const Tab tabs[] = {Tab::Speed, Tab::Live, Tab::Print, Tab::Settings};
    juce::Label* const said = labelOn(*editor, Tab::Speed, "arm.sentence");
    REQUIRE(said != nullptr);
    auto* const saidOnPrint = dynamic_cast<juce::Label*>(editor->printPanel().findChildWithID("arm.sentence"));
    REQUIRE(saidOnPrint != nullptr);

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
        const view::Inputs in = crowded(c.host, c.result, c.state, c.placement);
        const view::View v = view::makeView(in);
        REQUIRE(v.lines.size() == 4);
        REQUIRE(v.notes.size() == 2);
        REQUIRE(v.warnings.size() == 2);
        REQUIRE_FALSE(v.statusDetail.empty());
        REQUIRE_FALSE(v.exportShort.empty());
        for (const Tab tab : tabs)
        {
            INFO("on tab " << static_cast<int>(tab));
            editor->selectTab(tab);
            editor->showInputs(in);
            CHECK(editor->footer().badgeLabel().getText() == juce::String(v.badge));
            CHECK(editor->stateLabel().getText() == juce::String(v.statusDetail));
            checkFooter(*editor, 2, 2);
        }
        // The export line's sentence beside PRINT ON EXPORT: whole on Speed, and on Print whole and clear of the footer.
        editor->selectTab(Tab::Speed);
        INFO("the sentence on Speed at " << said->getBounds().toString().toStdString() << ", drawn as '"
                                         << drawnText(*said).toStdString() << "'");
        CHECK(said->isVisible());
        CHECK(said->getText() == juce::String(v.exportShort));
        CHECK(withoutSpaces(drawnText(*said)) == withoutSpaces(said->getText()));
        editor->selectTab(Tab::Print);
        const auto onPrint = editor->getLocalArea(saidOnPrint->getParentComponent(), saidOnPrint->getBounds());
        INFO("the sentence on Print at " << onPrint.toString().toStdString() << ", drawn as '"
                                         << drawnText(*saidOnPrint).toStdString() << "', the footer from "
                                         << editor->footer().getY());
        CHECK(saidOnPrint->isVisible());
        CHECK(editor->printPanel().isVisible());
        CHECK(saidOnPrint->getText() == juce::String(v.exportShort));
        CHECK(withoutSpaces(drawnText(*saidOnPrint)) == withoutSpaces(saidOnPrint->getText()));
        CHECK(onPrint.getBottom() <= editor->footer().getY());
    }

    // THRU at the new tempo with both notes: the Inspector's line is the status, on as many rows as it needs.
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
    REQUIRE(v.warnings.empty());
    REQUIRE(v.statusDetail == v.lines.front().text);
    for (const Tab tab : tabs)
    {
        INFO("the Inspector on tab " << static_cast<int>(tab));
        editor->selectTab(tab);
        editor->showInputs(inspector);
        juce::Label& status = editor->stateLabel();
        CHECK(status.getText() == juce::String(v.statusDetail));
        checkFooter(*editor, 0, 2);
        const bool longer = juce::GlyphArrangement::getStringWidth(status.getFont(), status.getText())
                            > static_cast<float>(Editor::kWidth - 2 * Editor::kMargin);
        CHECK(longer);
        CHECK(status.getHeight() >= (longer ? 2 : 1) * StatusFooter::kTextRow);
        CHECK(withoutSpaces(drawnText(status)) == withoutSpaces(status.getText()));
    }
}

TEST_CASE("editor: a long instruction line gives up its second row before a note is pushed out", "[deck][editor]")
{
    const juce::ScopedJuceInitialiser_GUI juce;
    // The lines view on its own, in a place with a height it cannot choose: a line longer than the view is wide.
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
    // 6.2's hint after a tempo step in TAPE, and 8.8's "the host sends no tempo", at once, on the Speed tab: the manual
    // tempo is typed while TAPE has a speed. The hint must keep the place it has with a host tempo, at full size, so
    // its key words "applies both" are read, and the note must show whole, over the hint, where nothing else is.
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
}

TEST_CASE("editor: the window follows the processor through the MS1 checklist's states", "[deck][editor][snapshot]")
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
    editor->applyEdit(view::typeResult(in(), "150"));
    editor->applyEdit(view::typeKey(in(), "A min"));
    editor->applyEdit(view::typeProject(in(), "beat"));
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
    snapshots(*editor, Tab::Settings, "60-live-thru-hz432-range16");
    snapshots(*editor, Tab::Speed, "60-live-thru-hz432-range16");
    CHECK(editor->currentView().totals.cents == "-31.77");
    CHECK(editor->currentView().faderHighText == "+16");

    // Checklist 4: TAPE at RESULT 160 with FL at 150: STARVED, the fader's upper part shaded.
    head.bpm = 150.0;
    REQUIRE(waitFor([&] { return deck.status().block.hostBpm == 150.0; }, 2000));
    editor->applyEdit(view::chooseRange(in(), 2));
    editor->applyEdit(view::typeResult(in(), "160"));
    editor->pressMode(DeckMode::Tape);
    REQUIRE(waitFor([&] { return deck.status().block.ringReady == 1 && deck.engine() == EngineState::Starved; }, 15000));
    editor->refresh();
    CHECK(editor->currentView().state == "1.00x (STARVED) - nothing banked");
    CHECK(editor->currentView().shadeTo > editor->currentView().shadeFrom);
    CHECK(editor->footer().badgeLabel().getText() == "1.00x (STARVED)");

    // Checklist 3: a slow-down: BEHIND grows with true varispeed. RESULT 100 at 150 so the lag grows 1/3 s per second.
    editor->applyEdit(view::typeResult(in(), "100"));
    REQUIRE(waitFor([&] { return deck.engine() == EngineState::Behind && deck.status().block.lag >= 1.0 * kRate; }, 15000));
    editor->refresh();
    CHECK(editor->currentView().state.starts_with("BEHIND "));
    CHECK(editor->currentView().badge == "TRUE VARISPEED");
    CHECK(editor->footer().badgeLabel().getText() == "TRUE VARISPEED");
    CHECK(editor->stateLabel().getText().startsWith("BEHIND "));

    // 6.2: a host tempo step while TAPE has a speed. With SOURCE on "= host", RESULT follows FL's tempo and the window
    // says so; with a typed SOURCE (an unsynced track) RESULT stays, and in both cases the hint says that changing FL's
    // tempo and the Deck's speed at the same time applies both.
    {
        const juce::String both = "Changing FL's tempo and the Deck's speed at the same time applies both";
        head.bpm = 152.0;
        REQUIRE(waitFor([&] { return deck.status().block.hostBpm == 152.0; }, 2000));
        snapshots(*editor, Tab::Speed, "61-live-tape-tempo-step-hint");
        const juce::String held = units::formatCents(deck.processor->settings().speedCents);
        CHECK(editor->hintText() == "RESULT follows FL's tempo; speed held at " + held + " c. " + both);
        CHECK(withoutSpaces(drawnText(editor->hintLabel())) == withoutSpaces(editor->hintText()));

        editor->applyEdit(view::typeSource(in(), "128"));
        head.bpm = 150.0;
        REQUIRE(waitFor([&] { return deck.status().block.hostBpm == 150.0; }, 2000));
        editor->refresh();
        CHECK(editor->hintText() == both);
        editor->applyEdit(view::sourceEqualsHost(in()));
        CHECK(editor->hintText().isEmpty());
    }

    // Speed back to 0: HOLDING with Return.
    editor->applyEdit(view::faderReset(in()));
    REQUIRE(waitFor([&] { return deck.engine() == EngineState::Holding; }, 15000));
    editor->refresh();
    CHECK(editor->currentView().state.starts_with("HOLDING "));
    CHECK(editor->currentView().returnEnabled);

    // Return: LOCKED.
    deck.processor->requestReturn();
    REQUIRE(waitFor([&] { return deck.engine() == EngineState::Locked; }, 15000));
    editor->refresh();
    CHECK(editor->currentView().state.starts_with("LOCKED"));

    // Checklist 5: Stop: STOPPED: 1.00x.
    head.playing = false;
    REQUIRE(waitFor([&] { return deck.engine() == EngineState::Stopped; }, 15000));
    editor->refresh();
    CHECK(editor->currentView().badge == "STOPPED: 1.00x");
    CHECK(editor->footer().badgeLabel().getText() == "STOPPED: 1.00x");
    head.playing = true;

    // On a track: the drift line, with a slow-down.
    editor->applyEdit(view::choosePlacement(in(), PlacementSetting::Track));
    editor->applyEdit(view::typeResult(in(), "140"));
    // Past the glide, so "ring full in" reads the speed's own rate rather than a moment of the glide (7.3).
    REQUIRE(waitFor([&] { return deck.engine() == EngineState::Behind
                                 && std::abs(deck.status().block.requestedRate - 140.0 / 150.0) < 1e-6; },
                    15000));
    snapshots(*editor, Tab::Live, "62-live-tape-on-a-track");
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
    editor->selectTab(Tab::Settings);  // where the switch is
    editor->pressTempoRef(true);
    REQUIRE(editor->questionBox().isAsking());
    snapshots(*editor, Tab::Settings, "63-live-flip-question");
    editor->questionBox().answer(0);  // "Yes": FL is already at the new tempo
    editor->applyEdit(view::typeOriginal(in(), "125"));
    editor->applyEdit(view::chooseSnap(in(), DeckSettings::Snap::Semitone));
    CHECK(editor->currentView().totals.cents == "+196.20");
    editor->applyEdit(view::chooseSnap(in(), DeckSettings::Snap::Off));
    editor->pressTempoRef(false);

    // No host tempo (8.8): HOST [120.000] MANUAL.
    head.hasTempo = false;
    REQUIRE(waitFor([&] { return deck.status().block.hostTempoValid == 0; }, 2000));
    editor->refresh();
    CHECK(editor->currentView().leftTag == "MANUAL");
    CHECK(editor->tempoNoteLabel().getText() == "the host sends no tempo");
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
        snapshots(*editor, Tab::Print, "64-live-print-tile");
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
        again->refresh();
        CHECK(again->currentView().resume == "TAPE +196.20 c: resume");
        CHECK_FALSE(again->currentView().tape);
    }
}
