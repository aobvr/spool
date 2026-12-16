#include "common/KeyView.h"

#include "spool_core/Units.h"

#include <algorithm>
#include <cmath>
#include <format>

namespace spool::common
{
    namespace
    {
        // "+1 st +19.4 c", "0 st -40.3 c", "+1 st exactly".
        std::string intervalPart(int semitones, double residual)
        {
            const std::string n = semitones == 0 ? std::string("0 st") : std::format("{:+d} st", semitones);
            return n + " " + units::formatFixed(residual, 1, true) + " c";
        }

        // The compact layout (KeyView::Layout::Compact), 280 px wide: the caption, the key field and the arrow; the
        // reading takes the rest of the first line, the advice the line under it from the key field on.
        constexpr int kCompactCaptionWidth = 30;
        constexpr int kCompactKeyWidth = 78;
        constexpr int kCompactArrowWidth = 18;
        constexpr int kCompactTopHeight = 28;
        constexpr float kCompactReadingHeight = 14.5f;  // on one line
        constexpr float kCompactReadingSmall = 13.0f;   // on two: 2 x 13 px fit the first line's 28 px

        juce::Font readingFont(float height)
        {
            return ui::styleFont(ui::Face::SemiBold, height, 0.0f, true);
        }

        // "between F# min (11A) +45.0 c and G min (6A) -55.0 c" with every space but the one before "and" made
        // non-breaking, so two lines break between the two keys and never inside one.
        juce::String breakingBetweenKeys(const juce::String& reading)
        {
            const juce::juce_wchar noBreakSpace = 0x00a0;
            const int split = reading.lastIndexOf(" and ");
            if (split < 0)
                return reading;
            return reading.substring(0, split).replaceCharacter(' ', noBreakSpace) + " "
                   + reading.substring(split + 1).replaceCharacter(' ', noBreakSpace);
        }
    }

    KeyReading readKey(std::optional<keys::Key> source, double totalRatio, double tuningCents, keys::Notation notation,
                       bool showingBoth)
    {
        KeyReading out;
        // Without a source key the reading is about the transposition alone, so the key only names it.
        out.reading = keys::readKey(source.value_or(keys::Key{}), totalRatio, tuningCents);
        const keys::KeyReading& r = out.reading;
        if (!std::isfinite(r.totalCents))
        {
            out.text = "-";
            out.a4 = "A4 = -";
            return out;
        }

        out.both = keys::showBothNeighbours(r.residualCents, showingBoth);
        out.a4 = keys::a4Text(r.a4EquivalentHz);
        if (source.has_value())
        {
            out.text = keys::readingText(r, out.both, notation);
            return out;
        }

        if (r.exact())
        {
            out.text = (r.semitones == 0 ? std::string("0 st") : std::format("{:+d} st", r.semitones)) + " exactly";
            return out;
        }
        if (!out.both)
        {
            out.text = intervalPart(r.semitones, r.residualCents);
            return out;
        }
        // Lower first, as readingText does for keys.
        const std::string nearest = intervalPart(r.semitones, r.residualCents);
        const std::string other = intervalPart(r.otherSemitones(), r.otherResidualCents());
        out.text = r.otherSemitones() < r.semitones ? "between " + other + " and " + nearest
                                                    : "between " + nearest + " and " + other;
        return out;
    }

    KeyReading KeyReadout::update(std::optional<keys::Key> source, double totalRatio, double tuningCents,
                                  keys::Notation notation)
    {
        KeyReading reading = readKey(source, totalRatio, tuningCents, notation, both_);
        both_ = reading.both;
        return reading;
    }

    std::string typedKeyText(const juce::String& storedKey, keys::Notation notation)
    {
        if (storedKey.trim().isEmpty())
            return {};
        const auto key = keys::parseKey(storedKey.toStdString());
        return key.has_value() ? keys::keyText(*key, notation) : storedKey.toStdString();
    }

    // ---- KeyView ----

    KeyView::KeyView(Layout layoutToUse)
        : layout(layoutToUse)
    {
        const bool compact = layout == Layout::Compact;
        const bool keyParts = layout != Layout::Tuning;    // the caption, the key, the arrow, the reading, the advice
        const bool tuningParts = layout != Layout::Compact;  // the tuning and the equivalent A4
        const auto add = [this](juce::Component& part, bool shown) {
            addChildComponent(part);
            part.setVisible(shown);
        };
        add(caption, keyParts);

        key.setValueWidth(118);
        key.setPlaceholder("type a key");
        key.setTooltip("The source key: a note name (\"A min\", \"F#m\") or a Camelot code (\"8A\"); empty for none");
        key.onCommit = [this](const juce::String& t) { if (onKeyTyped) onKeyTyped(t); };
        add(key, keyParts);

        tuning.setValueWidth(80);
        tuning.setFontHeight(13.5f);
        tuning.setTooltip("The source's tuning: cents (\"+7.85\") or A4 in Hz (\"442 Hz\")");
        tuning.onCommit = [this](const juce::String& t) { if (onTuningTyped) onTuningTyped(t); };
        add(tuning, tuningParts);

        arrow.setJustificationType(juce::Justification::centred);
        add(arrow, keyParts);

        reading.setFont(readingFont(16.5f));
        reading.setJustificationType(juce::Justification::centredLeft);
        reading.setMinimumHorizontalScale(0.85f);
        reading.setInterceptsMouseClicks(false, false);
        add(reading, keyParts);

        a4.setFont(ui::valueFont(14.0f));
        a4.setColour(juce::Label::textColourId, ui::palette::text);
        a4.setJustificationType(juce::Justification::centredLeft);
        a4.setInterceptsMouseClicks(false, false);
        add(a4, tuningParts);

        advice.setFont(ui::font(13.0f));
        advice.setColour(juce::Label::textColourId, ui::palette::dim);
        advice.setJustificationType(juce::Justification::centredLeft);
        advice.setMinimumHorizontalScale(0.8f);
        advice.setInterceptsMouseClicks(false, false);
        add(advice, keyParts);

        if (compact)
        {
            key.setValueWidth(kCompactKeyWidth);
            // The reading may take two lines and be squeezed a little more; it and the advice answer the mouse, for
            // the tooltips that hold their whole texts.
            reading.setFont(readingFont(kCompactReadingHeight));
            reading.setBorderSize(juce::BorderSize<int>(1, 2, 1, 2));
            reading.setMinimumHorizontalScale(0.75f);
            reading.setInterceptsMouseClicks(true, false);
            advice.setInterceptsMouseClicks(true, false);
        }
    }

    void KeyView::setContent(const Content& content)
    {
        key.setText(content.typedKey);
        tuning.setText(content.tuning);
        reading.setColour(juce::Label::textColourId, ui::toneColour(content.readingTone));
        if (layout == Layout::Compact)
        {
            // The reading is fitted to its place; it and the advice are whole in their tooltips.
            if (readingText != content.reading)
            {
                readingText = content.reading;
                fitCompactReading();
                reading.setTooltip(content.reading);
            }
            if (advice.getTooltip() != content.advice)
                advice.setTooltip(content.advice);
        }
        else if (reading.getText() != content.reading)
        {
            reading.setText(content.reading, juce::dontSendNotification);
        }
        if (a4.getText() != content.a4)
            a4.setText(content.a4, juce::dontSendNotification);
        if (advice.getText() != content.advice)
            advice.setText(content.advice, juce::dontSendNotification);
    }

    void KeyView::fitCompactReading()
    {
        // On one line at the larger size when it fits there; otherwise smaller, on two lines that break between the
        // two keys.
        const float room = static_cast<float>(reading.getBorderSize().subtractedFrom(reading.getLocalBounds()).getWidth());
        const bool oneLine = juce::GlyphArrangement::getStringWidth(readingFont(kCompactReadingHeight), readingText) <= room;
        const juce::String shown = oneLine ? readingText : breakingBetweenKeys(readingText);
        const juce::Font font = readingFont(oneLine ? kCompactReadingHeight : kCompactReadingSmall);
        if (reading.getFont() != font)
            reading.setFont(font);
        if (reading.getText() != shown)
            reading.setText(shown, juce::dontSendNotification);
    }

    void KeyView::resized()
    {
        auto area = getLocalBounds();
        if (layout == Layout::Compact)
        {
            auto line = area.removeFromTop(std::min(area.getHeight(), kCompactTopHeight));
            caption.setBounds(line.removeFromLeft(kCompactCaptionWidth));
            key.setBounds(line.removeFromLeft(kCompactKeyWidth));
            arrow.setBounds(line.removeFromLeft(kCompactArrowWidth));
            reading.setBounds(line);
            advice.setBounds(area.withTrimmedLeft(kCompactCaptionWidth));
            fitCompactReading();
            return;
        }
        if (layout == Layout::Tuning)
        {
            tuning.setBounds(area.removeFromLeft(80));
            area.removeFromLeft(8);
            a4.setBounds(area);
            return;
        }
        auto top = area.removeFromTop(30);
        caption.setBounds(top.removeFromLeft(56));
        key.setBounds(top.removeFromLeft(118));
        top.removeFromLeft(6);
        tuning.setBounds(top.removeFromLeft(80));
        arrow.setBounds(top.removeFromLeft(30));
        a4.setBounds(top.removeFromRight(112));
        reading.setBounds(top);
        advice.setBounds(area.withTrimmedLeft(56));
    }
}
