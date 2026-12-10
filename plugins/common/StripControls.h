#pragma once

#include "common/StripModel.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <memory>

// The widgets of Spool's strip windows (DESIGN 8.6, 8.7), shared by the Deck (T1.10) and the Host (MS2): colours and
// fonts, a caption, a typed value field with its tag, a row of lit buttons, the speed fader (8.5) and a question box.
// They hold no rules: the owner feeds them texts from its view-model and turns their callbacks into edits.
//
// Message thread only. Nothing here posts work to later: callbacks run inside the mouse or keyboard event.
namespace spool::common::ui
{
    // ---- colours and fonts ----

    namespace palette
    {
        inline const juce::Colour background{0xff15171b};
        inline const juce::Colour panel{0xff1c1f25};
        inline const juce::Colour panelEdge{0xff2b3039};
        inline const juce::Colour field{0xff252930};
        inline const juce::Colour fieldEdge{0xff3a414c};
        inline const juce::Colour text{0xffe9eaec};
        inline const juce::Colour dim{0xff9aa2ad};
        inline const juce::Colour faint{0xff5d6570};
        inline const juce::Colour accent{0xfff0a53c};   // TAPE, true varispeed
        inline const juce::Colour good{0xff5cc684};     // LOCKED
        inline const juce::Colour warning{0xffff6a57};  // STARVED, the standing export warning
        inline const juce::Colour hint{0xff86b8ff};     // a line that follows an edit
        inline const juce::Colour button{0xff2a2f37};
        inline const juce::Colour buttonText{0xffcfd3d9};
    }

    [[nodiscard]] juce::Colour toneColour(strip::Tone tone);
    [[nodiscard]] juce::Font font(float height, bool bold = false);

    // Flat buttons and text boxes in the palette.
    class StripLookAndFeel final : public juce::LookAndFeel_V4
    {
    public:
        StripLookAndFeel();

        void drawButtonBackground(juce::Graphics& g, juce::Button& button, const juce::Colour& background,
                                  bool highlighted, bool down) override;
        juce::Font getTextButtonFont(juce::TextButton& button, int buttonHeight) override;
        void fillTextEditorBackground(juce::Graphics& g, int width, int height, juce::TextEditor& editor) override;
        void drawTextEditorOutline(juce::Graphics& g, int width, int height, juce::TextEditor& editor) override;
        juce::Font getPopupMenuFont() override;
    };

    // ---- small parts ----

    // A caption or unit: "BPM", "KEY", "%", "->".
    class Caption final : public juce::Label
    {
    public:
        explicit Caption(const juce::String& text = {}, float height = 12.5f, bool bold = false);
    };

    // A typed value: a text box that edits on a click and commits on Enter or when the user leaves it, with a tag after
    // it ("HOST", "TYPED", "MANUAL"). setText never overwrites what the user is typing.
    class ValueField final : public juce::Component
    {
    public:
        ValueField();

        void setText(const juce::String& text);
        [[nodiscard]] juce::String getText() const { return value.getText(); }
        void setPlaceholder(const juce::String& text);
        void setEditable(bool editable);
        void setTone(strip::Tone tone);
        void setTag(const juce::String& tag, strip::Tone tone = strip::Tone::Dim);
        void setValueWidth(int width) { valueWidth = width; resized(); }
        void setFontHeight(float height);
        void setTooltip(const juce::String& text);
        [[nodiscard]] bool isBeingEdited() const { return value.isBeingEdited(); }

        // The width the field wants: the value box and its tag.
        [[nodiscard]] int idealWidth() const;

        std::function<void(const juce::String&)> onCommit;

        void resized() override;
        void paint(juce::Graphics& g) override;

    private:
        juce::Label value;
        juce::Label tag;
        juce::String placeholder;
        int valueWidth = 84;
        bool editable = true;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ValueField)
    };

    // A row of buttons, one of them lit (a mode, a range, a snap, a placement, a role), or plain push buttons.
    class ChoiceButtons final : public juce::Component
    {
    public:
        explicit ChoiceButtons(const juce::StringArray& labels, float fontHeight = 13.0f);

        void setSelected(int index);  // -1: none lit
        [[nodiscard]] int selected() const noexcept { return current; }
        void setEnabledAt(int index, bool enabled);
        void setLabel(int index, const juce::String& label);
        void setTooltipAt(int index, const juce::String& text);
        void setLitColour(juce::Colour colour);
        [[nodiscard]] int idealWidth() const;

        std::function<void(int)> onChoose;

        void resized() override;

    private:
        juce::OwnedArray<juce::TextButton> buttons;
        int current = -1;
        float fontHeight;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ChoiceButtons)
    };

    // ---- the speed fader (8.5) ----

    // Linear in percent between the range's ends, as a pitch fader reads. A press on the track jumps there; a press on
    // the thumb drags from where it is. Holding Shift moves in the range's fine step (0.02 %, 0.05 % or 0.5 %), one
    // step every kPixelsPerFineStep pixels, as on Pioneer decks; pressing or releasing Shift mid-drag carries on from
    // where the fader is. The wheel moves one fine step per notch. A double-click asks for a reset to 0.
    //
    // The part of the range that cannot be honoured now is shaded (6.6.3), and a part the parameter cannot reach
    // (below -75 % in a wide custom range) is greyed. The fader only reports positions; the owner grids and snaps them
    // and sets the value back.
    class StripFader final : public juce::Component
    {
    public:
        static constexpr int kPixelsPerFineStep = 4;

        StripFader();

        void setRange(double low, double high, double step);
        void setValue(double percent);
        [[nodiscard]] double value() const noexcept { return current; }
        void setValueText(const juce::String& text);
        void setEndTexts(const juce::String& low, const juce::String& high);
        void setShading(double from, double to);
        void setUnreachableBelow(double percent);

        std::function<void()> onDragStart;
        std::function<void(double)> onMove;  // a position in percent, before the grid
        std::function<void()> onDragEnd;
        std::function<void()> onReset;       // double-click

        void paint(juce::Graphics& g) override;
        void mouseDown(const juce::MouseEvent& e) override;
        void mouseDrag(const juce::MouseEvent& e) override;
        void mouseUp(const juce::MouseEvent& e) override;
        void mouseDoubleClick(const juce::MouseEvent& e) override;
        void mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) override;
        void modifierKeysChanged(const juce::ModifierKeys& modifiers) override;

        // Geometry, public for the window's tests.
        [[nodiscard]] juce::Rectangle<float> trackArea() const;
        [[nodiscard]] float xForPercent(double percent) const;
        [[nodiscard]] double percentForX(float x) const;

    private:
        void anchor(float x, bool fine);
        void moveTo(float x, bool fine);

        double low = -10.0;
        double high = 10.0;
        double step = 0.05;
        double current = 0.0;
        double shadeFrom = 0.0;
        double shadeTo = 0.0;
        double unreachableBelow = -1000.0;
        juce::String valueText;
        juce::String lowText;
        juce::String highText;

        bool dragging = false;
        bool fineMode = false;
        float anchorX = 0.0f;
        double anchorValue = 0.0;
        double grabOffset = 0.0;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(StripFader)
    };

    // ---- a question in the window ----

    // A question over the window with its answers and Cancel. It is a child of the window, not a modal loop or a
    // second window: it takes no focus, and a click beside it cancels. An answer may ask the next question at once
    // (the print format, then its overs rule): the answer buttons are a fixed set, never deleted while one is clicked.
    class QuestionBox final : public juce::Component
    {
    public:
        static constexpr int kMaxAnswers = 4;

        QuestionBox();

        // -1 is passed to onAnswer for Cancel. At most kMaxAnswers answers.
        void ask(const juce::String& title, const juce::String& question, const juce::StringArray& answers,
                 std::function<void(int)> onAnswer);
        void dismiss();
        [[nodiscard]] bool isAsking() const noexcept { return isVisible(); }
        [[nodiscard]] const juce::String& question() const noexcept { return questionText; }
        // Answers a question as a click would (the window's tests).
        void answer(int index);

        void paint(juce::Graphics& g) override;
        void resized() override;
        void mouseDown(const juce::MouseEvent& e) override;

    private:
        [[nodiscard]] juce::Rectangle<int> boxArea() const;

        juce::String titleText;
        juce::String questionText;
        juce::TextButton answerButtons[kMaxAnswers];
        int answerCount = 0;
        juce::TextButton cancel{"Cancel"};
        std::function<void(int)> callback;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(QuestionBox)
    };
}
