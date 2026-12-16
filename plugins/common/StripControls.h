#pragma once

#include "common/Style.h"
#include "common/StripModel.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <memory>

// The widgets of Spool's strip windows (DESIGN 8.6, 8.7), shared by the Deck (T1.10) and the Host (MS2): colours and
// fonts, a caption, a typed value field with its tag, a row of lit buttons, the speed fader (8.5) and a question box.
// They hold no rules: the owner feeds them texts from its view-model and turns their callbacks into edits.
//
// They are drawn in the style of docs/design/deck-style.md (Style.h, T3.07): night ground, light type, pills, a
// ruler for the fader with a silver square for its thumb. The palette's names are kept from MS1 and now name the
// style's tokens, so no part picks a colour of its own.
//
// Message thread only. Nothing here posts work to later: callbacks run inside the mouse or keyboard event.
namespace spool::common::ui
{
    // ---- colours and fonts ----

    namespace palette
    {
        inline const juce::Colour background = tokens::night;
        inline const juce::Colour panel = tokens::raised;       // what sits over the window: a question, a menu
        inline const juce::Colour panelEdge = tokens::line;
        inline const juce::Colour field = tokens::wash;
        inline const juce::Colour fieldEdge = tokens::line;
        inline const juce::Colour text = tokens::light;
        inline const juce::Colour dim = tokens::steel;
        inline const juce::Colour faint = tokens::slate;
        inline const juce::Colour accent = tokens::silver;      // armed and held states, the thumb, the read head
        inline const juce::Colour good = tokens::light;         // LOCKED: monochrome (no green any more)
        inline const juce::Colour warning = tokens::red;        // real problems only (STARVED, the standing line)
        inline const juce::Colour hint = tokens::silver;        // a line that follows an edit
        inline const juce::Colour button = juce::Colours::transparentBlack;
        inline const juce::Colour buttonText = tokens::steel;
    }

    // Tone::Accent (TRUE VARISPEED, BEHIND) is light, drawn in the display face where it is the status: the style keeps
    // silver for the square marks and armed states.
    [[nodiscard]] juce::Colour toneColour(strip::Tone tone);
    // Inter: 600 when bold (labels, buttons), else 400 (notes, lines).
    [[nodiscard]] juce::Font font(float height, bool bold = false);
    // Inter 500 with tabular figures: values and readouts that change while playing.
    [[nodiscard]] juce::Font valueFont(float height);
    // Instrument Sans 700, tracking -0.03 em: the status line and the main readouts.
    [[nodiscard]] juce::Font displayFont(float height);

    // Buttons as pills, fields as washes with hairlines, in the style's tokens. A TextButton whose property "armed" is
    // true while it is on is drawn silver (PRINT ON EXPORT armed, a held gesture), as the site's Contact pill.
    class StripLookAndFeel final : public juce::LookAndFeel_V4
    {
    public:
        StripLookAndFeel();

        void drawButtonBackground(juce::Graphics& g, juce::Button& button, const juce::Colour& background,
                                  bool highlighted, bool down) override;
        void drawButtonText(juce::Graphics& g, juce::TextButton& button, bool highlighted, bool down) override;
        juce::Font getTextButtonFont(juce::TextButton& button, int buttonHeight) override;
        void fillTextEditorBackground(juce::Graphics& g, int width, int height, juce::TextEditor& editor) override;
        void drawTextEditorOutline(juce::Graphics& g, int width, int height, juce::TextEditor& editor) override;
        juce::Font getPopupMenuFont() override;
        juce::Font getLabelFont(juce::Label& label) override;
        void drawPopupMenuBackground(juce::Graphics& g, int width, int height) override;
        void drawTooltip(juce::Graphics& g, const juce::String& text, int width, int height) override;
        juce::Rectangle<int> getTooltipBounds(const juce::String& tipText, juce::Point<int> screenPos,
                                              juce::Rectangle<int> parentArea) override;

        // The state a button's pill is drawn in, and the colour of its words (or sign) in that state.
        [[nodiscard]] static PillState pillStateOf(const juce::Button& button, bool highlighted);
        [[nodiscard]] static juce::Colour pillTextColour(PillState state);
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
    //
    // A quiet field reads as plain text: its fill and outline show only while the mouse is over it or it is being
    // typed in (the tab layout's readings, docs/design/deck-layout.md). The display style is a quiet field in the
    // display face (the Deck's large BPM).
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
        void setDisplayStyle(float fontHeight);  // the display face at this height; fill and outline only on hover or focus
        void setQuiet(bool shouldBeQuiet);       // fill and outline only on hover or focus
        [[nodiscard]] bool isQuiet() const noexcept { return quiet; }
        // The text from the box's left, `inset` px in, in place of centred: for a number whose first digit stands on
        // an edge it shares with other texts. What is typed starts there too.
        void setTextFromLeft(int inset = 6);
        void setTooltip(const juce::String& text);
        [[nodiscard]] bool isBeingEdited() const { return value.isBeingEdited(); }

        // The width the field wants: the value box and its tag.
        [[nodiscard]] int idealWidth() const;
        // The width at which the value box shows its text whole, with nothing to spare. For a box that hugs its
        // number, give it to setValueWidth.
        [[nodiscard]] int fittedWidth() const;

        std::function<void(const juce::String&)> onCommit;

        void resized() override;
        void paint(juce::Graphics& g) override;

    private:
        // The text box. It says when the mouse comes over it and leaves, for a quiet field's fill and outline.
        class Box final : public juce::Label
        {
        public:
            std::function<void(bool)> onHover;

            void mouseEnter(const juce::MouseEvent& e) override;
            void mouseExit(const juce::MouseEvent& e) override;
        };

        Box value;
        juce::Label tag;
        juce::String placeholder;
        int valueWidth = 84;
        bool editable = true;
        bool quiet = false;
        bool hovered = false;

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
    // where the fader is. A notch of the wheel asks for one step up or down, of the owner's grid or, with Shift, one
    // fine step (8.5 "Steps"). A wheel that sends its notch in pieces asks for one when a whole notch has come, and a
    // message of several notches for one: on Windows each kWheelNotch of it, which a high-resolution wheel or a
    // precision touchpad sends in small messages; a trackpad's smooth scroll each kSmoothNotch, and its momentum none.
    // A double-click asks for a reset to 0. The fader never takes the keyboard, so the host keeps its keys.
    //
    // The part of the range that cannot be honoured now is shaded (6.6.3), and a part the parameter cannot reach
    // (below -75 % in a wide custom range) is greyed. The fader only reports positions and steps; the owner grids and
    // snaps them (a fine position is said to be fine, for the owner not to snap it) and sets the value back.
    //
    // The ruler's line ends 18 px from the component's sides, which leaves the end labels room to be centred under
    // its ends. A ruler that is a row of its own, in a window whose rows share one left and one right edge, takes a
    // smaller inset (setSideInset): with half the thumb's square the thumb stops on the component's sides at the
    // range's ends, and the end labels and the value over the thumb are kept inside the component, so they start and
    // end on its sides too.
    class StripFader final : public juce::Component
    {
    public:
        static constexpr int kPixelsPerFineStep = 4;
        // A trackpad's smooth scroll that makes one notch of the wheel: about 60 points of scrolling on a Mac.
        static constexpr float kSmoothNotch = 0.12f;
#if JUCE_WINDOWS
        // A notch of the wheel as JUCE reports it on Windows: WHEEL_DELTA (120), halved, over 256. A high-resolution
        // wheel spinning free or a precision touchpad sends it in smaller messages, none of them smooth.
        static constexpr float kWheelNotch = 60.0f / 256.0f;
#else
        // Elsewhere each event of a notched wheel is one notch, whatever its size: a Mac's line (10 / 256, more when
        // the system speeds the wheel up), or Linux's button press.
        static constexpr float kWheelNotch = 0.0f;
#endif
#if JUCE_MAC
        // A Mac turns a notched wheel sideways while Shift is held (wheelTurn).
        static constexpr bool kShiftTurnsWheelSideways = true;
#else
        static constexpr bool kShiftTurnsWheelSideways = false;
#endif
        static constexpr float kDefaultSideInset = 18.0f;
        static constexpr float kThumbHalf = 6.0f;  // half the thumb's square

        StripFader();

        void setRange(double low, double high, double step);
        void setValue(double percent);
        [[nodiscard]] double value() const noexcept { return current; }
        void setValueText(const juce::String& text);
        void setEndTexts(const juce::String& low, const juce::String& high);
        void setShading(double from, double to);
        void setUnreachableBelow(double percent);
        void setSideInset(float pixels);

        std::function<void()> onDragStart;
        std::function<void(double, bool)> onMove;  // a position in percent, before the grid; true while Shift moves it
                                                   // in fine steps
        std::function<void()> onDragEnd;
        std::function<void(int, bool)> onStep;     // a notch of the wheel: +1 up or -1 down; true with Shift (one fine
                                                   // step). Not while a drag is under way
        std::function<void()> onReset;             // double-click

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
        [[nodiscard]] float lineY() const;  // the ruler's line

        // How far the wheel turned, up positive: deltaY, or a wheel tilted sideways, right being up (as JUCE's sliders
        // read it), turned back where the system reverses the wheel. Where Shift turns a notched wheel sideways (a Mac:
        // a deltaX of the sign its deltaY would have had, checked on macOS 15.7), it is read as the wheel it was, so
        // Shift and up is up. Public for the tests.
        [[nodiscard]] static float wheelTurn(const juce::MouseWheelDetails& wheel, bool shift,
                                             bool shiftTurnsSideways = kShiftTurnsWheelSideways);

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
        float sideInset = kDefaultSideInset;
        juce::String valueText;
        juce::String lowText;
        juce::String highText;

        bool dragging = false;
        bool fineMode = false;
        float wheelSum = 0.0f;  // the wheel's turn since its last step, in one direction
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
