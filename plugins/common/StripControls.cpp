#include "common/StripControls.h"

#include <algorithm>
#include <cmath>

namespace spool::common::ui
{
    // ---- colours and fonts ----

    juce::Colour toneColour(strip::Tone tone)
    {
        switch (tone)
        {
        case strip::Tone::Normal: return tokens::light;
        case strip::Tone::Dim: return tokens::steel;
        case strip::Tone::Accent: return tokens::light;
        case strip::Tone::Good: return tokens::light;
        case strip::Tone::Warning: return tokens::red;
        case strip::Tone::Hint: return tokens::silver;
        }
        return tokens::light;
    }

    juce::Font font(float height, bool bold)
    {
        return styleFont(bold ? Face::SemiBold : Face::Regular, height);
    }

    juce::Font valueFont(float height)
    {
        return styleFont(Face::Medium, height, 0.0f, true);
    }

    juce::Font displayFont(float height)
    {
        return styleFont(Face::Display, height, -0.03f, true);
    }

    StripLookAndFeel::StripLookAndFeel()
    {
        setColour(juce::ResizableWindow::backgroundColourId, tokens::night);
        setColour(juce::Label::textColourId, tokens::light);
        setColour(juce::Label::backgroundColourId, juce::Colours::transparentBlack);
        setColour(juce::Label::outlineColourId, juce::Colours::transparentBlack);
        setColour(juce::Label::textWhenEditingColourId, tokens::light);
        setColour(juce::Label::backgroundWhenEditingColourId, tokens::wash);
        setColour(juce::Label::outlineWhenEditingColourId, tokens::silver);
        setColour(juce::TextEditor::backgroundColourId, tokens::wash);
        setColour(juce::TextEditor::textColourId, tokens::light);
        setColour(juce::TextEditor::highlightColourId, tokens::silver.withAlpha(0.30f));
        setColour(juce::TextEditor::highlightedTextColourId, tokens::light);
        setColour(juce::TextEditor::outlineColourId, tokens::line);
        setColour(juce::TextEditor::focusedOutlineColourId, tokens::silver);
        setColour(juce::CaretComponent::caretColourId, tokens::silver);
        setColour(juce::TextButton::buttonColourId, juce::Colours::transparentBlack);
        setColour(juce::TextButton::buttonOnColourId, tokens::light);
        setColour(juce::TextButton::textColourOffId, tokens::steel);
        setColour(juce::TextButton::textColourOnId, tokens::night);
        setColour(juce::PopupMenu::backgroundColourId, tokens::raised);
        setColour(juce::PopupMenu::textColourId, tokens::light);
        setColour(juce::PopupMenu::headerTextColourId, tokens::slate);
        setColour(juce::PopupMenu::highlightedBackgroundColourId, tokens::light);
        setColour(juce::PopupMenu::highlightedTextColourId, tokens::night);
        setColour(juce::TooltipWindow::backgroundColourId, tokens::raised);
        setColour(juce::TooltipWindow::textColourId, tokens::light);
        setColour(juce::TooltipWindow::outlineColourId, tokens::line);
    }

    PillState StripLookAndFeel::pillStateOf(const juce::Button& button, bool highlighted)
    {
        if (!button.isEnabled())
            return PillState::Disabled;
        if (button.getToggleState())
            return static_cast<bool>(button.getProperties()["armed"]) ? PillState::Armed : PillState::Selected;
        return highlighted ? PillState::Hovered : PillState::Unselected;
    }

    void StripLookAndFeel::drawButtonBackground(juce::Graphics& g, juce::Button& button, const juce::Colour&, bool highlighted,
                                                bool down)
    {
        // deck-style.md, "Shapes": pills. The shadow of a selected pill reaches 14 px beyond it; JUCE clips it to the
        // button, which keeps the soft part just under the pill.
        const auto area = button.getLocalBounds().toFloat().reduced(1.0f);
        drawPill(g, area, pillStateOf(button, highlighted), down && button.isEnabled());
    }

    juce::Colour StripLookAndFeel::pillTextColour(PillState state)
    {
        switch (state)
        {
        case PillState::Selected:
        case PillState::Armed: return tokens::night;
        case PillState::Hovered: return tokens::light;
        case PillState::Disabled: return tokens::slate;
        case PillState::Unselected: break;
        }
        return tokens::steel;
    }

    void StripLookAndFeel::drawButtonText(juce::Graphics& g, juce::TextButton& button, bool highlighted, bool)
    {
        const juce::Font f = getTextButtonFont(button, button.getHeight());
        g.setFont(f);
        g.setColour(pillTextColour(pillStateOf(button, highlighted)));
        const auto area = button.getLocalBounds().reduced(std::max(4, button.getHeight() / 3), 0);
        g.drawFittedText(button.getButtonText(), area, juce::Justification::centred, 1, 0.8f);
    }

    juce::Font StripLookAndFeel::getTextButtonFont(juce::TextButton& button, int buttonHeight)
    {
        // Buttons are Inter 600 (deck-style.md, "Type").
        const auto stored = button.getProperties()["fontHeight"];
        const float height = stored.isVoid() ? std::min(14.0f, static_cast<float>(buttonHeight) * 0.6f)
                                             : static_cast<float>(static_cast<double>(stored));
        return font(height, true);
    }

    void StripLookAndFeel::fillTextEditorBackground(juce::Graphics& g, int width, int height, juce::TextEditor& editor)
    {
        g.setColour(editor.findColour(juce::TextEditor::backgroundColourId));
        g.fillRoundedRectangle(juce::Rectangle<float>(0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height)),
                               std::min(10.0f, static_cast<float>(height) * 0.5f));
    }

    void StripLookAndFeel::drawTextEditorOutline(juce::Graphics& g, int width, int height, juce::TextEditor& editor)
    {
        const bool focused = editor.hasKeyboardFocus(true) && !editor.isReadOnly();
        g.setColour(focused ? tokens::silver : tokens::line);
        g.drawRoundedRectangle(juce::Rectangle<float>(0.5f, 0.5f, static_cast<float>(width) - 1.0f, static_cast<float>(height) - 1.0f),
                               std::min(10.0f, static_cast<float>(height) * 0.5f), 1.0f);
    }

    juce::Font StripLookAndFeel::getPopupMenuFont()
    {
        return font(14.0f);
    }

    juce::Font StripLookAndFeel::getLabelFont(juce::Label& label)
    {
        return label.getFont();
    }

    void StripLookAndFeel::drawPopupMenuBackground(juce::Graphics& g, int width, int height)
    {
        g.fillAll(tokens::raised);
        g.setColour(tokens::line);
        g.drawRect(0, 0, width, height);
    }

    void StripLookAndFeel::drawTooltip(juce::Graphics& g, const juce::String& text, int width, int height)
    {
        const auto area = juce::Rectangle<int>(width, height).toFloat();
        g.setColour(tokens::raised);
        g.fillRoundedRectangle(area, 8.0f);
        g.setColour(tokens::line);
        g.drawRoundedRectangle(area.reduced(0.5f), 8.0f, 1.0f);
        g.setColour(tokens::light);
        g.setFont(font(13.5f));
        g.drawFittedText(text, juce::Rectangle<int>(width, height).reduced(10, 4), juce::Justification::centredLeft, 3);
    }

    juce::Rectangle<int> StripLookAndFeel::getTooltipBounds(const juce::String& tipText, juce::Point<int> screenPos,
                                                           juce::Rectangle<int> parentArea)
    {
        const int width = std::min(460, juce::roundToInt(juce::GlyphArrangement::getStringWidth(font(13.5f), tipText)) + 24);
        const int lines = juce::GlyphArrangement::getStringWidth(font(13.5f), tipText) + 24 > 460 ? 2 : 1;
        const int height = 12 + 18 * lines;
        return juce::Rectangle<int>(screenPos.x > parentArea.getCentreX() ? screenPos.x - (width + 12) : screenPos.x + 24,
                                    screenPos.y > parentArea.getCentreY() ? screenPos.y - (height + 6) : screenPos.y + 6, width, height)
            .constrainedWithin(parentArea);
    }

    // ---- Caption ----

    Caption::Caption(const juce::String& text, float height, bool bold)
        : juce::Label({}, text)
    {
        // A caption in bold is a section heading (deck-style.md: Inter 600, upper case, tracked, slate); otherwise a unit
        // or a label beside a field (Inter 500, steel).
        if (bold)
        {
            setFont(headingFont(std::min(12.0f, height)));
            setText(text.toUpperCase(), juce::dontSendNotification);
            setColour(juce::Label::textColourId, tokens::slate);
        }
        else
        {
            setFont(styleFont(Face::Medium, height, 0.02f));
            setColour(juce::Label::textColourId, tokens::steel);
        }
        setMinimumHorizontalScale(0.8f);
        setJustificationType(juce::Justification::centredLeft);
        setBorderSize(juce::BorderSize<int>(0, 2, 0, 2));
        setInterceptsMouseClicks(false, false);
    }

    // ---- ValueField ----

    ValueField::ValueField()
    {
        value.setEditable(true, false, false);
        value.setJustificationType(juce::Justification::centred);
        value.setFont(valueFont(15.0f));
        value.setBorderSize(juce::BorderSize<int>(1, 6, 1, 6));
        value.setColour(juce::Label::textColourId, tokens::light);
        value.onTextChange = [this] {
            if (onCommit)
                onCommit(value.getText());
        };
        value.onEditorShow = [this] {
            if (auto* editor = value.getCurrentTextEditor())
            {
                editor->setJustification(value.getJustificationType());
                // A text set from the left is typed from where it stands.
                if (value.getJustificationType().testFlags(juce::Justification::left))
                    editor->setIndents(std::max(0, value.getBorderSize().getLeft() - editor->getBorder().getLeft()),
                                       editor->getTopIndent());
                editor->setFont(value.getFont());
                editor->setSelectAllWhenFocused(true);
                editor->selectAll();
            }
        };
        value.onHover = [this](bool over) {
            hovered = over;
            if (quiet)
                repaint();
        };
        addAndMakeVisible(value);

        tag.setFont(styleFont(Face::SemiBold, 11.5f, 0.06f));
        tag.setJustificationType(juce::Justification::centredLeft);
        tag.setBorderSize(juce::BorderSize<int>(0, 3, 0, 0));
        tag.setInterceptsMouseClicks(false, false);
        addAndMakeVisible(tag);
    }

    void ValueField::setText(const juce::String& text)
    {
        if (value.isBeingEdited() || value.getText() == text)
            return;
        value.setText(text, juce::dontSendNotification);
        repaint();
    }

    void ValueField::setPlaceholder(const juce::String& text)
    {
        placeholder = text;
        repaint();
    }

    void ValueField::setEditable(bool shouldEdit)
    {
        if (editable == shouldEdit)
            return;
        editable = shouldEdit;
        value.setEditable(shouldEdit, false, false);
        value.setMouseCursor(shouldEdit ? juce::MouseCursor::IBeamCursor : juce::MouseCursor::NormalCursor);
        repaint();
    }

    void ValueField::setTone(strip::Tone tone)
    {
        value.setColour(juce::Label::textColourId, toneColour(tone));
    }

    void ValueField::setTag(const juce::String& text, strip::Tone tone)
    {
        if (tag.getText() != text)
        {
            tag.setText(text, juce::dontSendNotification);
            resized();
        }
        tag.setColour(juce::Label::textColourId, toneColour(tone));
    }

    void ValueField::setFontHeight(float height)
    {
        value.setFont(valueFont(height));
    }

    void ValueField::setDisplayStyle(float fontHeight)
    {
        value.setFont(displayFont(fontHeight));
        setQuiet(true);
    }

    void ValueField::setQuiet(bool shouldBeQuiet)
    {
        if (quiet == shouldBeQuiet)
            return;
        quiet = shouldBeQuiet;
        repaint();
    }

    void ValueField::setTextFromLeft(int inset)
    {
        const juce::BorderSize<int> border = value.getBorderSize();
        value.setJustificationType(juce::Justification::centredLeft);
        value.setBorderSize(juce::BorderSize<int>(border.getTop(), std::max(0, inset), border.getBottom(), border.getRight()));
        repaint();
    }

    void ValueField::setTooltip(const juce::String& text)
    {
        value.setTooltip(text);
    }

    int ValueField::idealWidth() const
    {
        const int tagWidth = tag.getText().isEmpty()
                                 ? 0
                                 : juce::roundToInt(juce::GlyphArrangement::getStringWidth(tag.getFont(), tag.getText())) + 8;
        return valueWidth + tagWidth;
    }

    int ValueField::fittedWidth() const
    {
        // The text, the box's borders, and two pixels so the text is never squeezed by a rounding.
        const float text = juce::GlyphArrangement::getStringWidth(value.getFont(), value.getText());
        return static_cast<int>(std::ceil(text)) + value.getBorderSize().getLeftAndRight() + 2;
    }

    void ValueField::resized()
    {
        auto area = getLocalBounds();
        value.setBounds(area.removeFromLeft(std::min(valueWidth, area.getWidth())));
        tag.setBounds(area);
    }

    void ValueField::paint(juce::Graphics& g)
    {
        // deck-style.md, "Shapes": a wash fill, a 1 px line outline, a 10 px radius; silver while typing. A quiet field
        // shows them only under the mouse or while it is typed in.
        const auto box = value.getBounds().toFloat().reduced(0.5f);
        const float radius = std::min(10.0f, box.getHeight() * 0.5f);
        if (editable && (!quiet || hovered || value.isBeingEdited()))
        {
            g.setColour(tokens::wash);
            g.fillRoundedRectangle(box, radius);
            g.setColour(value.isBeingEdited() ? tokens::silver : tokens::line);
            g.drawRoundedRectangle(box, radius, 1.0f);
        }
        if (value.getText().isEmpty() && placeholder.isNotEmpty() && !value.isBeingEdited())
        {
            g.setColour(tokens::slate);
            g.setFont(font(13.0f));
            g.drawFittedText(placeholder, value.getBounds().reduced(4, 0), juce::Justification::centred, 1);
        }
    }

    void ValueField::Box::mouseEnter(const juce::MouseEvent& e)
    {
        juce::Label::mouseEnter(e);
        if (onHover)
            onHover(true);
    }

    void ValueField::Box::mouseExit(const juce::MouseEvent& e)
    {
        juce::Label::mouseExit(e);
        if (onHover)
            onHover(false);
    }

    // ---- ChoiceButtons ----

    namespace
    {
        constexpr int kChoiceGap = 6;  // between the pills of a row
    }

    ChoiceButtons::ChoiceButtons(const juce::StringArray& labels, float fontHeightIn)
        : fontHeight(fontHeightIn)
    {
        for (int i = 0; i < labels.size(); ++i)
        {
            auto* button = buttons.add(new juce::TextButton(labels[i]));
            button->setClickingTogglesState(false);
            button->getProperties().set("fontHeight", fontHeight);
            button->onClick = [this, i] {
                if (onChoose)
                    onChoose(i);
            };
            addAndMakeVisible(button);
        }
    }

    void ChoiceButtons::setSelected(int index)
    {
        current = index;
        for (int i = 0; i < buttons.size(); ++i)
            buttons[i]->setToggleState(i == index, juce::dontSendNotification);
    }

    void ChoiceButtons::setEnabledAt(int index, bool enabled)
    {
        if (auto* button = buttons[index])
            button->setEnabled(enabled);
    }

    void ChoiceButtons::setLabel(int index, const juce::String& label)
    {
        if (auto* button = buttons[index]; button != nullptr && button->getButtonText() != label)
        {
            button->setButtonText(label);
            resized();
        }
    }

    void ChoiceButtons::setTooltipAt(int index, const juce::String& text)
    {
        if (auto* button = buttons[index])
            button->setTooltip(text);
    }

    void ChoiceButtons::setLitColour(juce::Colour colour)
    {
        for (auto* button : buttons)
            button->setColour(juce::TextButton::buttonOnColourId, colour);
    }

    int ChoiceButtons::idealWidth() const
    {
        int width = 0;
        for (auto* button : buttons)
            width += juce::roundToInt(juce::GlyphArrangement::getStringWidth(font(fontHeight, true), button->getButtonText())) + 22;
        return width + kChoiceGap * std::max(0, buttons.size() - 1);
    }

    void ChoiceButtons::resized()
    {
        // Each button as wide as its text, the spare width shared out.
        auto area = getLocalBounds();
        const int gaps = kChoiceGap * std::max(0, buttons.size() - 1);
        const int natural = idealWidth() - gaps;
        const int spare = std::max(0, area.getWidth() - gaps - natural);
        int x = area.getX();
        for (int i = 0; i < buttons.size(); ++i)
        {
            const int text = juce::roundToInt(juce::GlyphArrangement::getStringWidth(font(fontHeight, true), buttons[i]->getButtonText())) + 22;
            const int width = text + spare / std::max(1, buttons.size());
            buttons[i]->setBounds(x, area.getY(), width, area.getHeight());
            x += width + kChoiceGap;
        }
    }

    // ---- StripFader ----

    namespace
    {
        // The fader is the site's ruler (deck-style.md, "The axis motif"): the value over the thumb, the line, its ticks
        // and their labels 19 px below it. The line's ends sit in from the component's sides: by default far enough
        // for the end labels to be centred under them.
        constexpr float kValueTextHeight = 18.0f;
        constexpr float kLineBelowText = 12.0f;
        constexpr float kThumbSize = 2.0f * StripFader::kThumbHalf;
        constexpr float kValueTextPad = 6.0f;  // at each side of the value's words, in their box

        void hatch(juce::Graphics& g, juce::Rectangle<float> area, juce::Colour colour)
        {
            juce::Graphics::ScopedSaveState state(g);
            g.reduceClipRegion(area.toNearestInt());
            g.setColour(colour);
            for (float x = area.getX() - area.getHeight(); x < area.getRight(); x += 6.0f)
                g.drawLine(x, area.getBottom(), x + area.getHeight(), area.getY(), 1.0f);
        }

        // "+5", "-2.5", "0" for the ruler's labels.
        juce::String percentLabel(double value)
        {
            if (std::abs(value) < 1e-9)
                return "0";
            juce::String text(std::abs(value), std::abs(value - std::round(value)) < 1e-9 ? 0 : 2);
            if (text.containsChar('.'))
                text = text.trimCharactersAtEnd("0").trimCharactersAtEnd(".");
            return (value > 0.0 ? "+" : "-") + text;
        }
    }

    StripFader::StripFader()
    {
        setRepaintsOnMouseActivity(false);
        setMouseCursor(juce::MouseCursor::LeftRightResizeCursor);
        setWantsKeyboardFocus(false);
    }

    void StripFader::setRange(double newLow, double newHigh, double newStep)
    {
        if (!(newHigh > newLow))
            return;
        if (newLow == low && newHigh == high && newStep == step)
            return;
        low = newLow;
        high = newHigh;
        step = newStep > 0.0 ? newStep : 0.05;
        repaint();
    }

    void StripFader::setValue(double percent)
    {
        if (percent == current || !std::isfinite(percent))
            return;
        current = percent;
        repaint();
    }

    void StripFader::setValueText(const juce::String& text)
    {
        if (text == valueText)
            return;
        valueText = text;
        repaint();
    }

    void StripFader::setEndTexts(const juce::String& lowLabel, const juce::String& highLabel)
    {
        if (lowLabel == lowText && highLabel == highText)
            return;
        lowText = lowLabel;
        highText = highLabel;
        repaint();
    }

    void StripFader::setShading(double from, double to)
    {
        if (from == shadeFrom && to == shadeTo)
            return;
        shadeFrom = from;
        shadeTo = to;
        repaint();
    }

    void StripFader::setUnreachableBelow(double percent)
    {
        if (percent == unreachableBelow)
            return;
        unreachableBelow = percent;
        repaint();
    }

    void StripFader::setSideInset(float pixels)
    {
        const float next = std::max(0.0f, pixels);
        if (next == sideInset)
            return;
        sideInset = next;
        repaint();
    }

    float StripFader::lineY() const
    {
        return std::min(kValueTextHeight + kLineBelowText, static_cast<float>(getHeight()) - 14.0f);
    }

    juce::Rectangle<float> StripFader::trackArea() const
    {
        // Where a press takes the fader: the line's length, a thumb's height around it.
        const float y = lineY();
        const float width = std::max(10.0f, static_cast<float>(getWidth()) - 2.0f * sideInset);
        return {sideInset, y - 10.0f, width, 20.0f};
    }

    float StripFader::xForPercent(double percent) const
    {
        const auto track = trackArea();
        const double t = (std::clamp(percent, low, high) - low) / (high - low);
        return track.getX() + static_cast<float>(t) * track.getWidth();
    }

    double StripFader::percentForX(float x) const
    {
        const auto track = trackArea();
        const double t = track.getWidth() > 0.0f ? (x - track.getX()) / track.getWidth() : 0.5;
        return low + std::clamp(t, 0.0, 1.0) * (high - low);
    }

    void StripFader::paint(juce::Graphics& g)
    {
        const auto track = trackArea();
        const float y = lineY();
        const auto band = juce::Rectangle<float>(track.getX(), y - 9.0f, track.getWidth(), 21.0f);
        // With less than its usual inset the ruler keeps its words inside the component: see the class.
        const bool toTheSides = sideInset < kDefaultSideInset;
        const float fullWidth = static_cast<float>(getWidth());

        // The parts that cannot be reached (the parameter's floor) or honoured now (6.6.3, 8.8: the warning colour).
        if (unreachableBelow > low)
            hatch(g, band.withRight(xForPercent(unreachableBelow)), tokens::slate);
        if (shadeTo > shadeFrom)
        {
            const float x0 = xForPercent(std::max(shadeFrom, low));
            const float x1 = xForPercent(std::min(shadeTo, high));
            if (x1 > x0)
            {
                const auto shaded = band.withLeft(x0).withRight(x1);
                g.setColour(tokens::red.withAlpha(0.10f));
                g.fillRect(shaded);
                hatch(g, shaded, tokens::red.withAlpha(0.45f));
            }
        }

        // The ruler: the range's ends and its major steps labelled, minor ticks between.
        const auto ticks = rulerTicks(low, high, 4, [this](double v) {
            if (std::abs(v - low) < 1e-9 && lowText.isNotEmpty())
                return lowText;
            if (std::abs(v - high) < 1e-9 && highText.isNotEmpty())
                return highText;
            return percentLabel(v);
        });
        drawRuler(g, track.getX(), track.getRight(), y, low, high, ticks, 11.5f, 0.0f, toTheSides ? fullWidth : 0.0f);

        // The thumb: a silver square on the line; steel at an end when the value lies outside the range.
        const bool inside = current >= low && current <= high;
        const float x = xForPercent(current);
        g.setColour(tokens::night);
        g.fillRect(juce::Rectangle<float>(kThumbSize + 4.0f, kThumbSize + 4.0f).withCentre({x, y + 0.5f}));
        drawSilverSquare(g, {x, y + 0.5f}, kThumbSize, inside ? tokens::silver : tokens::steel);

        // The value, over the thumb, kept inside the component.
        g.setFont(styleFont(Face::SemiBold, 14.5f, 0.0f, true));
        const float textWidth = juce::GlyphArrangement::getStringWidth(g.getCurrentFont(), valueText) + 2.0f * kValueTextPad;
        // Its box inside the component; or, to the sides, its words.
        const float spare = toTheSides ? kValueTextPad : 0.0f;
        const float left = std::clamp(x - textWidth * 0.5f, -spare, std::max(-spare, fullWidth - textWidth + spare));
        g.setColour(inside ? tokens::light : tokens::steel);
        g.drawText(valueText, juce::Rectangle<float>(left, 0.0f, textWidth, kValueTextHeight), juce::Justification::centred);
    }

    void StripFader::anchor(float x, bool fine)
    {
        fineMode = fine;
        anchorX = x;
        anchorValue = current;
    }

    void StripFader::moveTo(float x, bool fine)
    {
        if (fine != fineMode)
            anchor(x, fine);
        double target = 0.0;
        if (fineMode)
        {
            const double steps = std::round(static_cast<double>(x - anchorX) / kPixelsPerFineStep);
            target = std::round(anchorValue / step) * step + steps * step;
        }
        else
        {
            target = percentForX(x) + grabOffset;
        }
        target = std::clamp(target, low, high);
        if (onMove)
            onMove(target, fineMode);
    }

    void StripFader::mouseDown(const juce::MouseEvent& e)
    {
        if (!e.mods.isLeftButtonDown() || !isEnabled())
            return;
        dragging = true;
        if (onDragStart)
            onDragStart();
        const float x = e.position.x;
        const bool onThumb = std::abs(x - xForPercent(current)) <= 6.0f && current >= low && current <= high;
        grabOffset = onThumb ? current - percentForX(x) : 0.0;
        anchor(x, e.mods.isShiftDown());
        if (!onThumb && !fineMode)
            moveTo(x, false);
    }

    void StripFader::mouseDrag(const juce::MouseEvent& e)
    {
        if (dragging)
            moveTo(e.position.x, e.mods.isShiftDown());
    }

    void StripFader::mouseUp(const juce::MouseEvent&)
    {
        if (!dragging)
            return;
        dragging = false;
        if (onDragEnd)
            onDragEnd();
    }

    void StripFader::mouseDoubleClick(const juce::MouseEvent&)
    {
        if (onReset)
            onReset();
    }

    float StripFader::wheelTurn(const juce::MouseWheelDetails& wheel, bool shift, bool shiftTurnsSideways)
    {
        // Up or right is up (as JUCE's own sliders read it); a wheel the system turned sideways for Shift, as it was.
        const bool turnedForShift = shiftTurnsSideways && shift && !wheel.isSmooth && wheel.deltaY == 0.0f;
        float delta = std::abs(wheel.deltaY) > std::abs(wheel.deltaX) ? wheel.deltaY
                      : turnedForShift                                 ? wheel.deltaX
                                                                       : -wheel.deltaX;
        if (wheel.isReversed)
            delta = -delta;
        return delta;
    }

    void StripFader::mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel)
    {
        const bool shift = e.mods.isShiftDown();
        const float delta = wheelTurn(wheel, shift);
        if (delta == 0.0f || dragging || wheel.isInertial)
            return;
        // One step for each notch's worth of the wheel, the count starting again when it turns. Whatever is left over
        // counts towards the next notch, but one message makes one step at most, however many notches it carries: a
        // fast spin does not run through the grid.
        const float notch = wheel.isSmooth ? kSmoothNotch : kWheelNotch;
        if ((wheelSum > 0.0f) != (delta > 0.0f))
            wheelSum = 0.0f;
        wheelSum += delta;
        if (std::abs(wheelSum) < notch * 0.999f)
            return;
        wheelSum -= std::copysign(notch, wheelSum);
        if (std::abs(wheelSum) >= notch * 0.999f)
            wheelSum = 0.0f;
        if (onStep)
            onStep(delta > 0.0f ? 1 : -1, shift);
    }

    void StripFader::modifierKeysChanged(const juce::ModifierKeys& modifiers)
    {
        if (dragging && modifiers.isShiftDown() != fineMode)
            anchor(getMouseXYRelative().toFloat().x, modifiers.isShiftDown());
    }

    // ---- QuestionBox ----

    QuestionBox::QuestionBox()
    {
        setVisible(false);
        setAlwaysOnTop(true);
        cancel.getProperties().set("fontHeight", 14.0f);
        cancel.onClick = [this] { answer(-1); };
        addAndMakeVisible(cancel);
        for (int i = 0; i < kMaxAnswers; ++i)
        {
            auto& button = answerButtons[i];
            button.getProperties().set("fontHeight", 14.0f);
            button.setClickingTogglesState(false);
            button.setToggleState(true, juce::dontSendNotification);  // drawn as a selected pill: the answers lead
            button.onClick = [this, i] { answer(i); };
            addChildComponent(button);
        }
    }

    void QuestionBox::ask(const juce::String& title, const juce::String& question, const juce::StringArray& labels,
                          std::function<void(int)> onAnswer)
    {
        jassert(labels.size() <= kMaxAnswers);
        titleText = title;
        questionText = question;
        callback = std::move(onAnswer);
        answerCount = std::min(labels.size(), kMaxAnswers);
        for (int i = 0; i < kMaxAnswers; ++i)
        {
            answerButtons[i].setButtonText(i < answerCount ? labels[i] : juce::String());
            answerButtons[i].setVisible(i < answerCount);
        }
        if (auto* parent = getParentComponent())
            setBounds(parent->getLocalBounds());
        setVisible(true);
        toFront(false);
        resized();
        repaint();
    }

    void QuestionBox::dismiss()
    {
        setVisible(false);
        callback = nullptr;
    }

    void QuestionBox::answer(int index)
    {
        auto done = std::move(callback);
        callback = nullptr;
        setVisible(false);
        if (done)
            done(index);
    }

    juce::Rectangle<int> QuestionBox::boxArea() const
    {
        const int width = std::min(getWidth() - 40, 600);
        const int height = answerCount > 2 ? 104 + 40 * answerCount : 136;
        return getLocalBounds().withSizeKeepingCentre(width, std::min(getHeight() - 20, height));
    }

    void QuestionBox::paint(juce::Graphics& g)
    {
        g.fillAll(tokens::night.withAlpha(0.72f));
        const auto box = boxArea().toFloat();
        juce::Path outline;
        outline.addRoundedRectangle(box, 12.0f);
        juce::DropShadow(juce::Colours::black.withAlpha(0.35f), 24, {0, 8}).drawForPath(g, outline);
        g.setColour(tokens::raised);
        g.fillPath(outline);
        g.setColour(tokens::line);
        g.drawRoundedRectangle(box.reduced(0.5f), 12.0f, 1.0f);

        auto text = box.reduced(20.0f, 14.0f);
        drawHeading(g, titleText, text.removeFromTop(16.0f));
        g.setColour(tokens::light);
        g.setFont(font(16.0f, true));
        g.drawFittedText(questionText, text.removeFromTop(30.0f).toNearestInt(), juce::Justification::centredLeft, 2);
    }

    void QuestionBox::resized()
    {
        auto box = boxArea().reduced(18, 14);
        box.removeFromTop(56);
        auto buttonsArea = box;
        if (answerCount > 2)
        {
            for (int i = 0; i < answerCount; ++i)
            {
                answerButtons[i].setBounds(buttonsArea.removeFromTop(32));
                buttonsArea.removeFromTop(8);
            }
            cancel.setBounds(buttonsArea.removeFromTop(30).removeFromRight(110));
        }
        else
        {
            auto row = buttonsArea.removeFromTop(34);
            cancel.setBounds(row.removeFromRight(100));
            row.removeFromRight(10);
            const int each = answerCount == 0 ? 0 : (row.getWidth() - 10 * (answerCount - 1)) / answerCount;
            for (int i = 0; i < answerCount; ++i)
            {
                answerButtons[i].setBounds(row.removeFromLeft(each));
                row.removeFromLeft(10);
            }
        }
    }

    void QuestionBox::mouseDown(const juce::MouseEvent& e)
    {
        // A click beside the box is Cancel.
        if (!boxArea().contains(e.getPosition()))
            answer(-1);
    }
}
