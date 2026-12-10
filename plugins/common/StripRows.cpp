#include "common/StripRows.h"

#include "spool_core/Units.h"

#include <string>

namespace spool::common::ui
{
    namespace
    {
        // Lays out "<unit> [field]" pairs from the left.
        void place(juce::Rectangle<int>& row, juce::Component& unit, int unitWidth, juce::Component& field, int fieldWidth, int gap)
        {
            unit.setBounds(row.removeFromLeft(unitWidth));
            field.setBounds(row.removeFromLeft(fieldWidth));
            row.removeFromLeft(gap);
        }
    }

    // ---- TotalRow ----

    TotalRow::TotalRow(const juce::String& captionText)
        : caption(captionText, 12.5f, true)
    {
        addAndMakeVisible(caption);
        const auto field = [this](ValueField& f, Caption& unit, int width, const juce::String& tooltip) {
            f.setValueWidth(width);
            f.setTooltip(tooltip);
            unit.setJustificationType(juce::Justification::centredRight);
            addAndMakeVisible(unit);
            addAndMakeVisible(f);
        };
        field(percent, percentUnit, 82, "Percent: type to set the total (4 decimals)");
        field(semitones, semitonesUnit, 74, "Semitones: type to set the total (\"+1\", \"+1 st +19.4 c\")");
        field(cents, centsUnit, 82, "Cents: type to set the total");
        field(ratio, ratioUnit, 88, "Ratio: type to set the total (\"1.12\", \"15/14\")");
        field(hzFrom, hzUnit, 84, "From: A4 = 440 by default; typing it moves only the reference");
        field(hzTo, hzArrow, 84, "To: what \"from\" becomes; typing it sets the total");
        hzArrow.setJustificationType(juce::Justification::centred);

        percent.onCommit = [this](const juce::String& t) { if (onTotalTyped) onTotalTyped(strip::Field::Percent, t); };
        semitones.onCommit = [this](const juce::String& t) { if (onTotalTyped) onTotalTyped(strip::Field::Semitones, t); };
        cents.onCommit = [this](const juce::String& t) { if (onTotalTyped) onTotalTyped(strip::Field::Cents, t); };
        ratio.onCommit = [this](const juce::String& t) { if (onTotalTyped) onTotalTyped(strip::Field::Ratio, t); };
        hzFrom.onCommit = [this](const juce::String& t) { if (onHzFromTyped) onHzFromTyped(t); };
        hzTo.onCommit = [this](const juce::String& t) { if (onHzToTyped) onHzToTyped(t); };

        pairs.getProperties().set("fontHeight", 12.5f);
        pairs.setTooltip("A4 = 440, and the from -> to presets (8.2)");
        pairs.onClick = [this] { showPairs(); };
        addAndMakeVisible(pairs);
    }

    void TotalRow::setContent(const Content& content)
    {
        percent.setText(content.percent);
        semitones.setText(content.semitones);
        semitones.setTooltip("Semitones: " + content.semitonesAndCents);
        cents.setText(content.cents);
        ratio.setText(content.ratio);
        hzFrom.setText(content.hzFrom);
        hzTo.setText(content.hzTo);
    }

    void TotalRow::showPairs()
    {
        juce::PopupMenu menu;
        menu.addSectionHeader("Hz pair");
        menu.addItem(1, "A4 = 440: what A4 becomes");
        for (std::size_t i = 0; i < units::kHzPairPresets.size(); ++i)
            menu.addItem(static_cast<int>(i) + 2, juce::String(std::string(units::kHzPairPresets[i].label)));

        juce::Component::SafePointer<TotalRow> safe(this);
        auto options = juce::PopupMenu::Options().withTargetComponent(&pairs);
        if (auto* top = getTopLevelComponent())
            options = options.withParentComponent(top);
        menu.showMenuAsync(options, [safe](int result) {
            if (safe == nullptr || result == 0 || !safe->onHzPreset)
                return;
            safe->onHzPreset(result == 1 ? -1 : result - 2);
        });
    }

    void TotalRow::resized()
    {
        auto row = getLocalBounds();
        caption.setBounds(row.removeFromLeft(56));
        place(row, percentUnit, 18, percent, 82, 10);
        place(row, semitonesUnit, 22, semitones, 74, 10);
        place(row, centsUnit, 14, cents, 82, 10);
        place(row, ratioUnit, 14, ratio, 88, 22);
        hzUnit.setBounds(row.removeFromLeft(24));
        hzFrom.setBounds(row.removeFromLeft(84));
        hzArrow.setBounds(row.removeFromLeft(26));
        hzTo.setBounds(row.removeFromLeft(84));
        row.removeFromLeft(6);
        pairs.setBounds(row.removeFromLeft(54).reduced(0, 2));
    }

    // ---- FaderRow ----

    FaderRow::FaderRow(const juce::String& captionText)
        : caption(captionText, 12.5f, true)
    {
        addAndMakeVisible(caption);
        addAndMakeVisible(fader);
        addAndMakeVisible(ranges);
        ranges.setTooltipAt(4, "WIDE: -75 % .. +100 % (8.5)");
        ranges.setTooltipAt(5, "custom: +/-1 % to +/-100 %, typed beside it");
        custom.setValueWidth(46);
        custom.setFontHeight(13.5f);
        custom.setTooltip("The custom span, +/- percent");
        custom.onCommit = [this](const juce::String& t) { if (onCustomTyped) onCustomTyped(t); };
        addAndMakeVisible(custom);
        addAndMakeVisible(customUnit);
        side.setFont(font(12.5f));
        side.setColour(juce::Label::textColourId, palette::dim);
        side.setJustificationType(juce::Justification::centredLeft);
        side.setInterceptsMouseClicks(false, false);
        addAndMakeVisible(side);
    }

    void FaderRow::resized()
    {
        auto row = getLocalBounds();
        caption.setBounds(row.removeFromLeft(56).withTrimmedTop(12).withHeight(24));
        auto right = row.removeFromRight(360);
        row.removeFromRight(12);
        fader.setBounds(row);

        auto buttonsRow = right.removeFromTop(26).withTrimmedTop(2);
        customUnit.setBounds(buttonsRow.removeFromRight(16));
        custom.setBounds(buttonsRow.removeFromRight(46));
        buttonsRow.removeFromRight(4);
        ranges.setBounds(buttonsRow);
        side.setBounds(right.withTrimmedTop(2));
    }

    // ---- SnapRow ----

    SnapRow::SnapRow()
    {
        addAndMakeVisible(snapCaption);
        addAndMakeVisible(snap);
        snap.setTooltipAt(0, "Snap off");
        snap.setTooltipAt(1, "Snap the fader so the total is a whole number of semitones");
        snap.setTooltipAt(2, "Snap the fader to the nearest exact landing on a key, with the source's tuning");
        addAndMakeVisible(glideCaption);
        glide.setValueWidth(52);
        glide.setTooltip("Glide: how fast a speed change is followed, 5 .. 2000 ms");
        glide.onCommit = [this](const juce::String& t) { if (onGlideTyped) onGlideTyped(t); };
        addAndMakeVisible(glide);
        addAndMakeVisible(glideUnit);
    }

    int SnapRow::idealWidth() const
    {
        return 40 + snap.idealWidth() + 22 + 44 + 52 + 26;
    }

    void SnapRow::resized()
    {
        auto row = getLocalBounds();
        snapCaption.setBounds(row.removeFromLeft(40));
        snap.setBounds(row.removeFromLeft(snap.idealWidth()).reduced(0, 2));
        row.removeFromLeft(22);
        glideCaption.setBounds(row.removeFromLeft(44));
        glide.setBounds(row.removeFromLeft(52));
        glideUnit.setBounds(row.removeFromLeft(26));
    }
}
