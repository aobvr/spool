#pragma once

#include "DeckViewModel.h"

#include "common/StripControls.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <array>
#include <cstdint>
#include <functional>
#include <vector>

namespace spool::deck
{
    // The corridor meter (DESIGN 6.6.3, 8.7, 8.8), drawn as the site's ruler (deck-style.md, "The axis motif"): the ring
    // from the newest input (left) back to its capacity, the banked part as a wash, one loop's span when one is known,
    // the read head as a silver square with its lag or age and the bar being heard against FL's beside it, and the
    // resting place. It turns to the warning colour with the state line (8.8). In THRU it collapses to one line.
    //
    // It keeps to its own sides, as the tab's rows do: the ruler's line is inset by half the read head's square and
    // no more, so the head at the newest input stops on the left side; the heading, the ruler's first label and
    // THRU's line start on the left side, and the ruler's last label ends on the right side.
    class CorridorMeter final : public juce::Component
    {
    public:
        struct Content
        {
            bool tape = false;
            double ringSeconds = 0.0;  // 0: no ring yet
            double headSeconds = 0.0;  // d
            double restSeconds = 0.0;  // d0
            double loopSeconds = 0.0;  // one loop; 0: none known
            juce::String text;         // "lag 2.30 s", "audio 2.30 s old"
            juce::String loopText;     // "one loop = 7.68 s"
            juce::String hearing;      // "hearing bar 37.2, FL at 38.4"
            juce::String note;         // under a starved head: "read head at the newest input: ..."
            juce::String thruText;     // the one line in THRU
            common::strip::Tone tone = common::strip::Tone::Normal;
        };

        // The ruler's line, from the top of the component, and how far it ends from the sides.
        static constexpr float kLineY = 34.0f;
        static constexpr float kSideInset = 6.0f;

        CorridorMeter();

        void setContent(const Content& content);
        [[nodiscard]] const Content& content() const noexcept { return shown; }

        void paint(juce::Graphics& g) override;

        // Geometry, public for the window's tests: the ruler's line, and where a time on the ring is drawn.
        [[nodiscard]] juce::Rectangle<float> barArea() const;
        [[nodiscard]] float xForSeconds(double seconds) const;
        // The read head's label as drawn (its text and area), for the tests.
        [[nodiscard]] juce::String headLabel() const;
        [[nodiscard]] juce::Rectangle<float> headLabelArea() const;

    private:
        Content shown;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(CorridorMeter)
    };

    // A pill that acts while it is held down, and lets go when it is released (hold to hear live, 6.6.6). It is drawn
    // silver while held.
    class HoldButton final : public juce::TextButton
    {
    public:
        explicit HoldButton(const juce::String& text);

        std::function<void(bool)> onHold;  // true when pressed, false when released

        [[nodiscard]] bool held() const noexcept { return isHeld; }

    protected:
        void buttonStateChanged() override;

    private:
        bool isHeld = false;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(HoldButton)
    };

    // A step button of the Speed tab's STEP row (8.5 "Steps", 8.7): `-` or `+`, one step for each click; holding it down
    // does not repeat. A click gives it the keyboard, as it does every pill, and then Up and Down step too, with Shift one
    // fine step. Every other key, and Up or Down with Ctrl, Alt or Cmd, goes on to the host: Space stays FL's.
    //
    // Its sign is drawn, not set in type: a typed minus is a short thin dash, weaker than the pills' words beside it.
    // Each bar is kSignLength by kSignWeight, centred, in the colour a pill's words have in its state.
    class StepButton final : public juce::TextButton
    {
    public:
        static constexpr float kSignLength = 10.0f;
        static constexpr float kSignWeight = 2.0f;

        explicit StepButton(const juce::String& text);

        std::function<void(int, bool)> onKey;  // +1 for Up, -1 for Down; true with Shift

        bool keyPressed(const juce::KeyPress& key) override;
        void paintButton(juce::Graphics& g, bool highlighted, bool down) override;

    private:
        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(StepButton)
    };

    // BEND (6.7, 8.7: "[ BEND -/+ 4 % ]"): one pill in two halves. Pressing the left half bends down, the right half up,
    // for as long as it is held; letting go brings the bend back to 0.
    class BendButton final : public juce::Component,
                             public juce::SettableTooltipClient
    {
    public:
        BendButton();

        void setLabel(const juce::String& text);
        [[nodiscard]] const juce::String& label() const noexcept { return text; }

        std::function<void(double)> onBend;  // -1 or +1 while held
        std::function<void()> onRelease;

        void paint(juce::Graphics& g) override;
        void mouseDown(const juce::MouseEvent& e) override;
        void mouseUp(const juce::MouseEvent& e) override;
        void enablementChanged() override { repaint(); }

        // The side being held: -1, +1, or 0.
        [[nodiscard]] int heldSide() const noexcept { return side; }
        // Presses a side as the mouse would (the tests).
        void press(int sideToPress);
        void release();

    private:
        juce::String text;
        int side = 0;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(BendButton)
    };

    // Lines of text, then the sticky notes of 8.8, each note with a button that dismisses it. In the footer of the
    // tabbed window (StatusFooter) the lines are the warnings: the standing export warning (6.8.4), the
    // automated-speed line, and PRINT INCOMPLETE or a print that failed. A long line or note wraps to two rows while
    // everything still fits; otherwise each keeps to one.
    class LinesView final : public juce::Component
    {
    public:
        // The sticky notes that can be up at once: two from MS1 (speed not rendered, late detection) and MS3's two after
        // an EFFECT render (slowed audio cut at the end, a speed-up starved).
        static constexpr int kMaxNotes = 4;
        // The most lines the view model makes at once (TAPE: what FL's tempo must be, the export line, the standing
        // warning and the automated-speed line).
        static constexpr int kMostLines = 4;

        // Rows of kRowHeight with kRowGap between them, the first kTop below the top edge; heightFor(n) is the height
        // that n one-row lines or notes take.
        static constexpr int kTop = 2;
        static constexpr int kRowHeight = 17;
        static constexpr int kRowGap = 2;
        [[nodiscard]] static constexpr int heightFor(int rows) noexcept
        {
            return rows <= 0 ? 0 : kTop + rows * kRowHeight + (rows - 1) * kRowGap;
        }

        LinesView();

        void setContent(const std::vector<view::Line>& lines, const std::vector<view::Note>& notes);

        std::function<void(std::uint32_t)> onDismiss;

        void paint(juce::Graphics& g) override;
        void resized() override;

        // The height the content takes in a view this wide, each long line or note on two rows; 0 with no content.
        [[nodiscard]] int heightNeeded(int width) const;

        // For the window's tests: the area of each line and note as placed, and of each dismiss button shown, in this
        // component's coordinates; and whether every line and note is drawn whole, none squeezed or cut short.
        [[nodiscard]] std::vector<juce::Rectangle<int>> placedAreas() const;
        [[nodiscard]] std::vector<juce::Rectangle<int>> dismissAreas() const;
        [[nodiscard]] bool showsWhole() const;

    private:
        struct Placed
        {
            view::Line line;
            juce::Rectangle<int> area;
        };

        void layout();

        std::vector<view::Line> lines;
        std::vector<view::Note> notes;
        std::vector<Placed> placed;
        std::array<juce::TextButton, kMaxNotes> dismiss;
        std::array<std::uint32_t, kMaxNotes> dismissBits{};

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(LinesView)
    };

    // What a tall footer cannot leave whole (Editor::layoutCover): the window's ground over the rows that the
    // footer's top edge would cut through, so a row of a tab is seen whole or not at all. It takes the mouse, so what
    // is under it cannot be pressed.
    class RowCover final : public juce::Component
    {
    public:
        RowCover();

        void paint(juce::Graphics& g) override;

    private:
        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(RowCover)
    };

    // The tabs of the window's top bar (docs/design/deck-layout.md): the names in a row, the selected one light with
    // a 2 px silver line under it, the others steel. A press on a name selects it and tells the owner.
    class TabBar final : public juce::Component
    {
    public:
        static constexpr int kGap = 22;  // between two names
        static constexpr float kFontHeight = 13.0f;

        explicit TabBar(const juce::StringArray& names);

        // A number that is no tab is not taken.
        void setSelected(int index);
        [[nodiscard]] int selected() const noexcept { return current; }
        // A tab's name with the line under it, in this component; empty for a number that is no tab.
        [[nodiscard]] juce::Rectangle<int> tabBounds(int index) const;
        // The width of the names and the gaps between them.
        [[nodiscard]] int idealWidth() const;

        std::function<void(int)> onSelect;

        void paint(juce::Graphics& g) override;
        void mouseDown(const juce::MouseEvent& e) override;
        void mouseMove(const juce::MouseEvent& e) override;
        void mouseExit(const juce::MouseEvent& e) override;

    private:
        [[nodiscard]] int tabAt(juce::Point<int> at) const;
        void setHovered(int index);

        juce::StringArray names;
        int current = 0;
        int hovered = -1;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(TabBar)
    };

    // The status footer at the window's bottom, the same on every tab (docs/design/deck-layout.md): a hairline, then
    // the status row with the badge in the display face and the status detail after it. A detail too long for the
    // row goes under the badge, over the whole width. While the guidance is the detail, what the state says after its
    // badge (the aside: "LOOP NOT REPEATING", 8.8) stands beside the badge and the guidance goes under them. Under
    // that, a hint for a tab that has no hint line, then the warnings and the sticky notes with their dismiss buttons
    // (8.8), none of them ever cut short.
    //
    // The footer is as tall as its content needs: heightNeeded() says how tall, and the owner places it so that it
    // ends at the window's bottom. It paints the window's ground, opaque, so it covers the tab when it grows.
    class StatusFooter final : public juce::Component
    {
    public:
        static constexpr int kStatusRow = 26;
        static constexpr int kTopPad = 6;      // the hairline and the air under it
        static constexpr int kBottomPad = 10;
        static constexpr int kMargin = 28;     // the window's
        static constexpr int kTextRow = 17;    // a row of the detail under the badge, and of the hint
        static constexpr int kMostDetailRows = 3;
        static constexpr int kMostHintRows = 2;
        // The footer's height with the status row alone.
        static constexpr int kNormalHeight = kTopPad + kStatusRow + kBottomPad;

        StatusFooter();

        void setContent(const view::View& v);  // badge, statusAside, statusDetail, warnings, notes
        // A hint after an edit made on a tab that has no hint line of its own; empty for none.
        void setHint(const juce::String& text, common::strip::Tone tone);
        // Room kept free at the right of the status row (the resume button).
        void setReservedRight(int pixels);
        [[nodiscard]] int heightNeeded(int width) const;
        // Whether the detail is drawn whole, as laid out.
        [[nodiscard]] bool detailShowsWhole() const;
        [[nodiscard]] LinesView& notesView() noexcept { return notes; }  // warnings, then notes
        [[nodiscard]] juce::Label& badgeLabel() noexcept { return badge; }
        [[nodiscard]] juce::Label& asideLabel() noexcept { return aside; }
        [[nodiscard]] juce::Label& detailLabel() noexcept { return detail; }
        [[nodiscard]] juce::Label& hintLabel() noexcept { return hint; }

        std::function<void(std::uint32_t)> onDismiss;

        void paint(juce::Graphics& g) override;
        void resized() override;

    private:
        // What goes where at a width.
        struct Plan
        {
            int badgeWidth = 0;
            bool statusRow = true;     // the row is there: for the badge, the room kept at the right, or a detail in it
            bool detailBeside = true;  // the detail is in the status row
            int detailRows = 0;        // under the badge
            int hintRows = 0;
            int notesHeight = 0;
            int height = kNormalHeight;
        };
        [[nodiscard]] Plan planFor(int width) const;
        // The plan for a width, worked out once for what the footer holds now.
        [[nodiscard]] const Plan& plan(int width) const;

        juce::Label badge;
        juce::Label aside;
        juce::Label detail;
        juce::Label hint;
        LinesView notes;
        int reservedRight = 0;
        mutable Plan planned;
        mutable int plannedWidth = -1;  // -1: what the footer holds has changed since

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(StatusFooter)
    };
}
