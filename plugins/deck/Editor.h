#pragma once

#include "DeckViewModel.h"
#include "EditorParts.h"
#include "PrintPanel.h"

#include "common/KeyView.h"
#include "common/StripControls.h"
#include "common/StripRows.h"

#include <juce_audio_processors/juce_audio_processors.h>

#include <optional>
#include <string>

namespace spool::deck
{
    class Processor;

    // The Spool Deck window for MS1 (DESIGN 8.1, 8.4, 8.5, 8.7, 8.8, 9.1; PLAN T1.10):
    //   - the mode buttons THRU / TAPE with the badge, the corridor state with its numbers, the resume button after
    //     reopening a TAPE save, and the latency in samples and ms;
    //   - the "FL is at" switch, which asks its question when flipped to "the new tempo" and keeps the total when
    //     flipped back, the note "the host sends no tempo" beside it when that is so, and the placement (from the track
    //     name, or the switch);
    //   - the BPM row: SOURCE (= host, or typed) -> RESULT, or ORIGINAL -> HOST at the new tempo; MANUAL when the host
    //     sends no tempo or "manual" is forced; then the hint after an edit or a tempo step, at the same width in every
    //     state;
    //   - the TOTAL row with the Hz pair and its presets, and the KEY row: the typed key and tuning, the sounding key
    //     with Camelot and A4, both neighbours with hysteresis, and the landing advice;
    //   - the SPEED fader, linear in percent in the 6, 8, 10, 16, WIDE and custom ranges, fine steps with Shift, a
    //     double-click back to 0, snap as input quantisation; glide; the live output peak;
    //   - the simple lag meter with Return (TAPE);
    //   - the PRINT panel (PrintPanel.h);
    //   - the instruction lines, placement-aware, with the standing export warning and the sticky notes.
    //
    // All rules are in the view-model (DeckViewModel.h); the window draws views and applies edits to the processor.
    // It polls the processor at 30 Hz from the message thread and never touches the audio thread. Its constructor
    // reads the settings file (the key notation) and writes nothing (11.4 rule 8).
    class Editor final : public juce::AudioProcessorEditor,
                         private juce::Timer
    {
    public:
        // Fixed. The height leaves the instruction lines room for MS1's most crowded case: four lines and both sticky
        // notes (8.8; LinesView::kMostLines).
        static constexpr int kWidth = 1120;
        static constexpr int kHeight = 756;

        explicit Editor(Processor& processor);
        ~Editor() override;

        void paint(juce::Graphics& g) override;
        void resized() override;

        // ---- for the window's tests and snapshots ----

        // Reads the processor and updates every part now, as the timer does.
        void refresh();
        [[nodiscard]] const view::View& currentView() const noexcept { return current; }
        [[nodiscard]] common::ui::QuestionBox& questionBox() noexcept { return question; }
        [[nodiscard]] PrintPanel& printPanel() noexcept { return print; }
        [[nodiscard]] LinesView& linesView() noexcept { return lines; }
        [[nodiscard]] juce::String hintText() const { return hint.getText(); }
        // The hint and the "the host sends no tempo" note as laid out, for the window tests.
        [[nodiscard]] juce::Label& hintLabel() noexcept { return hint; }
        [[nodiscard]] juce::Label& tempoNoteLabel() noexcept { return tempoNote; }
        // The window's own actions, as the buttons do them.
        void pressMode(DeckMode mode);
        void pressTempoRef(bool newTempo);
        void applyEdit(const view::Edit& edit);
        void setNotation(keys::Notation notation);
        [[nodiscard]] view::Inputs inputs() const;

        // Editors alive in this process (the window's tests check none outlive their processor).
        [[nodiscard]] static int liveEditors() noexcept;

    private:
        void timerCallback() override;
        void update(const view::View& v);
        void showHint(const std::string& text, common::strip::Tone tone, std::optional<double> clearsAtBpm, int milliseconds);
        void askFlip();
        void layoutHeader(juce::Rectangle<int> area);
        void layoutBpmRow(juce::Rectangle<int> area);

        Processor& processor;
        common::ui::StripLookAndFeel lookAndFeel;  // before the children: they use it until the end
        view::WindowState window;
        view::View current;

        // Header.
        juce::Label title;
        juce::Label identity;
        common::ui::Caption modeCaption{"mode"};
        common::ui::ChoiceButtons mode{{"THRU", "TAPE"}, 14.0f};
        juce::Label badge;
        juce::TextButton resume;
        juce::Label state;
        juce::Label latency;

        // "FL is at" and placement.
        common::ui::Caption flIsAt{"FL is at", 12.5f, true};
        common::ui::ChoiceButtons tempoRef{{"the original tempo", "the new tempo"}};
        juce::Label hint;
        common::ui::Caption placementCaption{"placement"};
        juce::Label placement;
        common::ui::ChoiceButtons placementButtons{{"auto", "Master", "track"}, 12.5f};

        // The BPM row.
        common::ui::Caption bpmCaption{"BPM", 12.5f, true};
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

        // The corridor.
        CorridorMeter corridor;
        juce::TextButton returnButton{"Return"};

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

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(Editor)
    };
}
