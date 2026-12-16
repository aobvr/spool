#pragma once

#include "common/StripControls.h"
#include "common/StripModel.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>

// The rows the Deck's window (8.7) and the Host's (8.6) share: the TOTAL row with the Hz pair, the fader with its
// range buttons, and snap with glide. Texts come from the owner's view-model; typing and clicks go back through the
// callbacks. Message thread only.
//
// A row can show a subset of its parts (the Deck's tab layout, docs/design/deck-layout.md, puts the readings and the
// ruler on one tab and the Hz pair and the range buttons on another, and heads the snap row itself). The default is
// the whole row, laid out as it always was. The parts not shown stay children of the row, hidden and with empty
// bounds, so setContent and every callback work the same in every mode.
namespace spool::common::ui
{
    // "%  [+12.000]   st [+1.962]   c [+196.20]   x [1.120000]   Hz [440.00] -> [492.80] (pairs)" (8.1, 8.2, 8.4).
    // Typing any of them solves for the offset; typing the Hz "from" moves only the reference; the pairs menu holds
    // A4 = 440 and the presets of 8.2.
    class TotalRow final : public juce::Component
    {
    public:
        struct Content
        {
            juce::String percent;
            juce::String semitones;
            juce::String semitonesAndCents;  // the semitones field's tooltip: "+1 st +19.4 c"
            juce::String cents;
            juce::String ratio;
            juce::String hzFrom;
            juce::String hzTo;
        };

        enum class Parts
        {
            All,       // the caption, the four totals and the Hz pair
            Readings,  // "+7.143 %   +1.194 st   +119.44 c   1.071429 x": the totals as quiet readings, each still typed
                       // into, its unit after it. No caption
            Tuning,    // "[440.00] -> 471.43 Hz (pairs)": the Hz pair alone. No caption
        };

        explicit TotalRow(const juce::String& caption = "TOTAL", Parts parts = Parts::All);

        // Readings: how far a number's first digit stands inside its box. A window whose texts share one left edge
        // puts the row this far left of the edge: the first number then starts on it, and its box, which shows under
        // the mouse, reaches that far beyond.
        static constexpr int kReadingInset = 6;

        void setContent(const Content& content);

        // The width of the parts shown. Readings: the width with the longest numbers; each reading keeps its place
        // whatever the others show.
        [[nodiscard]] int idealWidth() const;

        std::function<void(strip::Field, const juce::String&)> onTotalTyped;  // Percent, Semitones, Cents, Ratio
        std::function<void(const juce::String&)> onHzFromTyped;
        std::function<void(const juce::String&)> onHzToTyped;
        std::function<void(int)> onHzPreset;  // an index in units::kHzPairPresets, or -1 for A4 = 440

        void resized() override;

    private:
        void showPairs();
        void layoutReadings();

        const Parts parts;
        Caption caption;
        Caption percentUnit{"%"};
        ValueField percent;
        Caption semitonesUnit{"st"};
        ValueField semitones;
        Caption centsUnit{"c"};
        ValueField cents;
        Caption ratioUnit{"x"};
        ValueField ratio;
        Caption hzUnit{"Hz"};
        ValueField hzFrom;
        Caption hzArrow{"->"};
        ValueField hzTo;
        juce::TextButton pairs{"pairs"};

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(TotalRow)
    };

    // "SPEED -10 .......... [+12.000 %] .......... +10   (6)(8)(10)(16)(WIDE)(custom)[10]" (8.5).
    class FaderRow final : public juce::Component
    {
    public:
        enum class Parts
        {
            All,     // the caption, the ruler, and at the right the range buttons with `side` under them
            Fader,   // the ruler over the whole width and `side` under it, both to the row's sides: the thumb stops
                     // on them, and the end labels, the value and `side` start and end on them. No caption
            Ranges,  // the range buttons, the custom span and its "%"
        };

        explicit FaderRow(const juce::String& caption, Parts parts = Parts::All);

        // The height the parts shown want: All 60; Fader 72, the ruler's 56 and a line for `side` (in less the ruler
        // stays whole and `side` is left out); Ranges 28.
        [[nodiscard]] int idealHeight() const;
        // Ranges: the width of the buttons, the custom span and its "%", so the owner can put something after them.
        // The ruler takes the width it is given: 0 for All and Fader.
        [[nodiscard]] int idealWidth() const;

        StripFader fader;
        ChoiceButtons ranges{{"6", "8", "10", "16", "WIDE", "custom"}};
        ValueField custom;  // the custom span, +/- percent
        juce::Label side;   // a line under the range buttons: the bank's lifetime (Deck)

        std::function<void(const juce::String&)> onCustomTyped;

        void resized() override;

    private:
        const Parts parts;
        Caption caption;
        Caption customUnit{"%"};

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(FaderRow)
    };

    // "snap (off)(semitone)(key)    glide [ 80] ms" (8.5, 7.3).
    class SnapRow final : public juce::Component
    {
    public:
        enum class Parts
        {
            All,       // "snap", the pills, "glide", the field and "ms"
            Controls,  // for a window that heads its rows itself (the Deck's Settings tab): the pills from the row's
                       // left edge, as high as that tab's pills; then "GLIDE" as a heading, the field as high as that
                       // tab's fields, and "ms". No "snap"
        };

        explicit SnapRow(Parts parts = Parts::All);

        ChoiceButtons snap{{"off", "semitone", "key"}};
        ValueField glide;

        std::function<void(const juce::String&)> onGlideTyped;

        // The width of the parts shown.
        [[nodiscard]] int idealWidth() const;
        void resized() override;

    private:
        const Parts parts;
        Caption snapCaption{"snap"};
        Caption glideCaption{"glide"};
        Caption glideHeading{"Glide", 10.5f, true};
        Caption glideUnit{"ms"};

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(SnapRow)
    };
}
