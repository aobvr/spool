#include "common/StripRows.h"

#include "spool_core/Units.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <iterator>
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

        // A unit that follows its number: left-aligned, close to it.
        void unitAfter(Caption& unit, int before = 1)
        {
            unit.setJustificationType(juce::Justification::centredLeft);
            unit.setBorderSize(juce::BorderSize<int>(0, before, 0, 1));
        }

        // The width a heading takes at its own width, with its borders.
        int headingWidth(const Caption& heading)
        {
            return static_cast<int>(std::ceil(juce::GlyphArrangement::getStringWidth(heading.getFont(), heading.getText())))
                   + heading.getBorderSize().getLeftAndRight() + 1;
        }

        // The readings (TotalRow::Parts::Readings): the box of each number at most this wide, which fits the longest
        // number it shows ("+100.000", "-24.000", "-2400.00", "0.250000"); the unit's width; the space between two
        // readings' places.
        constexpr int kReadingWidths[] = {74, 66, 74, 74};
        constexpr int kReadingUnitWidths[] = {13, 12, 9, 9};
        constexpr int kReadingGap = 12;
        constexpr int kReadingMinWidth = 40;
        constexpr int kReadingInset = TotalRow::kReadingInset;  // from a reading's box to its first digit

        // The Hz pair alone (TotalRow::Parts::Tuning): "[440.00]  ->  471.43 Hz (pairs)" in 184 px. The arrow stands
        // midway between the field's outline and the result's first digit: its place is centred on the middle of the
        // two, and the result, which reads as text, starts kTuningResultInset inside its box (the box shows under the
        // mouse, clear of the arrow). The pill is as wide as "pairs" needs at its own width: a pill draws its words a
        // third of its height in from each side.
        constexpr int kTuningHzWidth = 54;
        constexpr int kTuningArrowGap = 4;
        constexpr int kTuningArrowWidth = 16;
        constexpr int kTuningResultWidth = 50;
        constexpr int kTuningResultInset = 4;
        constexpr int kTuningUnitWidth = 18;
        constexpr int kTuningPairsWidth = 42;
        static_assert(kTuningArrowGap + kTuningArrowWidth / 2 == (kTuningArrowGap + kTuningArrowWidth + kTuningResultInset) / 2);

        // The fader's parts: what the ruler needs (its line 30 px down, its labels to 55), the line for the note under
        // it, and the whole row's height in the strip.
        constexpr int kRulerHeight = 56;
        constexpr int kSideHeight = 16;
        constexpr int kFaderRowHeight = 60;
        constexpr int kRangesHeight = 28;
        // The ranges alone (FaderRow::Parts::Ranges): what the pills take over their words, as in the whole row; the
        // custom span after them and its "%".
        constexpr int kRangesSpare = 24;
        constexpr int kCustomGap = 4;
        constexpr int kCustomWidth = 46;
        constexpr int kCustomUnitWidth = 16;

        // Snap's controls alone (SnapRow::Parts::Controls): the room between the pills and "GLIDE", between "GLIDE"
        // and its field, and between the field and "ms"; the field and the unit.
        constexpr int kGlideGap = 16;
        constexpr int kGlideHeadingGap = 6;
        constexpr int kGlideWidth = 52;
        constexpr int kGlideUnitGap = 2;
        constexpr int kGlideUnitWidth = 22;
    }

    // ---- TotalRow ----

    TotalRow::TotalRow(const juce::String& captionText, Parts partsShown)
        : parts(partsShown),
          caption(captionText, 12.5f, true)
    {
        const bool totals = parts != Parts::Tuning;
        const bool hz = parts != Parts::Readings;
        const auto add = [this](juce::Component& part, bool shown) {
            addChildComponent(part);
            part.setVisible(shown);
        };
        add(caption, parts == Parts::All);
        const auto field = [&add](ValueField& f, Caption& unit, int width, const juce::String& tooltip, bool shown) {
            f.setValueWidth(width);
            f.setTooltip(tooltip);
            unit.setJustificationType(juce::Justification::centredRight);
            add(unit, shown);
            add(f, shown);
        };
        field(percent, percentUnit, 82, "Percent: type to set the total (4 decimals)", totals);
        field(semitones, semitonesUnit, 74, "Semitones: type to set the total (\"+1\", \"+1 st +19.4 c\")", totals);
        field(cents, centsUnit, 82, "Cents: type to set the total", totals);
        field(ratio, ratioUnit, 88, "Ratio: type to set the total (\"1.12\", \"15/14\")", totals);
        field(hzFrom, hzUnit, 84, "From: A4 = 440 by default; typing it moves only the reference", hz);
        field(hzTo, hzArrow, 84, "To: what \"from\" becomes; typing it sets the total", hz);
        hzArrow.setJustificationType(juce::Justification::centred);

        if (parts == Parts::Readings)
        {
            // Each number reads as text with its unit after it; its box shows under the mouse or while it is typed in.
            // The number starts at its box's left border, so the first of them can stand on an edge shared with
            // other texts (the box is 6 px wider than that at the left), and the unit comes as close as it did.
            for (ValueField* f : {&percent, &semitones, &cents, &ratio})
            {
                f->setQuiet(true);
                f->setTextFromLeft(kReadingInset);
            }
            for (Caption* unit : {&percentUnit, &semitonesUnit, &centsUnit, &ratioUnit})
                unitAfter(*unit, 0);
        }
        else if (parts == Parts::Tuning)
        {
            // "from" is the field; "to" reads as text, though it is typed into as well.
            for (ValueField* f : {&hzFrom, &hzTo})
                f->setFontHeight(13.5f);
            hzFrom.setValueWidth(kTuningHzWidth);
            hzTo.setValueWidth(kTuningResultWidth);
            hzTo.setQuiet(true);
            hzTo.setTextFromLeft(kTuningResultInset);
            hzArrow.setBorderSize(juce::BorderSize<int>(0));
            unitAfter(hzUnit);
        }

        percent.onCommit = [this](const juce::String& t) { if (onTotalTyped) onTotalTyped(strip::Field::Percent, t); };
        semitones.onCommit = [this](const juce::String& t) { if (onTotalTyped) onTotalTyped(strip::Field::Semitones, t); };
        cents.onCommit = [this](const juce::String& t) { if (onTotalTyped) onTotalTyped(strip::Field::Cents, t); };
        ratio.onCommit = [this](const juce::String& t) { if (onTotalTyped) onTotalTyped(strip::Field::Ratio, t); };
        hzFrom.onCommit = [this](const juce::String& t) { if (onHzFromTyped) onHzFromTyped(t); };
        hzTo.onCommit = [this](const juce::String& t) { if (onHzToTyped) onHzToTyped(t); };

        pairs.getProperties().set("fontHeight", 12.5f);
        pairs.setTooltip("A4 = 440, and the from -> to presets (8.2)");
        pairs.onClick = [this] { showPairs(); };
        add(pairs, hz);
    }

    void TotalRow::setContent(const Content& content)
    {
        // The readings' boxes hug their numbers, so a number that changed is laid out again.
        const bool laidOutByText = parts == Parts::Readings;
        const bool changed = laidOutByText
                             && (percent.getText() != content.percent || semitones.getText() != content.semitones
                                 || cents.getText() != content.cents || ratio.getText() != content.ratio);
        percent.setText(content.percent);
        semitones.setText(content.semitones);
        semitones.setTooltip("Semitones: " + content.semitonesAndCents);
        cents.setText(content.cents);
        ratio.setText(content.ratio);
        hzFrom.setText(content.hzFrom);
        hzTo.setText(content.hzTo);
        if (changed)
            layoutReadings();
    }

    int TotalRow::idealWidth() const
    {
        switch (parts)
        {
        case Parts::Readings:
        {
            int width = kReadingGap * (static_cast<int>(std::size(kReadingWidths)) - 1);
            for (std::size_t i = 0; i < std::size(kReadingWidths); ++i)
                width += kReadingWidths[i] + kReadingUnitWidths[i];
            return width;
        }
        case Parts::Tuning:
            return kTuningHzWidth + kTuningArrowGap + kTuningArrowWidth + kTuningResultWidth + kTuningUnitWidth + kTuningPairsWidth;
        case Parts::All:
            break;
        }
        return 780;  // where resized() puts the right edge of "pairs"
    }

    void TotalRow::layoutReadings()
    {
        // Every reading starts at its own fixed place, so none moves when another's number grows. Inside its place the
        // box is as wide as its number and the unit follows it.
        ValueField* const fields[] = {&percent, &semitones, &cents, &ratio};
        Caption* const units[] = {&percentUnit, &semitonesUnit, &centsUnit, &ratioUnit};
        const int height = getHeight();
        int x = 0;
        for (std::size_t i = 0; i < std::size(fields); ++i)
        {
            const int width = std::clamp(fields[i]->fittedWidth(), kReadingMinWidth, kReadingWidths[i]);
            fields[i]->setBounds(x, 0, width, height);
            units[i]->setBounds(x + width, 0, kReadingUnitWidths[i], height);
            x += kReadingWidths[i] + kReadingUnitWidths[i] + kReadingGap;
        }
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
        if (parts == Parts::Readings)
        {
            layoutReadings();
            return;
        }
        if (parts == Parts::Tuning)
        {
            hzFrom.setBounds(row.removeFromLeft(kTuningHzWidth));
            row.removeFromLeft(kTuningArrowGap);
            hzArrow.setBounds(row.removeFromLeft(kTuningArrowWidth));
            hzTo.setBounds(row.removeFromLeft(kTuningResultWidth));
            hzUnit.setBounds(row.removeFromLeft(kTuningUnitWidth));
            pairs.setBounds(row.removeFromLeft(kTuningPairsWidth).reduced(0, 2));
            return;
        }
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

    FaderRow::FaderRow(const juce::String& captionText, Parts partsShown)
        : parts(partsShown),
          caption(captionText, 12.5f, true)
    {
        const bool ruler = parts != Parts::Ranges;
        const bool buttons = parts != Parts::Fader;
        const auto add = [this](juce::Component& part, bool shown) {
            addChildComponent(part);
            part.setVisible(shown);
        };
        add(caption, parts == Parts::All);
        add(fader, ruler);
        add(ranges, buttons);
        ranges.setTooltipAt(4, "WIDE: -75 % .. +100 % (8.5)");
        ranges.setTooltipAt(5, "custom: +/-1 % to +/-100 %, typed beside it");
        custom.setValueWidth(46);
        custom.setFontHeight(13.5f);
        custom.setTooltip("The custom span, +/- percent");
        custom.onCommit = [this](const juce::String& t) { if (onCustomTyped) onCustomTyped(t); };
        add(custom, buttons);
        add(customUnit, buttons);
        side.setFont(font(12.5f));
        side.setColour(juce::Label::textColourId, palette::dim);
        side.setJustificationType(juce::Justification::centredLeft);
        side.setInterceptsMouseClicks(false, false);
        add(side, ruler);
        if (parts == Parts::Fader)
        {
            // A row of its own: the ruler and the line under it keep to the row's sides (StripFader::setSideInset).
            fader.setSideInset(StripFader::kThumbHalf);
            side.setBorderSize(juce::BorderSize<int>(1, 0, 1, 5));
        }
    }

    int FaderRow::idealHeight() const
    {
        switch (parts)
        {
        case Parts::Fader: return kRulerHeight + kSideHeight;
        case Parts::Ranges: return kRangesHeight;
        case Parts::All: break;
        }
        return kFaderRowHeight;
    }

    int FaderRow::idealWidth() const
    {
        return parts == Parts::Ranges ? ranges.idealWidth() + kRangesSpare + kCustomGap + kCustomWidth + kCustomUnitWidth : 0;
    }

    void FaderRow::resized()
    {
        auto row = getLocalBounds();
        if (parts == Parts::Fader)
        {
            // The ruler first: it is the control. The note gets its line under it when the row has one to give, its
            // text starting at the row's left edge, where the ruler's first label does; it is never drawn over the
            // ruler.
            fader.setBounds(row.removeFromTop(std::min(row.getHeight(), kRulerHeight)));
            if (row.getHeight() >= kSideHeight - 2)
                side.setBounds(row.removeFromTop(std::min(row.getHeight(), kSideHeight)));
            else
                side.setBounds({});
            return;
        }
        if (parts == Parts::Ranges)
        {
            // The pills as wide as in the whole row, then the custom span and its unit.
            row = row.reduced(0, 2);
            ranges.setBounds(row.removeFromLeft(ranges.idealWidth() + kRangesSpare));
            row.removeFromLeft(kCustomGap);
            custom.setBounds(row.removeFromLeft(kCustomWidth));
            customUnit.setBounds(row.removeFromLeft(kCustomUnitWidth));
            return;
        }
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

    SnapRow::SnapRow(Parts partsShown)
        : parts(partsShown)
    {
        const bool whole = parts == Parts::All;
        const auto add = [this](juce::Component& part, bool shown) {
            addChildComponent(part);
            part.setVisible(shown);
        };
        add(snapCaption, whole);
        add(snap, true);
        snap.setTooltipAt(0, "Snap off");
        snap.setTooltipAt(1, "Snap the fader so the total is a whole number of semitones");
        snap.setTooltipAt(2, "Snap the fader to the nearest exact landing on a key, with the source's tuning");
        add(glideCaption, whole);
        glide.setValueWidth(52);
        glide.setTooltip("Glide: how fast a speed change is followed, 5 .. 2000 ms");
        glide.onCommit = [this](const juce::String& t) { if (onGlideTyped) onGlideTyped(t); };
        add(glide, true);
        add(glideUnit, true);
        if (!whole)
        {
            // The heading is a part of this form alone: the whole row has the children it always had.
            addAndMakeVisible(glideHeading);
            glide.setFontHeight(13.5f);
        }
    }

    int SnapRow::idealWidth() const
    {
        if (parts == Parts::Controls)
            return snap.idealWidth() + kGlideGap + headingWidth(glideHeading) + kGlideHeadingGap + kGlideWidth + kGlideUnitGap
                   + kGlideUnitWidth;
        return 40 + snap.idealWidth() + 22 + 44 + 52 + 26;
    }

    void SnapRow::resized()
    {
        auto row = getLocalBounds();
        if (parts == Parts::Controls)
        {
            // The pills 2 px in from the row's top and bottom and the field 3 px in, as the Deck's Settings tab has
            // its pills and its fields.
            snap.setBounds(row.removeFromLeft(snap.idealWidth()).reduced(0, 2));
            row.removeFromLeft(kGlideGap);
            glideHeading.setBounds(row.removeFromLeft(headingWidth(glideHeading)));
            row.removeFromLeft(kGlideHeadingGap);
            glide.setBounds(row.removeFromLeft(kGlideWidth).reduced(0, 3));
            row.removeFromLeft(kGlideUnitGap);
            glideUnit.setBounds(row.removeFromLeft(kGlideUnitWidth));
            snapCaption.setBounds({});
            glideCaption.setBounds({});
            return;
        }
        snapCaption.setBounds(row.removeFromLeft(40));
        snap.setBounds(row.removeFromLeft(snap.idealWidth()).reduced(0, 2));
        row.removeFromLeft(22);
        glideCaption.setBounds(row.removeFromLeft(44));
        glide.setBounds(row.removeFromLeft(52));
        glideUnit.setBounds(row.removeFromLeft(26));
    }
}
