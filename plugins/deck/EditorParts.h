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
    // The simple lag meter of MS1 (DESIGN 6.6.3, 8.7, 8.8): the ring from the newest input back to its capacity, the
    // read head at its distance from the newest input, the lag or bank in seconds. MS3 adds the bar being heard
    // against FL's bar, the loop span and the time to the next splice. In THRU it collapses to one line.
    class CorridorMeter final : public juce::Component
    {
    public:
        struct Content
        {
            bool tape = false;
            double ringSeconds = 0.0;  // 0: no ring yet
            double headSeconds = 0.0;  // d
            double restSeconds = 0.0;  // d0
            juce::String text;         // "lag 2.30 s"
            juce::String ringText;     // "ring 60 s"
            common::strip::Tone tone = common::strip::Tone::Normal;
        };

        CorridorMeter();

        void setContent(const Content& content);

        void paint(juce::Graphics& g) override;

        // Geometry, public for the window's tests.
        [[nodiscard]] juce::Rectangle<float> barArea() const;

    private:
        Content content;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(CorridorMeter)
    };

    // The instruction lines (8.7): what FL's tempo must be for this mode and what an export will produce, changing with
    // the mode and the placement (6.6.6); the standing export warning (6.8.4); then the sticky notes of 8.8, each with
    // a button that dismisses it. A long line wraps to two rows while everything still fits; otherwise it keeps to one.
    class LinesView final : public juce::Component
    {
    public:
        static constexpr int kMaxNotes = 2;
        // The most lines MS1 shows at once (TAPE: what FL's tempo must be, the export line, the standing warning and the
        // automated-speed line). The window gives this area room for them and both notes (8.8).
        static constexpr int kMostLines = 4;

        // Rows of kRowHeight with kRowGap between them, the first kTop below the top edge; heightFor(n) is the height
        // that n one-row lines or notes take.
        static constexpr int kTop = 2;
        static constexpr int kRowHeight = 18;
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
