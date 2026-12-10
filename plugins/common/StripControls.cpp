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
        case strip::Tone::Normal: return palette::text;
        case strip::Tone::Dim: return palette::dim;
        case strip::Tone::Accent: return palette::accent;
        case strip::Tone::Good: return palette::good;
        case strip::Tone::Warning: return palette::warning;
        case strip::Tone::Hint: return palette::hint;
        }
        return palette::text;
    }

    juce::Font font(float height, bool bold)
    {
        return juce::Font(juce::FontOptions(height, bold ? juce::Font::bold : juce::Font::plain));
    }

    StripLookAndFeel::StripLookAndFeel()
    {
        setColour(juce::ResizableWindow::backgroundColourId, palette::background);
        setColour(juce::Label::textColourId, palette::text);
        setColour(juce::Label::backgroundColourId, juce::Colours::transparentBlack);
        setColour(juce::Label::outlineColourId, juce::Colours::transparentBlack);
        setColour(juce::Label::textWhenEditingColourId, palette::text);
        setColour(juce::Label::backgroundWhenEditingColourId, palette::field);
        setColour(juce::Label::outlineWhenEditingColourId, palette::accent);
        setColour(juce::TextEditor::backgroundColourId, palette::field);
        setColour(juce::TextEditor::textColourId, palette::text);
        setColour(juce::TextEditor::highlightColourId, palette::accent.withAlpha(0.35f));
        setColour(juce::TextEditor::highlightedTextColourId, palette::text);
        setColour(juce::TextEditor::outlineColourId, palette::fieldEdge);
        setColour(juce::TextEditor::focusedOutlineColourId, palette::accent);
        setColour(juce::CaretComponent::caretColourId, palette::accent);
        setColour(juce::TextButton::buttonColourId, palette::button);
        setColour(juce::TextButton::buttonOnColourId, palette::accent);
        setColour(juce::TextButton::textColourOffId, palette::buttonText);
        setColour(juce::TextButton::textColourOnId, juce::Colour(0xff17191d));
        setColour(juce::PopupMenu::backgroundColourId, palette::panel);
        setColour(juce::PopupMenu::textColourId, palette::text);
        setColour(juce::PopupMenu::highlightedBackgroundColourId, palette::accent.withAlpha(0.8f));
        setColour(juce::PopupMenu::highlightedTextColourId, juce::Colour(0xff17191d));
        setColour(juce::TooltipWindow::backgroundColourId, palette::panel);
        setColour(juce::TooltipWindow::textColourId, palette::text);
        setColour(juce::TooltipWindow::outlineColourId, palette::fieldEdge);
    }

    void StripLookAndFeel::drawButtonBackground(juce::Graphics& g, juce::Button& button, const juce::Colour& background,
                                                bool highlighted, bool down)
    {
        auto area = button.getLocalBounds().toFloat().reduced(0.5f);
        juce::Colour fill = background;
        if (!button.isEnabled())
            fill = fill.withMultipliedAlpha(0.45f);
        else if (down)
            fill = fill.brighter(0.25f);
        else if (highlighted)
            fill = fill.brighter(0.12f);
        g.setColour(fill);
        g.fillRoundedRectangle(area, 4.0f);
        g.setColour(button.getToggleState() ? fill.brighter(0.2f) : palette::panelEdge.brighter(0.1f));
        g.drawRoundedRectangle(area, 4.0f, 1.0f);
    }

    juce::Font StripLookAndFeel::getTextButtonFont(juce::TextButton& button, int buttonHeight)
    {
        const auto stored = button.getProperties()["fontHeight"];
        const float height = stored.isVoid() ? std::min(14.0f, static_cast<float>(buttonHeight) * 0.6f)
                                             : static_cast<float>(static_cast<double>(stored));
        return font(height, button.getToggleState());
    }

    void StripLookAndFeel::fillTextEditorBackground(juce::Graphics& g, int width, int height, juce::TextEditor& editor)
    {
        g.setColour(editor.findColour(juce::TextEditor::backgroundColourId));
        g.fillRoundedRectangle(juce::Rectangle<float>(0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height)), 3.0f);
    }

    void StripLookAndFeel::drawTextEditorOutline(juce::Graphics& g, int width, int height, juce::TextEditor& editor)
    {
        const bool focused = editor.hasKeyboardFocus(true) && !editor.isReadOnly();
        g.setColour(focused ? palette::accent : palette::fieldEdge);
        g.drawRoundedRectangle(juce::Rectangle<float>(0.5f, 0.5f, static_cast<float>(width) - 1.0f, static_cast<float>(height) - 1.0f),
                               3.0f, focused ? 1.5f : 1.0f);
    }

    juce::Font StripLookAndFeel::getPopupMenuFont()
    {
        return font(14.0f);
    }

    // ---- Caption ----

    Caption::Caption(const juce::String& text, float height, bool bold)
        : juce::Label({}, text)
    {
        setFont(ui::font(height, bold));
        setColour(juce::Label::textColourId, palette::dim);
        setJustificationType(juce::Justification::centredLeft);
        setBorderSize(juce::BorderSize<int>(0, 2, 0, 2));
        setInterceptsMouseClicks(false, false);
    }

    // ---- ValueField ----

    ValueField::ValueField()
    {
        value.setEditable(true, false, false);
        value.setJustificationType(juce::Justification::centred);
        value.setFont(font(15.0f));
        value.setBorderSize(juce::BorderSize<int>(1, 4, 1, 4));
        value.setColour(juce::Label::textColourId, palette::text);
        value.onTextChange = [this] {
            if (onCommit)
                onCommit(value.getText());
        };
        value.onEditorShow = [this] {
            if (auto* editor = value.getCurrentTextEditor())
            {
                editor->setJustification(juce::Justification::centred);
                editor->setFont(value.getFont());
                editor->setSelectAllWhenFocused(true);
                editor->selectAll();
            }
        };
        addAndMakeVisible(value);

        tag.setFont(font(11.5f, true));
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
        value.setFont(font(height));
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

    void ValueField::resized()
    {
        auto area = getLocalBounds();
        value.setBounds(area.removeFromLeft(std::min(valueWidth, area.getWidth())));
        tag.setBounds(area);
    }

    void ValueField::paint(juce::Graphics& g)
    {
        const auto box = value.getBounds().toFloat().reduced(0.5f);
        if (editable)
        {
            g.setColour(palette::field);
            g.fillRoundedRectangle(box, 3.0f);
            g.setColour(palette::fieldEdge);
            g.drawRoundedRectangle(box, 3.0f, 1.0f);
        }
        if (value.getText().isEmpty() && placeholder.isNotEmpty() && !value.isBeingEdited())
        {
            g.setColour(palette::faint);
            g.setFont(font(13.0f));
            g.drawFittedText(placeholder, value.getBounds().reduced(4, 0), juce::Justification::centred, 1);
        }
    }

    // ---- ChoiceButtons ----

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
            width += juce::roundToInt(juce::GlyphArrangement::getStringWidth(font(fontHeight, true), button->getButtonText())) + 18;
        return width + 3 * std::max(0, buttons.size() - 1);
    }

    void ChoiceButtons::resized()
    {
        // Each button as wide as its text, the spare width shared out.
        auto area = getLocalBounds();
        const int gaps = 3 * std::max(0, buttons.size() - 1);
        const int natural = idealWidth() - gaps;
        const int spare = std::max(0, area.getWidth() - gaps - natural);
        int x = area.getX();
        for (int i = 0; i < buttons.size(); ++i)
        {
            const int text = juce::roundToInt(juce::GlyphArrangement::getStringWidth(font(fontHeight, true), buttons[i]->getButtonText())) + 18;
            const int width = text + spare / std::max(1, buttons.size());
            buttons[i]->setBounds(x, area.getY(), width, area.getHeight());
            x += width + 3;
        }
    }

    // ---- StripFader ----

    namespace
    {
        constexpr float kEndLabelWidth = 40.0f;
        constexpr float kValueTextHeight = 17.0f;
        constexpr float kTrackHeight = 8.0f;

        void hatch(juce::Graphics& g, juce::Rectangle<float> area, juce::Colour colour)
        {
            juce::Graphics::ScopedSaveState state(g);
            g.reduceClipRegion(area.toNearestInt());
            g.setColour(colour);
            for (float x = area.getX() - area.getHeight(); x < area.getRight(); x += 6.0f)
                g.drawLine(x, area.getBottom(), x + area.getHeight(), area.getY(), 1.4f);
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

    juce::Rectangle<float> StripFader::trackArea() const
    {
        auto area = getLocalBounds().toFloat();
        area.removeFromTop(kValueTextHeight);
        area = area.withTrimmedLeft(kEndLabelWidth).withTrimmedRight(kEndLabelWidth);
        return area.withSizeKeepingCentre(area.getWidth(), std::min(area.getHeight(), 20.0f));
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
        const float mid = track.getCentreY();
        const auto bar = juce::Rectangle<float>(track.getX(), mid - kTrackHeight * 0.5f, track.getWidth(), kTrackHeight);

        // The track, and the parts that cannot be reached or honoured.
        g.setColour(palette::field);
        g.fillRoundedRectangle(bar, 3.0f);
        if (unreachableBelow > low)
        {
            const float x = xForPercent(unreachableBelow);
            hatch(g, track.withRight(x), palette::faint);
        }
        if (shadeTo > shadeFrom)
        {
            const float x0 = xForPercent(std::max(shadeFrom, low));
            const float x1 = xForPercent(std::min(shadeTo, high));
            if (x1 > x0)
            {
                const auto shaded = juce::Rectangle<float>(x0, track.getY(), x1 - x0, track.getHeight());
                g.setColour(palette::warning.withAlpha(0.12f));
                g.fillRect(shaded);
                hatch(g, shaded, palette::warning.withAlpha(0.55f));
            }
        }
        g.setColour(palette::fieldEdge);
        g.drawRoundedRectangle(bar, 3.0f, 1.0f);

        // Ticks: the ends, 0 when it is inside, and quarters.
        g.setColour(palette::faint);
        for (int i = 1; i < 4; ++i)
        {
            const float x = track.getX() + track.getWidth() * static_cast<float>(i) / 4.0f;
            g.drawVerticalLine(juce::roundToInt(x), track.getY() + 3.0f, track.getY() + 6.0f);
            g.drawVerticalLine(juce::roundToInt(x), track.getBottom() - 6.0f, track.getBottom() - 3.0f);
        }
        if (low < 0.0 && high > 0.0)
        {
            const float zero = xForPercent(0.0);
            g.setColour(palette::dim);
            g.fillRect(juce::Rectangle<float>(zero - 1.0f, track.getY(), 2.0f, track.getHeight()));
        }

        // The end labels.
        g.setColour(palette::dim);
        g.setFont(font(13.0f));
        g.drawText(lowText, juce::Rectangle<float>(0.0f, track.getY(), kEndLabelWidth - 4.0f, track.getHeight()),
                   juce::Justification::centredRight);
        g.drawText(highText, juce::Rectangle<float>(track.getRight() + 4.0f, track.getY(), kEndLabelWidth - 4.0f, track.getHeight()),
                   juce::Justification::centredLeft);

        // The thumb, at the value; dimmed at an end when the value lies outside the range.
        const bool inside = current >= low && current <= high;
        const float x = xForPercent(current);
        const auto thumb = juce::Rectangle<float>(x - 4.0f, track.getY(), 8.0f, track.getHeight());
        g.setColour(inside ? palette::accent : palette::dim);
        g.fillRoundedRectangle(thumb, 2.0f);
        g.setColour(palette::background);
        g.drawVerticalLine(juce::roundToInt(x), thumb.getY() + 3.0f, thumb.getBottom() - 3.0f);

        // The value, over the thumb, kept inside the component.
        g.setFont(font(14.0f, true));
        const float textWidth = juce::GlyphArrangement::getStringWidth(g.getCurrentFont(), valueText) + 12.0f;
        const float left = std::clamp(x - textWidth * 0.5f, 0.0f, std::max(0.0f, static_cast<float>(getWidth()) - textWidth));
        g.setColour(inside ? palette::text : palette::dim);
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
            onMove(target);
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

    void StripFader::mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails& wheel)
    {
        const float delta = std::abs(wheel.deltaY) > std::abs(wheel.deltaX) ? wheel.deltaY : -wheel.deltaX;
        if (delta == 0.0f || dragging)
            return;
        const double target = std::clamp(std::round(current / step) * step + (delta > 0.0f ? step : -step), low, high);
        if (onDragStart)
            onDragStart();
        if (onMove)
            onMove(target);
        if (onDragEnd)
            onDragEnd();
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
            button.setColour(juce::TextButton::buttonColourId, palette::accent.withAlpha(0.25f));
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
        g.fillAll(juce::Colours::black.withAlpha(0.55f));
        const auto box = boxArea().toFloat();
        g.setColour(palette::panel);
        g.fillRoundedRectangle(box, 8.0f);
        g.setColour(palette::accent);
        g.drawRoundedRectangle(box.reduced(0.5f), 8.0f, 1.5f);

        auto text = box.reduced(18.0f, 14.0f);
        g.setColour(palette::dim);
        g.setFont(font(12.5f, true));
        g.drawText(titleText, text.removeFromTop(16.0f), juce::Justification::centredLeft);
        g.setColour(palette::text);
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
