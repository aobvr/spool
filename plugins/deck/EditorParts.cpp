#include "EditorParts.h"

#include <algorithm>

namespace spool::deck
{
    namespace ui = common::ui;

    // ---- CorridorMeter ----

    CorridorMeter::CorridorMeter()
    {
        setInterceptsMouseClicks(false, false);
    }

    void CorridorMeter::setContent(const Content& next)
    {
        const bool same = next.tape == content.tape && next.ringSeconds == content.ringSeconds && next.headSeconds == content.headSeconds
                          && next.restSeconds == content.restSeconds && next.text == content.text && next.ringText == content.ringText
                          && next.tone == content.tone;
        if (same)
            return;
        content = next;
        repaint();
    }

    juce::Rectangle<float> CorridorMeter::barArea() const
    {
        return {16.0f, 24.0f, std::max(10.0f, static_cast<float>(getWidth()) - 32.0f), 12.0f};
    }

    void CorridorMeter::paint(juce::Graphics& g)
    {
        if (!content.tape)
        {
            g.setColour(ui::palette::faint);
            g.setFont(ui::font(13.0f));
            g.drawText("THRU: the input passes through, 66 samples late. In TAPE the ring and the read head show here.",
                       getLocalBounds().reduced(16, 0), juce::Justification::centredLeft);
            return;
        }

        const auto bar = barArea();
        g.setFont(ui::font(12.5f));
        g.setColour(ui::palette::dim);
        g.drawText("newest input", juce::Rectangle<float>(bar.getX(), 4.0f, 200.0f, 16.0f), juce::Justification::centredLeft);
        g.drawText(content.ringText, juce::Rectangle<float>(bar.getRight() - 200.0f, 4.0f, 200.0f, 16.0f), juce::Justification::centredRight);

        g.setColour(ui::palette::field);
        g.fillRoundedRectangle(bar, 3.0f);
        g.setColour(ui::palette::fieldEdge);
        g.drawRoundedRectangle(bar, 3.0f, 1.0f);

        const juce::Colour colour = ui::toneColour(content.tone == common::strip::Tone::Normal ? common::strip::Tone::Accent : content.tone);
        if (content.ringSeconds > 0.0)
        {
            const auto xAt = [&](double seconds) {
                return bar.getX() + bar.getWidth() * static_cast<float>(std::clamp(seconds / content.ringSeconds, 0.0, 1.0));
            };
            // The lag: from the newest input back to the head.
            const float head = xAt(content.headSeconds);
            g.setColour(colour.withAlpha(0.45f));
            g.fillRoundedRectangle(bar.withRight(std::max(head, bar.getX() + 2.0f)), 3.0f);
            g.setColour(ui::palette::dim);
            const float rest = xAt(content.restSeconds);
            g.drawVerticalLine(juce::roundToInt(rest), bar.getY() - 3.0f, bar.getBottom() + 3.0f);
            g.setColour(colour);
            g.fillEllipse(head - 6.0f, bar.getCentreY() - 6.0f, 12.0f, 12.0f);
            g.setColour(ui::palette::background);
            g.drawEllipse(head - 6.0f, bar.getCentreY() - 6.0f, 12.0f, 12.0f, 1.5f);

            g.setColour(colour);
            g.setFont(ui::font(13.5f, true));
            const juce::String label = "^ read head: " + content.text;
            const float width = juce::GlyphArrangement::getStringWidth(g.getCurrentFont(), label) + 8.0f;
            const float left = std::clamp(head - 8.0f, bar.getX(), std::max(bar.getX(), bar.getRight() - width));
            g.drawText(label, juce::Rectangle<float>(left, bar.getBottom() + 4.0f, width, 18.0f), juce::Justification::centredLeft);
        }
        else
        {
            g.setColour(ui::palette::dim);
            g.setFont(ui::font(13.0f));
            g.drawText("no ring yet", bar.translated(0.0f, 16.0f), juce::Justification::centredLeft);
        }
    }

    // ---- LinesView ----

    LinesView::LinesView()
    {
        for (int i = 0; i < kMaxNotes; ++i)
        {
            auto& button = dismiss[static_cast<std::size_t>(i)];
            button.setButtonText("dismiss");
            button.getProperties().set("fontHeight", 12.0f);
            button.onClick = [this, i] {
                if (onDismiss)
                    onDismiss(dismissBits[static_cast<std::size_t>(i)]);
            };
            addChildComponent(button);
        }
    }

    void LinesView::setContent(const std::vector<view::Line>& nextLines, const std::vector<view::Note>& nextNotes)
    {
        bool same = nextLines.size() == lines.size() && nextNotes.size() == notes.size();
        for (std::size_t i = 0; same && i < lines.size(); ++i)
            same = lines[i].text == nextLines[i].text && lines[i].tone == nextLines[i].tone;
        for (std::size_t i = 0; same && i < notes.size(); ++i)
            same = notes[i].bit == nextNotes[i].bit && notes[i].text == nextNotes[i].text;
        if (same)
            return;
        lines = nextLines;
        notes = nextNotes;
        layout();
        repaint();
    }

    void LinesView::layout()
    {
        placed.clear();
        const auto f = ui::font(13.5f);
        const int width = std::max(100, getWidth() - 16);
        const int noteCount = static_cast<int>(std::min<std::size_t>(notes.size(), kMaxNotes));

        // A line longer than the width wraps to two rows while everything still fits. Where that would push a later
        // line or a note out of the area, every line keeps to one row instead, squeezed and cut short if it must be:
        // the standing warning and the sticky notes have to stay in view (8.8).
        std::vector<int> rows;
        rows.reserve(lines.size());
        int rowCount = noteCount;
        for (const auto& line : lines)
        {
            const juce::String text = juce::String::fromUTF8(line.text.data(), static_cast<int>(line.text.size()));
            rows.push_back(juce::GlyphArrangement::getStringWidth(f, text) > static_cast<float>(width) ? 2 : 1);
            rowCount += rows.back();
        }
        const int items = static_cast<int>(lines.size()) + noteCount;
        if (items > 0 && kTop + rowCount * kRowHeight + (items - 1) * kRowGap > getHeight())
            std::fill(rows.begin(), rows.end(), 1);

        int y = kTop;
        for (std::size_t i = 0; i < lines.size(); ++i)
        {
            placed.push_back({lines[i], {8, y, width, rows[i] * kRowHeight}});
            y += rows[i] * kRowHeight + kRowGap;
        }
        for (int i = 0; i < kMaxNotes; ++i)
        {
            auto& button = dismiss[static_cast<std::size_t>(i)];
            const bool shown = i < noteCount;
            button.setVisible(shown);
            if (!shown)
                continue;
            const auto& note = notes[static_cast<std::size_t>(i)];
            dismissBits[static_cast<std::size_t>(i)] = note.bit;
            placed.push_back({{"NOTE: " + note.text, common::strip::Tone::Warning}, {8, y, width - 80, kRowHeight}});
            button.setBounds(width - 64, y, 70, kRowHeight);
            y += kRowHeight + kRowGap;
        }
    }

    void LinesView::paint(juce::Graphics& g)
    {
        g.setFont(ui::font(13.5f));
        for (const auto& p : placed)
        {
            g.setColour(ui::toneColour(p.line.tone));
            const juce::String text = juce::String::fromUTF8(p.line.text.data(), static_cast<int>(p.line.text.size()));
            g.drawFittedText(text, p.area, juce::Justification::topLeft, std::max(1, p.area.getHeight() / kRowHeight), 0.9f);
        }
    }

    void LinesView::resized()
    {
        layout();
    }

    std::vector<juce::Rectangle<int>> LinesView::placedAreas() const
    {
        std::vector<juce::Rectangle<int>> areas;
        for (const auto& p : placed)
            areas.push_back(p.area);
        return areas;
    }

    std::vector<juce::Rectangle<int>> LinesView::dismissAreas() const
    {
        std::vector<juce::Rectangle<int>> areas;
        for (const auto& button : dismiss)
            if (button.isVisible())
                areas.push_back(button.getBounds());
        return areas;
    }
}
