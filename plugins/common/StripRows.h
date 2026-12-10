#pragma once

#include "common/StripControls.h"
#include "common/StripModel.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>

// The rows the Deck's window (8.7) and the Host's (8.6) share: the TOTAL row with the Hz pair, the fader with its
// range buttons, and snap with glide. Texts come from the owner's view-model; typing and clicks go back through the
// callbacks. Message thread only.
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

        explicit TotalRow(const juce::String& caption = "TOTAL");

        void setContent(const Content& content);

        std::function<void(strip::Field, const juce::String&)> onTotalTyped;  // Percent, Semitones, Cents, Ratio
        std::function<void(const juce::String&)> onHzFromTyped;
        std::function<void(const juce::String&)> onHzToTyped;
        std::function<void(int)> onHzPreset;  // an index in units::kHzPairPresets, or -1 for A4 = 440

        void resized() override;

    private:
        void showPairs();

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
        explicit FaderRow(const juce::String& caption);

        StripFader fader;
        ChoiceButtons ranges{{"6", "8", "10", "16", "WIDE", "custom"}};
        ValueField custom;  // the custom span, +/- percent
        juce::Label side;   // a line under the range buttons: the bank's lifetime (Deck)

        std::function<void(const juce::String&)> onCustomTyped;

        void resized() override;

    private:
        Caption caption;
        Caption customUnit{"%"};

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(FaderRow)
    };

    // "snap (off)(semitone)(key)    glide [ 80] ms" (8.5, 7.3).
    class SnapRow final : public juce::Component
    {
    public:
        SnapRow();

        ChoiceButtons snap{{"off", "semitone", "key"}};
        ValueField glide;

        std::function<void(const juce::String&)> onGlideTyped;

        [[nodiscard]] int idealWidth() const;
        void resized() override;

    private:
        Caption snapCaption{"snap"};
        Caption glideCaption{"glide"};
        Caption glideUnit{"ms"};

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(SnapRow)
    };
}
