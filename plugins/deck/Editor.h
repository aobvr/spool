#pragma once

#include "DeckStyle.h"
#include "DeckViewModel.h"
#include "EditorParts.h"
#include "PrintPanel.h"

#include "common/KeyView.h"
#include "common/StripControls.h"
#include "common/StripRows.h"
#include "common/Style.h"

#include <juce_audio_processors/juce_audio_processors.h>

#include <optional>
#include <string>

namespace spool::deck
{
    class Processor;

    // The Spool Deck window (DESIGN 8.1, 8.4, 8.5, 8.7, 8.8, 9.1; PLAN T1.10, T3.07), in the style of the user's
    // website aobvr.com (docs/design/deck-style.md):
    //   - the header: the "spool." wordmark, the mode pills THRU / TAPE, "reopen in TAPE" (6.14 restoreTape), the badge,
    //     the corridor state with its numbers on the status line, the resume button after reopening a TAPE save, and
    //     the latency in samples and ms;
    //   - the "FL is at" switch, which asks its question when flipped to "the new tempo" and keeps the total when
    //     flipped back, the note "the host sends no tempo" beside it when that is so, and the placement;
    //   - the BPM row: SOURCE (= host, or typed) -> RESULT, or ORIGINAL -> HOST at the new tempo; MANUAL when the host
    //     sends no tempo or "manual" is forced; then the hint after an edit or a tempo step;
    //   - the TOTAL row with the Hz pair and its presets, and the KEY row;
    //   - the SPEED fader as a ruler with a silver square for its thumb, shaded where the engine cannot honour it now,
    //     the ranges, snap, glide, the key names, TAPE's live output peak and the monitor trim;
    //   - the corridor (TAPE): the ring as a ruler from the newest input to its length, the banked part, one loop's
    //     span, the read head (a silver square) with its lag or age and the bar being heard against FL's; the ring's
    //     size; the lookahead with what it buys and its report switch; Re-prime, hold to hear live and Return; the loop
    //     control (auto, off, typed bars);
    //   - the gesture buttons: STOP (a switch), DIP, BEND (held, - or +) and RETURN, each a host parameter;
    //   - the PRINT panel (PrintPanel.h);
    //   - the instruction lines, placement-aware, with the standing export warning and the sticky notes.
    // In THRU the corridor and the gestures collapse to one line.
    //
    // All rules are in the view-model (DeckViewModel.h); the window draws views and applies edits to the processor.
    // It polls the processor at 30 Hz from the message thread and never touches the audio thread. Its constructor
    // reads the settings file (the key notation) and writes nothing (11.4 rule 8).
    class Editor final : public juce::AudioProcessorEditor,
                         private juce::Timer
    {
    public:
        // Fixed. The height leaves the instruction lines room for the most crowded case: four lines and the four sticky
        // notes (8.8; LinesView::kMostLines, kMaxNotes).
        static constexpr int kWidth = 1280;
        static constexpr int kHeight = 1036;

        explicit Editor(Processor& processor);
        ~Editor() override;

        void paint(juce::Graphics& g) override;
        void paintOverChildren(juce::Graphics& g) override;
        void resized() override;

        // ---- for the window's tests and snapshots ----

        // Reads the processor and updates every part now, as the timer does.
        void refresh();
        // Shows the window as these inputs make it, without reading the processor (snapshots of states a test sets up).
        void showInputs(const view::Inputs& inputs);
        [[nodiscard]] const view::View& currentView() const noexcept { return current; }
        [[nodiscard]] common::ui::QuestionBox& questionBox() noexcept { return question; }
        [[nodiscard]] PrintPanel& printPanel() noexcept { return print; }
        [[nodiscard]] LinesView& linesView() noexcept { return lines; }
        [[nodiscard]] CorridorMeter& corridorMeter() noexcept { return corridor; }
        [[nodiscard]] juce::String hintText() const { return hint.getText(); }
        // The hint and the "the host sends no tempo" note as laid out, for the window tests.
        [[nodiscard]] juce::Label& hintLabel() noexcept { return hint; }
        [[nodiscard]] juce::Label& tempoNoteLabel() noexcept { return tempoNote; }
        [[nodiscard]] juce::Label& stateLabel() noexcept { return state; }
        // The window's own actions, as the buttons do them.
        void pressMode(DeckMode mode);
        void pressTempoRef(bool newTempo);
        void applyEdit(const view::Edit& edit);
        void setNotation(keys::Notation notation);
        void holdHearLive(bool held);
        [[nodiscard]] view::Inputs inputs() const;
        // The gesture and corridor controls, for the tests' clicks.
        [[nodiscard]] juce::Button& stopButton() noexcept { return stopGesture; }
        [[nodiscard]] juce::Button& dipButton() noexcept { return dipGesture; }
        [[nodiscard]] juce::Button& returnGestureButton() noexcept { return returnGesture; }
        [[nodiscard]] juce::Button& hearLiveButton() noexcept { return hearLive; }
        [[nodiscard]] juce::Button& reprimeButton() noexcept { return reprime; }
        [[nodiscard]] BendButton& bendButton() noexcept { return bendGesture; }
        // The "reopen in TAPE" pill and the monitor trim's pills, for the tests' clicks.
        [[nodiscard]] juce::Button& restoreTapeButton() noexcept { return restoreTape; }
        [[nodiscard]] common::ui::ChoiceButtons& trimButtons() noexcept { return trim; }

        // Editors alive in this process (the window's tests check none outlive their processor).
        [[nodiscard]] static int liveEditors() noexcept;

    private:
        void timerCallback() override;
        void update(const view::View& v);
        void showHint(const std::string& text, common::strip::Tone tone, std::optional<double> clearsAtBpm, int milliseconds);
        void askFlip();
        void layoutHeader(juce::Rectangle<int> area);
        void layoutBpmRow(juce::Rectangle<int> area);
        void layoutCorridor(juce::Rectangle<int> area);
        void layoutGestures(juce::Rectangle<int> area);

        Processor& processor;
        // First in, last out: the fonts and the grain every part below draws with (deck-style.md).
        common::ui::StyleUse styleUse{style::fontFiles()};
        common::ui::StripLookAndFeel lookAndFeel;  // before the children: they use it until the end
        view::WindowState window;
        view::View current;

        // Header.
        juce::Label identity;
        common::ui::ChoiceButtons mode{{"THRU", "TAPE"}, 13.5f};
        juce::TextButton restoreTape{"reopen in TAPE"};
        juce::Label badge;
        juce::TextButton resume;
        juce::Label state;
        juce::Label latency;

        // "FL is at" and placement.
        common::ui::Caption flIsAt{"FL is at", 12.0f, true};
        common::ui::ChoiceButtons tempoRef{{"the original tempo", "the new tempo"}, 13.0f};
        juce::Label hint;
        common::ui::Caption placementCaption{"placement"};
        juce::Label placement;
        common::ui::ChoiceButtons placementButtons{{"auto", "Master", "track"}, 12.5f};

        // The BPM row.
        common::ui::Caption bpmCaption{"BPM", 12.0f, true};
        common::ui::Caption leftLabel;
        common::ui::ValueField left;
        juce::TextButton equalsHost{"= host"};
        juce::TextButton half{"/2"};
        juce::TextButton twice{"x2"};
        juce::TextButton manual{"manual"};
        common::ui::Caption arrow{"->"};
        common::ui::Caption rightLabel;
        common::ui::ValueField right;
        juce::Label tempoNote;

        // The strip.
        common::ui::TotalRow total;
        common::KeyView key;
        common::ui::FaderRow fader{"SPEED"};
        common::ui::SnapRow snap;
        common::ui::Caption notationCaption{"key names"};
        common::ui::ChoiceButtons notation{{"A min", "8A"}, 12.5f};
        juce::Label outputPeak;
        common::ui::Caption trimCaption{"trim"};
        common::ui::ChoiceButtons trim{{"0", "-1", "-3", "-6"}, 12.5f};
        common::ui::Caption trimUnit{"dB"};

        // The corridor (TAPE).
        CorridorMeter corridor;
        common::ui::Caption ringCaption{"ring"};
        common::ui::ValueField ring;
        common::ui::Caption ringUnit{"s"};
        common::ui::Caption lookaheadCaption{"lookahead", 12.0f, true};
        common::ui::ValueField lookahead;
        common::ui::Caption lookaheadUnit{"s"};
        juce::TextButton reportLookahead{"report to host"};
        juce::Label lookaheadNote;
        juce::TextButton reprime{"Re-prime"};
        HoldButton hearLive{"hold: hear live"};
        juce::TextButton returnButton{"Return"};
        common::ui::Caption loopCaption{"loop", 12.0f, true};
        common::ui::ChoiceButtons loop{{"auto", "off", "typed"}, 12.5f};
        common::ui::ValueField loopBars;
        common::ui::Caption loopBarsUnit{"bars"};

        // The gestures.
        common::ui::Caption gesturesCaption{"gestures", 12.0f, true};
        juce::TextButton stopGesture;
        juce::TextButton dipGesture;
        BendButton bendGesture;
        juce::TextButton returnGesture;
        juce::Label gestureNote;

        common::ui::QuestionBox question;  // before the print panel, which asks its questions in it
        PrintPanel print;
        LinesView lines;
        juce::TooltipWindow tooltips{this, 700};

        // Window state.
        bool dragging = false;
        double lastHostBpm = 0.0;
        std::optional<double> hintClearsAtBpm;
        juce::uint32 hintUntil = 0;
        float heldPeak = 0.0f;
        juce::uint32 peakHoldUntil = 0;
        juce::Rectangle<int> stripArea;
        juce::Rectangle<int> corridorArea;
        juce::Rectangle<int> gesturesArea;
        bool laidOutTape = false;  // the layout has TAPE's corridor and gestures open

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(Editor)
    };
}
