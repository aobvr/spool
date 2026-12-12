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

        // The ruler's line, from the top of the component.
        static constexpr float kLineY = 34.0f;
        static constexpr float kSideInset = 16.0f;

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

    // The instruction lines (8.7): what FL's tempo must be for this mode and what an export will produce, changing with
    // the mode and the placement (6.6.6); the standing export warning (6.8.4); then the sticky notes of 8.8, each with
    // a button that dismisses it. A long line wraps to two rows while everything still fits; otherwise it keeps to one.
    class LinesView final : public juce::Component
    {
    public:
        // The sticky notes that can be up at once: two from MS1 (speed not rendered, late detection) and MS3's two after
        // an EFFECT render (slowed audio cut at the end, a speed-up starved).
        static constexpr int kMaxNotes = 4;
        // The most lines shown at once (TAPE: what FL's tempo must be, the export line, the standing warning and the
        // automated-speed line). The window gives this area room for them and every note (8.8).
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

        // For the window's tests: the area of each line and note as placed, and of each dismiss button shown, in this
        // component's coordinates.
        [[nodiscard]] std::vector<juce::Rectangle<int>> placedAreas() const;
        [[nodiscard]] std::vector<juce::Rectangle<int>> dismissAreas() const;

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
}
