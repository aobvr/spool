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
#include <vector>

namespace spool::deck
{
    class Processor;

    // The window's tabs, in the order of the top bar.
    enum class Tab
    {
        Speed,     // the two tempos, the readings, the key, STEP, the speed ruler, PRINT ON EXPORT
        Live,      // the corridor, the lookahead, the loop, the tape's buttons, the gestures (TAPE)
        Print,     // the print panel
        Settings,  // what is set once and left
    };

    // The Spool Deck window (DESIGN 8.1, 8.4, 8.5, 8.7, 8.8, 9.1; PLAN T1.10, T3.07), in the style of the user's
    // website aobvr.com (docs/design/deck-style.md), laid out in tabs (docs/design/deck-layout.md): a fixed 720 x 430
    // window with a top bar, one of four tabs under it, and a status footer.
    //   - the top bar: the "spool." wordmark, the identity of a development build, the tabs, and the mode pills
    //     THRU / TAPE;
    //   - Speed: SOURCE (= host, or typed) -> RESULT, or ORIGINAL -> HOST at the new tempo, the result large, with
    //     their labels over them and MANUAL when the host sends no tempo or "manual" is forced; beside them the note
    //     "the host sends no tempo" and the hint after an edit or a tempo step; the total as four readings; the key
    //     with the sounding key; STEP under them: the snap's grid (1 %, semitone, key) and the step buttons - and +,
    //     each with where it goes or why it cannot in its tooltip, and the nearest landing at the right of that line;
    //     the SPEED fader as a ruler with a silver square for its thumb, shaded where the engine cannot honour it now,
    //     a notch of the wheel over it one step, and under it TAPE's bank or, with FL at the new tempo, how to keep the
    //     project's tempo; PRINT ON EXPORT (the Print tab's switch) with what an export writes;
    //   - Live (TAPE): the corridor, the ring as a ruler from the newest input to its length with the banked part, one
    //     loop's span and the read head; the lookahead with what it buys; the loop control (auto, off, typed bars);
    //     Re-prime, hold to hear live and Return; the gesture buttons STOP (a switch), DIP, BEND (held, - or +) and
    //     RETURN, each a host parameter. In THRU the controls stay where they are, disabled;
    //   - Print: the print panel (PrintPanel.h), which fills the tab;
    //   - Settings: the "FL is at" switch, which asks its question when flipped to "the new tempo" and keeps the total
    //     when flipped back; the source tempo's buttons; the placement; the glide; the key names; the monitor
    //     trim; the Hz pair with its presets; the key's tuning; the ring's size; "reopen in TAPE" (6.14 restoreTape);
    //     the lookahead's report switch; TAPE's live output peak; the fader's ranges with the latency after them; the
    //     print's export role and its format (the print panel's controls, placed here) with the version after them;
    //   - the footer: the badge and the status beside it (the corridor state with its numbers while the tape plays;
    //     the guide otherwise, under the badge when it is long, with what the state says after its badge, such as
    //     LOOP NOT REPEATING, beside the badge), the resume button after reopening a TAPE save, a hint made on a tab
    //     without a hint line, then the standing export warning, the automated-speed line, PRINT INCOMPLETE (or a
    //     print that failed) and the sticky notes, each whole. It grows over the tab when it has more to say; the
    //     tab's controls never move. Speed, Live and Settings end above a footer of up to 116 px (a stopped TAPE's
    //     guide with the standing warning takes 114), and on Print the list of tiles gives the footer the room
    //     (PrintPanel::setShownHeight). A taller footer (several sticky notes at once) covers the tab's last rows,
    //     each whole: a row its top edge would cut through is covered as well (RowCover).
    // One left edge and one right edge: what a tab writes, heads or outlines starts on the left margin, where the
    // wordmark and the footer start, and what reaches the right ends on the right margin, where the mode pills and
    // the footer's line end. A number that reads as text (the left tempo, the readings) has its first digit on the
    // margin, and its box, which shows only under the mouse, reaches kNumberHang px beyond. A ruler's line is inset by
    // half its thumb, so the thumb stops on the margins, and its heading and end labels stand on them. The controls
    // after the headings of Live and Settings are a column of their own.
    // Every control lives on one tab; the top bar and the footer are the same on all four. The tab chosen stays with
    // the instance while it lives (Processor::editorTab) and is not saved. DESIGN 8.7 draws each tab and lists the
    // controls; tests/tab_layout_test.cpp checks the layout and draws every state 8.7 and 8.8 name, on its tab, to
    // <build>/snapshots.
    //
    // All rules are in the view-model (DeckViewModel.h); the window draws views and applies edits to the processor.
    // It polls the processor at 30 Hz from the message thread and never touches the audio thread. Its constructor
    // reads the settings file (the key notation) and writes nothing (11.4 rule 8).
    class Editor final : public juce::AudioProcessorEditor,
                         private juce::Timer
    {
    public:
        // Fixed.
        static constexpr int kWidth = 720;
        static constexpr int kHeight = 430;
        static constexpr int kMargin = 28;
        static constexpr int kTopBar = 56;
        // How far the box of a number that reads as text reaches into the left margin, so that its first digit stands
        // on the margin.
        static constexpr int kNumberHang = common::ui::TotalRow::kReadingInset;

        explicit Editor(Processor& processor);
        ~Editor() override;

        void paint(juce::Graphics& g) override;
        void paintOverChildren(juce::Graphics& g) override;
        void resized() override;

        // ---- the tabs ----

        // Shows a tab. What the tab being left was in the middle of is finished first: a text being typed is taken, as
        // when its field loses the focus, and hear live or a bend held on Live lets go. A question stays up.
        void selectTab(Tab tab);
        [[nodiscard]] Tab currentTab() const noexcept { return tab; }
        [[nodiscard]] TabBar& tabBar() noexcept { return tabs; }
        [[nodiscard]] StatusFooter& footer() noexcept { return statusFooter; }
        // PRINT ON EXPORT on the Speed tab: the Print tab's switch, with its words and its state.
        [[nodiscard]] juce::Button& armOnSpeed() noexcept { return armSpeed; }
        // Where a tab's controls go: between the top bar and the top of the footer when it holds its status row alone.
        [[nodiscard]] juce::Rectangle<int> bodyArea() const noexcept;
        // Every part that lives on a tab, and the parts of the top bar and the footer. Each part of the window is in
        // exactly one of these lists (but the question box, which is over everything).
        [[nodiscard]] std::vector<juce::Component*> controlsOn(Tab tab);
        [[nodiscard]] std::vector<juce::Component*> controlsAlways();

        // ---- for the window's tests and snapshots ----

        // Reads the processor and updates every part now, as the timer does.
        void refresh();
        // Shows the window as these inputs make it, without reading the processor (snapshots of states a test sets up).
        void showInputs(const view::Inputs& inputs);
        [[nodiscard]] const view::View& currentView() const noexcept { return current; }
        [[nodiscard]] common::ui::QuestionBox& questionBox() noexcept { return question; }
        [[nodiscard]] PrintPanel& printPanel() noexcept { return print; }
        // The footer's warnings and sticky notes.
        [[nodiscard]] LinesView& linesView() noexcept { return statusFooter.notesView(); }
        [[nodiscard]] CorridorMeter& corridorMeter() noexcept { return corridor; }
        [[nodiscard]] juce::String hintText() const { return hint.getText(); }
        // The Speed tab's hint and its "the host sends no tempo" note as laid out, and the footer's status detail.
        [[nodiscard]] juce::Label& hintLabel() noexcept { return hint; }
        [[nodiscard]] juce::Label& tempoNoteLabel() noexcept { return tempoNote; }
        [[nodiscard]] juce::Label& stateLabel() noexcept { return statusFooter.detailLabel(); }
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
        void showTab();
        void mirrorArm();
        void hintToFooter();
        void measureSpeed();
        void layoutTopBar();
        void layoutSpeed();
        void layoutBpmRow();
        void layoutStep();
        void layoutAdvice();
        void layoutArmRow();
        void layoutLive();
        void layoutSettings();
        void layoutPrintRow();
        void layoutReadouts();
        void layoutFooter();
        void layoutCover();
        // What the tab shows, as rows that are seen whole or not at all, in the window.
        [[nodiscard]] std::vector<juce::Rectangle<int>> rowsShown();

        Processor& processor;
        // First in, last out: the fonts and the grain every part below draws with (deck-style.md).
        common::ui::StyleUse styleUse{style::fontFiles()};
        common::ui::StripLookAndFeel lookAndFeel;  // before the children: they use it until the end
        view::WindowState window;
        view::View current;
        Tab tab = Tab::Speed;

        // ---- the top bar ----
        juce::Label identity;
        TabBar tabs{{"Speed", "Live", "Print", "Settings"}};
        common::ui::ChoiceButtons mode{{"THRU", "TAPE"}, 13.5f};

        // ---- Speed ----
        common::ui::Caption leftLabel;
        juce::Label leftTag;
        common::ui::Caption rightLabel;
        juce::Label rightTag;
        common::ui::ValueField left;
        common::ui::Caption arrow{"->"};
        common::ui::ValueField right;
        common::ui::Caption bpmCaption{"BPM", 12.0f, true};
        juce::Label tempoNote;
        juce::Label hint;
        common::ui::TotalRow total{"", common::ui::TotalRow::Parts::Readings};
        common::KeyView key{common::KeyView::Layout::Compact};
        juce::Label keyAdvice;  // the nearest landing, at the right of STEP's line
        common::ui::Caption stepCaption{"Step", 12.0f, true};  // as KEY, the heading over it
        common::ui::ChoiceButtons step{{"1 %", "semitone", "key"}, 12.5f};  // the snap's grid: OFF, SEMITONE, KEY
        StepButton stepDown{"-"};
        StepButton stepUp{"+"};
        common::ui::FaderRow fader{"SPEED", common::ui::FaderRow::Parts::Fader};
        juce::TextButton armSpeed;
        juce::Label armSentence;

        // ---- Live ----
        CorridorMeter corridor;
        common::ui::Caption lookaheadCaption{"Lookahead", 10.5f, true};
        common::ui::ValueField lookahead;
        common::ui::Caption lookaheadUnit{"s"};
        juce::Label lookaheadNote;
        common::ui::Caption loopCaption{"Loop", 10.5f, true};
        common::ui::ChoiceButtons loop{{"auto", "off", "typed"}, 12.5f};
        common::ui::ValueField loopBars;
        common::ui::Caption loopBarsUnit{"bars"};
        common::ui::Caption tapeCaption{"Tape", 10.5f, true};
        juce::TextButton reprime{"Re-prime"};
        HoldButton hearLive{"hold: hear live"};
        juce::TextButton returnButton{"Return"};
        common::ui::Caption gesturesCaption{"Gestures", 10.5f, true};
        juce::TextButton stopGesture;
        juce::TextButton dipGesture;
        BendButton bendGesture;
        juce::TextButton returnGesture;
        juce::Label liveNote;

        // ---- Settings: the left column ----
        common::ui::Caption flIsAt{"FL is at", 10.5f, true};
        common::ui::ChoiceButtons tempoRef{{"the original tempo", "the new tempo"}, 12.5f};
        common::ui::Caption sourceCaption{"Source BPM", 10.5f, true};
        juce::TextButton equalsHost{"= host"};
        juce::TextButton manual{"manual"};
        juce::TextButton half{"/2"};
        juce::TextButton twice{"x2"};
        common::ui::Caption placementCaption{"Placement", 10.5f, true};
        common::ui::ChoiceButtons placementButtons{{"auto", "Master", "track"}, 12.5f};
        juce::Label placement;
        common::ui::Caption glideCaption{"Glide", 10.5f, true};
        common::ui::ValueField glide;
        common::ui::Caption glideUnit{"ms"};
        common::ui::Caption notationCaption{"Key names", 10.5f, true};
        common::ui::ChoiceButtons notation{{"A min", "8A"}, 12.5f};
        common::ui::Caption trimCaption{"Trim", 10.5f, true};
        common::ui::ChoiceButtons trim{{"0", "-1", "-3", "-6"}, 12.5f};
        common::ui::Caption trimUnit{"dB"};

        // ---- Settings: the right column ----
        common::ui::Caption tuningHzCaption{"Tuning Hz", 10.5f, true};
        common::ui::TotalRow tuningHz{"", common::ui::TotalRow::Parts::Tuning};
        common::ui::Caption tuningKeyCaption{"Key tuning", 10.5f, true};
        common::KeyView tuningKey{common::KeyView::Layout::Tuning};
        common::ui::Caption ringCaption{"Ring", 10.5f, true};
        common::ui::ValueField ring;
        common::ui::Caption ringUnit{"s"};
        common::ui::Caption reopenCaption{"On reopen", 10.5f, true};
        juce::TextButton restoreTape{"reopen in TAPE"};
        common::ui::Caption reportCaption{"Lookahead", 10.5f, true};
        juce::TextButton reportLookahead{"report to host"};
        common::ui::Caption peakCaption{"Output peak", 10.5f, true};
        juce::Label outputPeak;

        // ---- Settings: over both columns ----
        common::ui::Caption rangeCaption{"Range", 10.5f, true};
        common::ui::FaderRow ranges{"SPEED", common::ui::FaderRow::Parts::Ranges};
        common::ui::Caption printCaption{"Print", 10.5f, true};  // the row of the print panel's role and format
        common::ui::Caption printsFor{"Prints for", 10.5f, true};
        juce::Label latency;
        juce::Label version;

        // ---- Print, the footer and what is over everything ----
        common::ui::QuestionBox question;  // before the print panel, which asks its questions in it
        PrintPanel print;
        RowCover cover;  // over the rows the footer's top would cut through; behind the footer
        StatusFooter statusFooter;
        juce::TextButton resume;  // over the footer's status row, at the right
        juce::TooltipWindow tooltips{this, 700};

        // Window state.
        bool dragging = false;
        double lastHostBpm = 0.0;
        std::optional<double> hintClearsAtBpm;
        juce::uint32 hintUntil = 0;
        common::strip::Tone hintTone = common::strip::Tone::Hint;
        float heldPeak = 0.0f;
        juce::uint32 peakHoldUntil = 0;
        // The Speed tab's BPM row, measured once from the faces (measureSpeed): the left number's box and its top on
        // the large number's baseline, where the right number and the hint start with numbers of the usual width, and
        // the top of "BPM" on that baseline.
        int leftNumberWidth = 0;
        int leftNumberTop = 0;
        int rightNumberLeft = 0;
        int bpmCaptionTop = 0;
        int hintLeft = 0;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(Editor)
    };
}
