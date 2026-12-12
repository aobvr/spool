#include "EditorParts.h"

#include "common/Style.h"

#include <algorithm>
#include <cmath>

namespace spool::deck
{
    namespace ui = common::ui;
    namespace tokens = common::ui::tokens;
    using Tone = common::strip::Tone;

    namespace
    {
        constexpr float kHeadSize = 12.0f;
        constexpr float kHeadLabelY = CorridorMeter::kLineY + 30.0f;
        constexpr float kHeadLabelHeight = 16.0f;

        // "20 s", "1:30" for the ring's ruler.
        juce::String secondsLabel(double seconds)
        {
            const double s = std::round(seconds);
            if (s >= 120.0)
                return juce::String(static_cast<int>(s) / 60) + ":" + juce::String(static_cast<int>(s) % 60).paddedLeft('0', 2);
            return juce::String(static_cast<int>(s)) + " s";
        }
    }

    // ---- CorridorMeter ----

    CorridorMeter::CorridorMeter()
    {
        setInterceptsMouseClicks(false, false);
    }

    void CorridorMeter::setContent(const Content& next)
    {
        const bool same = next.tape == shown.tape && next.ringSeconds == shown.ringSeconds && next.headSeconds == shown.headSeconds
                          && next.restSeconds == shown.restSeconds && next.loopSeconds == shown.loopSeconds
                          && next.text == shown.text && next.loopText == shown.loopText && next.hearing == shown.hearing
                          && next.note == shown.note && next.thruText == shown.thruText && next.tone == shown.tone;
        if (same)
            return;
        shown = next;
        repaint();
    }

    juce::Rectangle<float> CorridorMeter::barArea() const
    {
        return {kSideInset, kLineY - 7.0f, std::max(10.0f, static_cast<float>(getWidth()) - 2.0f * kSideInset), 14.0f};
    }

    float CorridorMeter::xForSeconds(double seconds) const
    {
        const auto bar = barArea();
        if (!(shown.ringSeconds > 0.0))
            return bar.getX();
        return bar.getX() + bar.getWidth() * static_cast<float>(std::clamp(seconds / shown.ringSeconds, 0.0, 1.0));
    }

    juce::String CorridorMeter::headLabel() const
    {
        if (shown.note.isNotEmpty())
            return "^ " + shown.note;
        juce::String label = "^ " + shown.text;
        if (shown.hearing.isNotEmpty())
            label << "   " << shown.hearing;
        return label;
    }

    juce::Rectangle<float> CorridorMeter::headLabelArea() const
    {
        const auto bar = barArea();
        const juce::Font f = ui::styleFont(ui::Face::Medium, 13.5f, 0.0f, true);
        const float width = juce::GlyphArrangement::getStringWidth(f, headLabel()) + 8.0f;
        const float head = xForSeconds(shown.headSeconds);
        const float left = std::clamp(head - 6.0f, 0.0f, std::max(0.0f, bar.getRight() - width));
        return {left, kHeadLabelY, std::min(width, static_cast<float>(getWidth()) - left), kHeadLabelHeight};
    }

    void CorridorMeter::paint(juce::Graphics& g)
    {
        if (!shown.tape)
        {
            g.setColour(tokens::steel);
            g.setFont(ui::font(13.5f));
            g.drawText(shown.thruText, getLocalBounds().reduced(static_cast<int>(kSideInset), 0), juce::Justification::centredLeft);
            return;
        }

        const auto bar = barArea();
        ui::drawHeading(g, "newest input", {bar.getX(), 0.0f, 200.0f, 12.0f});
        if (!(shown.ringSeconds > 0.0))
        {
            g.setColour(tokens::steel);
            g.setFont(ui::font(13.5f));
            g.drawText("no ring yet", juce::Rectangle<float>(bar.getX(), kLineY - 8.0f, 300.0f, 16.0f), juce::Justification::centredLeft);
            return;
        }

        const bool warning = shown.tone == Tone::Warning;
        const juce::Colour mark = warning ? tokens::red : tokens::silver;

        // The banked part, or the lag: a wash from the newest input back to the head.
        const float head = xForSeconds(shown.headSeconds);
        g.setColour(warning ? tokens::red.withAlpha(0.10f) : tokens::wash.withMultipliedAlpha(2.0f));
        g.fillRect(juce::Rectangle<float>(bar.getX(), kLineY - 10.0f, std::max(0.0f, head - bar.getX()), 10.0f));

        // The ruler: 0 at the newest input, the ring's length at the far end.
        const auto ticks = ui::rulerTicks(0.0, shown.ringSeconds, 6, secondsLabel);
        ui::drawRuler(g, bar.getX(), bar.getRight(), kLineY, 0.0, shown.ringSeconds, ticks, 11.5f);

        // One loop's span, over the line, with its length.
        if (shown.loopSeconds > 0.0)
        {
            const float end = xForSeconds(shown.loopSeconds);
            g.setColour(tokens::lineStrong);
            g.fillRect(juce::Rectangle<float>(bar.getX(), kLineY - 1.0f, end - bar.getX(), 2.0f));
            g.fillRect(juce::Rectangle<float>(end - 1.0f, kLineY - 8.0f, 2.0f, 9.0f));
            // Its length just after the span's end, clear of the heading above it.
            g.setColour(tokens::steel);
            g.setFont(ui::styleFont(ui::Face::Medium, 12.0f, 0.02f, true));
            const float width = juce::GlyphArrangement::getStringWidth(g.getCurrentFont(), shown.loopText) + 8.0f;
            const float left = std::clamp(end + 6.0f, bar.getX(), bar.getRight() - width);
            g.drawText(shown.loopText, juce::Rectangle<float>(left, kLineY - 19.0f, width, 13.0f), juce::Justification::centredLeft);
        }

        // The resting place, and the read head: a silver square with its numbers beside it.
        const float rest = xForSeconds(shown.restSeconds);
        g.setColour(tokens::slate);
        g.fillRect(juce::Rectangle<float>(std::round(rest), kLineY - 6.0f, 1.0f, 6.0f));
        g.setColour(tokens::night);
        g.fillRect(juce::Rectangle<float>(kHeadSize + 4.0f, kHeadSize + 4.0f).withCentre({head, kLineY + 0.5f}));
        ui::drawSilverSquare(g, {head, kLineY + 0.5f}, kHeadSize, mark);

        g.setColour(warning ? tokens::red : tokens::light);
        g.setFont(ui::styleFont(ui::Face::Medium, 13.5f, 0.0f, true));
        g.drawText(headLabel(), headLabelArea(), juce::Justification::centredLeft, false);
    }

    // ---- HoldButton ----

    HoldButton::HoldButton(const juce::String& text)
        : juce::TextButton(text)
    {
        getProperties().set("armed", true);
        setClickingTogglesState(false);
    }

    void HoldButton::buttonStateChanged()
    {
        juce::TextButton::buttonStateChanged();
        const bool down = isDown() && isEnabled();
        if (down == isHeld)
            return;
        isHeld = down;
        setToggleState(isHeld, juce::dontSendNotification);
        if (onHold)
            onHold(isHeld);
    }

    // ---- BendButton ----

    BendButton::BendButton()
    {
        setTooltip("Bend: hold the left half to bend down, the right half to bend up, by the bend range; let go and it "
                   "comes back (a host parameter)");
    }

    void BendButton::setLabel(const juce::String& newText)
    {
        if (newText == text)
            return;
        text = newText;
        repaint();
    }

    void BendButton::paint(juce::Graphics& g)
    {
        const auto area = getLocalBounds().toFloat().reduced(1.0f);
        const float radius = area.getHeight() * 0.5f;
        if (side != 0)
        {
            // The half being held, silver.
            juce::Graphics::ScopedSaveState save(g);
            g.reduceClipRegion((side < 0 ? area.withWidth(area.getWidth() * 0.5f) : area.withTrimmedLeft(area.getWidth() * 0.5f)).toNearestInt());
            g.setColour(tokens::silver);
            g.fillRoundedRectangle(area, radius);
        }
        g.setColour(isEnabled() ? tokens::line : tokens::line.withMultipliedAlpha(0.5f));
        g.drawRoundedRectangle(area.reduced(0.5f), radius - 0.5f, 1.0f);
        g.fillRect(juce::Rectangle<float>(area.getCentreX(), area.getY() + 6.0f, 1.0f, area.getHeight() - 12.0f));

        g.setFont(ui::font(13.0f, true));
        const auto colourFor = [this](int s) { return !isEnabled() ? tokens::slate : side == s ? tokens::night : tokens::steel; };
        auto leftHalf = area.withWidth(area.getWidth() * 0.5f);
        auto rightHalf = area.withTrimmedLeft(area.getWidth() * 0.5f);
        // "BEND -/+ 4 %": the label's two halves carry the minus and the plus.
        const juce::String words = text.upToFirstOccurrenceOf("-/+", false, false).trim();
        const juce::String amount = text.fromFirstOccurrenceOf("-/+", false, false).trim();
        g.setColour(colourFor(-1));
        g.drawText(words + "  -", leftHalf.reduced(radius * 0.6f, 0.0f), juce::Justification::centred, false);
        g.setColour(colourFor(1));
        g.drawText("+  " + amount, rightHalf.reduced(radius * 0.6f, 0.0f), juce::Justification::centred, false);
    }

    void BendButton::press(int sideToPress)
    {
        if (!isEnabled() || sideToPress == 0)
            return;
        side = sideToPress < 0 ? -1 : 1;
        repaint();
        if (onBend)
            onBend(static_cast<double>(side));
    }

    void BendButton::release()
    {
        if (side == 0)
            return;
        side = 0;
        repaint();
        if (onRelease)
            onRelease();
    }

    void BendButton::mouseDown(const juce::MouseEvent& e)
    {
        if (e.mods.isLeftButtonDown())
            press(e.position.x < static_cast<float>(getWidth()) * 0.5f ? -1 : 1);
    }

    void BendButton::mouseUp(const juce::MouseEvent&)
    {
        release();
    }

    // ---- LinesView ----

    LinesView::LinesView()
    {
        for (int i = 0; i < kMaxNotes; ++i)
        {
            auto& button = dismiss[static_cast<std::size_t>(i)];
            button.setButtonText("dismiss");
            button.getProperties().set("fontHeight", 11.5f);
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
            placed.push_back({{"NOTE: " + note.text, Tone::Warning}, {8, y, width - 80, kRowHeight}});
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
            g.drawFittedText(text, p.area, juce::Justification::centredLeft, std::max(1, p.area.getHeight() / kRowHeight), 0.9f);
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
