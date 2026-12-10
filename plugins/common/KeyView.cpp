#include "common/KeyView.h"

#include "spool_core/Units.h"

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

    KeyView::KeyView()
    {
        caption.setFont(ui::font(12.5f, true));
        addAndMakeVisible(caption);

        key.setValueWidth(118);
        key.setPlaceholder("type a key");
        key.setTooltip("The source key: a note name (\"A min\", \"F#m\") or a Camelot code (\"8A\"); empty for none");
        key.onCommit = [this](const juce::String& t) { if (onKeyTyped) onKeyTyped(t); };
        addAndMakeVisible(key);

        tuning.setValueWidth(80);
        tuning.setFontHeight(13.5f);
        tuning.setTooltip("The source's tuning: cents (\"+7.85\") or A4 in Hz (\"442 Hz\")");
        tuning.onCommit = [this](const juce::String& t) { if (onTuningTyped) onTuningTyped(t); };
        addAndMakeVisible(tuning);

        arrow.setJustificationType(juce::Justification::centred);
        addAndMakeVisible(arrow);

        reading.setFont(ui::font(16.0f, true));
        reading.setJustificationType(juce::Justification::centredLeft);
        reading.setMinimumHorizontalScale(0.85f);
        reading.setInterceptsMouseClicks(false, false);
        addAndMakeVisible(reading);

        a4.setFont(ui::font(14.0f));
        a4.setColour(juce::Label::textColourId, ui::palette::text);
        a4.setJustificationType(juce::Justification::centredLeft);
        a4.setInterceptsMouseClicks(false, false);
        addAndMakeVisible(a4);

        advice.setFont(ui::font(13.0f));
        advice.setColour(juce::Label::textColourId, ui::palette::dim);
        advice.setJustificationType(juce::Justification::centredLeft);
        advice.setMinimumHorizontalScale(0.8f);
        advice.setInterceptsMouseClicks(false, false);
        addAndMakeVisible(advice);
    }

    void KeyView::setContent(const Content& content)
    {
        key.setText(content.typedKey);
        tuning.setText(content.tuning);
        reading.setColour(juce::Label::textColourId, ui::toneColour(content.readingTone));
        if (reading.getText() != content.reading)
            reading.setText(content.reading, juce::dontSendNotification);
        if (a4.getText() != content.a4)
            a4.setText(content.a4, juce::dontSendNotification);
        if (advice.getText() != content.advice)
            advice.setText(content.advice, juce::dontSendNotification);
    }

    void KeyView::resized()
    {
        auto area = getLocalBounds();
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
