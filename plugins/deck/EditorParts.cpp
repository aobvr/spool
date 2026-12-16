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
            g.drawText(shown.thruText, getLocalBounds(), juce::Justification::centredLeft);
            return;
        }

        const auto bar = barArea();
        ui::drawHeading(g, "newest input", {0.0f, 0.0f, 200.0f, 12.0f});
        if (!(shown.ringSeconds > 0.0))
        {
            g.setColour(tokens::steel);
            g.setFont(ui::font(13.5f));
            g.drawText("no ring yet", juce::Rectangle<float>(0.0f, kLineY - 8.0f, 300.0f, 16.0f), juce::Justification::centredLeft);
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
        ui::drawRuler(g, bar.getX(), bar.getRight(), kLineY, 0.0, shown.ringSeconds, ticks, 11.5f, 0.0f,
                      static_cast<float>(getWidth()));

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

    // ---- StepButton ----

    StepButton::StepButton(const juce::String& text)
        : juce::TextButton(text)
    {
        setClickingTogglesState(false);
    }

    bool StepButton::keyPressed(const juce::KeyPress& key)
    {
        const int code = key.getKeyCode();
        const juce::ModifierKeys mods = key.getModifiers();
        if ((code != juce::KeyPress::upKey && code != juce::KeyPress::downKey) || mods.isCtrlDown() || mods.isAltDown()
            || mods.isCommandDown())
            return juce::TextButton::keyPressed(key);
        if (onKey)
            onKey(code == juce::KeyPress::upKey ? 1 : -1, mods.isShiftDown());
        return true;
    }

    void StepButton::paintButton(juce::Graphics& g, bool highlighted, bool down)
    {
        getLookAndFeel().drawButtonBackground(g, *this, findColour(juce::TextButton::buttonColourId), highlighted, down);
        g.setColour(ui::StripLookAndFeel::pillTextColour(ui::StripLookAndFeel::pillStateOf(*this, highlighted)));
        const auto centre = getLocalBounds().toFloat().getCentre();
        const float corner = kSignWeight * 0.5f;
        juce::Path sign;  // one shape, so the plus's crossing is not drawn twice
        sign.addRoundedRectangle(juce::Rectangle<float>(kSignLength, kSignWeight).withCentre(centre), corner);
        if (getButtonText() == "+")
            sign.addRoundedRectangle(juce::Rectangle<float>(kSignWeight, kSignLength).withCentre(centre), corner);
        g.fillPath(sign);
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

    namespace
    {
        constexpr float kLinesFontHeight = 13.5f;
        constexpr int kLinesInset = 8;      // from the view's edge to its text, each side
        constexpr int kDismissRoom = 80;    // kept free at the right of a note for its button
        constexpr int kDismissWidth = 70;

        juce::String fromStd(const std::string& text)
        {
            return juce::String::fromUTF8(text.data(), static_cast<int>(text.size()));
        }

        // The characters of an arrangement that take ink.
        juce::String inkOf(const juce::GlyphArrangement& glyphs)
        {
            juce::String out;
            for (int i = 0; i < glyphs.getNumGlyphs(); ++i)
                if (!glyphs.getGlyph(i).isWhitespace())
                    out += glyphs.getGlyph(i).getCharacter();
            return out;
        }

        // Whether a text drawn as Graphics::drawFittedText draws it (and so as a Label does) shows every character:
        // none left out, none past the area's sides.
        bool fitsWhole(const juce::Font& font, const juce::String& text, juce::Rectangle<float> area,
                       juce::Justification justification, int maxLines, float minimumScale)
        {
            if (text.trim().isEmpty())
                return true;
            if (area.isEmpty())
                return false;
            juce::GlyphArrangement fitted;
            fitted.addFittedText(font, text, area.getX(), area.getY(), area.getWidth(), area.getHeight(), justification,
                                 std::max(1, maxLines), minimumScale);
            juce::GlyphArrangement line;
            line.addLineOfText(font, text, 0.0f, 0.0f);
            const auto box = fitted.getBoundingBox(0, fitted.getNumGlyphs(), false);
            return inkOf(fitted) == inkOf(line) && box.getX() >= area.getX() - 0.5f && box.getRight() <= area.getRight() + 0.5f;
        }

        // Whether a label draws its whole text (LookAndFeel_V2::drawLabel: fitted in the bounds less the border, on as
        // many lines as the font's height allows).
        bool labelShowsWhole(const juce::Label& label)
        {
            const juce::Font font = label.getFont();
            const auto area = label.getBorderSize().subtractedFrom(label.getLocalBounds()).toFloat();
            return fitsWhole(font, label.getText(), area, label.getJustificationType(),
                             static_cast<int>(area.getHeight() / font.getHeight()), label.getMinimumHorizontalScale());
        }

        // The rows a text takes in a width: one, or the least of 2 .. `most` in which it shows whole at full size.
        int rowsFor(const juce::Font& font, const juce::String& text, int width, int rowHeight, int most)
        {
            if (juce::GlyphArrangement::getStringWidth(font, text) <= static_cast<float>(width))
                return 1;
            for (int rows = 2; rows < most; ++rows)
                if (fitsWhole(font, text, juce::Rectangle<int>(0, 0, width, rows * rowHeight).toFloat(),
                              juce::Justification::centredLeft, rows, 1.0f))
                    return rows;
            return std::max(1, most);
        }

        juce::String noteText(const view::Note& note)
        {
            return "NOTE: " + fromStd(note.text);
        }
    }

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

    int LinesView::heightNeeded(int forWidth) const
    {
        const auto f = ui::font(kLinesFontHeight);
        const int width = std::max(100, forWidth - 2 * kLinesInset);
        const int noteCount = static_cast<int>(std::min<std::size_t>(notes.size(), kMaxNotes));
        int rows = 0;
        for (const auto& line : lines)
            rows += juce::GlyphArrangement::getStringWidth(f, fromStd(line.text)) > static_cast<float>(width) ? 2 : 1;
        for (int i = 0; i < noteCount; ++i)
            rows += juce::GlyphArrangement::getStringWidth(f, noteText(notes[static_cast<std::size_t>(i)]))
                            > static_cast<float>(width - kDismissRoom)
                        ? 2
                        : 1;
        const int items = static_cast<int>(lines.size()) + noteCount;
        return items == 0 ? 0 : kTop + rows * kRowHeight + (items - 1) * kRowGap;
    }

    void LinesView::layout()
    {
        placed.clear();
        const auto f = ui::font(kLinesFontHeight);
        const int width = std::max(100, getWidth() - 2 * kLinesInset);
        const int noteCount = static_cast<int>(std::min<std::size_t>(notes.size(), kMaxNotes));

        // A line or a note longer than its width wraps to two rows while everything still fits. Where that would push
        // a later line or a note out of the area, each keeps to one row instead, squeezed and cut short if it must be:
        // the standing warning and the sticky notes have to stay in view (8.8).
        std::vector<int> rows;
        rows.reserve(lines.size() + static_cast<std::size_t>(noteCount));
        int rowCount = 0;
        for (const auto& line : lines)
        {
            rows.push_back(juce::GlyphArrangement::getStringWidth(f, fromStd(line.text)) > static_cast<float>(width) ? 2 : 1);
            rowCount += rows.back();
        }
        for (int i = 0; i < noteCount; ++i)
        {
            rows.push_back(juce::GlyphArrangement::getStringWidth(f, noteText(notes[static_cast<std::size_t>(i)]))
                                   > static_cast<float>(width - kDismissRoom)
                               ? 2
                               : 1);
            rowCount += rows.back();
        }
        const int items = static_cast<int>(lines.size()) + noteCount;
        if (items > 0 && kTop + rowCount * kRowHeight + (items - 1) * kRowGap > getHeight())
            std::fill(rows.begin(), rows.end(), 1);

        int y = kTop;
        for (std::size_t i = 0; i < lines.size(); ++i)
        {
            placed.push_back({lines[i], {kLinesInset, y, width, rows[i] * kRowHeight}});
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
            const int noteRows = rows[lines.size() + static_cast<std::size_t>(i)];
            dismissBits[static_cast<std::size_t>(i)] = note.bit;
            placed.push_back({{"NOTE: " + note.text, Tone::Warning}, {kLinesInset, y, width - kDismissRoom, noteRows * kRowHeight}});
            // The button beside the note's first row, ending where the lines may end.
            button.setBounds(kLinesInset + width - kDismissWidth, y, kDismissWidth, kRowHeight);
            y += noteRows * kRowHeight + kRowGap;
        }
    }

    void LinesView::paint(juce::Graphics& g)
    {
        g.setFont(ui::font(kLinesFontHeight));
        for (const auto& p : placed)
        {
            g.setColour(ui::toneColour(p.line.tone));
            g.drawFittedText(fromStd(p.line.text), p.area, juce::Justification::centredLeft, std::max(1, p.area.getHeight() / kRowHeight),
                             0.9f);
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

    bool LinesView::showsWhole() const
    {
        // As paint() draws them.
        const auto f = ui::font(kLinesFontHeight);
        for (const auto& p : placed)
            if (!fitsWhole(f, fromStd(p.line.text), p.area.toFloat(), juce::Justification::centredLeft,
                           std::max(1, p.area.getHeight() / kRowHeight), 0.9f))
                return false;
        return true;
    }

    // ---- RowCover ----

    RowCover::RowCover()
    {
        setOpaque(true);
    }

    void RowCover::paint(juce::Graphics& g)
    {
        // The window's own ground, so the cover is one with it and with the footer under it.
        const auto* parent = getParentComponent();
        ui::drawGround(g, parent != nullptr ? parent->getLocalBounds().translated(-getX(), -getY()) : getLocalBounds());
    }

    // ---- TabBar ----

    TabBar::TabBar(const juce::StringArray& namesIn)
        : names(namesIn)
    {
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
    }

    void TabBar::setSelected(int index)
    {
        if (index < 0 || index >= names.size() || index == current)
            return;
        current = index;
        repaint();
    }

    juce::Rectangle<int> TabBar::tabBounds(int index) const
    {
        if (index < 0 || index >= names.size())
            return {};
        const juce::Font f = ui::font(kFontHeight, true);
        int x = 0;
        for (int i = 0; i < index; ++i)
            x += static_cast<int>(std::ceil(juce::GlyphArrangement::getStringWidth(f, names[i]))) + kGap;
        return {x, 0, static_cast<int>(std::ceil(juce::GlyphArrangement::getStringWidth(f, names[index]))), getHeight()};
    }

    int TabBar::idealWidth() const
    {
        const juce::Font f = ui::font(kFontHeight, true);
        int width = 0;
        for (int i = 0; i < names.size(); ++i)
            width += static_cast<int>(std::ceil(juce::GlyphArrangement::getStringWidth(f, names[i]))) + (i > 0 ? kGap : 0);
        return width;
    }

    int TabBar::tabAt(juce::Point<int> at) const
    {
        // A name is pressed on itself or on its half of the gap beside it.
        for (int i = 0; i < names.size(); ++i)
            if (tabBounds(i).expanded(kGap / 2, 0).contains(at))
                return i;
        return -1;
    }

    void TabBar::setHovered(int index)
    {
        if (hovered == index)
            return;
        hovered = index;
        repaint();
    }

    void TabBar::paint(juce::Graphics& g)
    {
        g.setFont(ui::font(kFontHeight, true));
        for (int i = 0; i < names.size(); ++i)
        {
            const auto area = tabBounds(i);
            g.setColour(i == current || i == hovered ? tokens::light : tokens::steel);
            g.drawText(names[i], area.expanded(2, 0), juce::Justification::centred, false);
            if (i == current)
            {
                g.setColour(tokens::silver);
                g.fillRect(area.withTop(area.getBottom() - 2));
            }
        }
    }

    void TabBar::mouseDown(const juce::MouseEvent& e)
    {
        const int index = tabAt(e.getPosition());
        if (index < 0)
            return;
        setSelected(index);
        if (onSelect)
            onSelect(index);
    }

    void TabBar::mouseMove(const juce::MouseEvent& e)
    {
        setHovered(tabAt(e.getPosition()));
    }

    void TabBar::mouseExit(const juce::MouseEvent&)
    {
        setHovered(-1);
    }

    // ---- StatusFooter ----

    namespace
    {
        constexpr int kBadgeGap = 12;     // between the badge and the detail beside it
        constexpr int kPartGap = 2;       // above the hint, and above the notes
        // The notes view starts this far from the footer's sides, so its text starts at the window's margin.
        constexpr int kNotesInset = StatusFooter::kMargin - kLinesInset;

        void setLabelText(juce::Label& label, const juce::String& text, bool& changed)
        {
            if (label.getText() == text)
                return;
            label.setText(text, juce::dontSendNotification);
            changed = true;
        }
    }

    StatusFooter::StatusFooter()
    {
        setOpaque(true);
        const auto add = [this](juce::Label& label, const juce::Font& font, juce::Colour colour) {
            label.setFont(font);
            label.setColour(juce::Label::textColourId, colour);
            label.setJustificationType(juce::Justification::centredLeft);
            label.setBorderSize(juce::BorderSize<int>(0));
            label.setMinimumHorizontalScale(1.0f);
            label.setInterceptsMouseClicks(false, false);
            addAndMakeVisible(label);
        };
        add(badge, ui::displayFont(16.0f), tokens::light);
        add(aside, ui::font(13.0f), tokens::steel);
        add(detail, ui::font(13.0f), tokens::steel);
        add(hint, ui::font(13.0f), tokens::silver);
        notes.onDismiss = [this](std::uint32_t bit) {
            if (onDismiss)
                onDismiss(bit);
        };
        addAndMakeVisible(notes);
    }

    void StatusFooter::setContent(const view::View& v)
    {
        bool changed = false;
        setLabelText(badge, fromStd(v.badge), changed);
        setLabelText(aside, fromStd(v.statusAside), changed);
        setLabelText(detail, fromStd(v.statusDetail), changed);
        badge.setColour(juce::Label::textColourId, ui::toneColour(v.badgeTone));
        // The aside and the detail are quiet beside the badge; only a real problem is red (8.8).
        aside.setColour(juce::Label::textColourId, v.statusAsideTone == Tone::Warning ? tokens::red : tokens::steel);
        detail.setColour(juce::Label::textColourId, v.statusDetailTone == Tone::Warning ? tokens::red : tokens::steel);
        const int notesBefore = notes.heightNeeded(notes.getWidth());
        notes.setContent(v.warnings, v.notes);
        if (changed || notes.heightNeeded(notes.getWidth()) != notesBefore)
        {
            plannedWidth = -1;
            resized();
        }
    }

    void StatusFooter::setHint(const juce::String& text, Tone tone)
    {
        bool changed = false;
        setLabelText(hint, text, changed);
        hint.setColour(juce::Label::textColourId, ui::toneColour(tone));
        if (changed)
        {
            plannedWidth = -1;
            resized();
        }
    }

    void StatusFooter::setReservedRight(int pixels)
    {
        const int next = std::max(0, pixels);
        if (next == reservedRight)
            return;
        reservedRight = next;
        plannedWidth = -1;
        resized();
    }

    StatusFooter::Plan StatusFooter::planFor(int width) const
    {
        Plan p;
        const int inner = std::max(100, width - 2 * kMargin);
        const juce::String detailText = detail.getText();
        p.badgeWidth = badge.getText().isEmpty()
                           ? 0
                           : static_cast<int>(std::ceil(juce::GlyphArrangement::getStringWidth(badge.getFont(), badge.getText()))) + 2;
        const int beside = inner - (p.badgeWidth > 0 ? p.badgeWidth + kBadgeGap : 0) - reservedRight;
        // The aside has the place beside the badge, so a detail with it goes under them.
        const bool asideShown = p.badgeWidth > 0 && aside.getText().isNotEmpty();
        if (detailText.isEmpty())
        {
            p.detailBeside = true;
        }
        else if (!asideShown && juce::GlyphArrangement::getStringWidth(detail.getFont(), detailText) <= static_cast<float>(beside))
        {
            p.detailBeside = true;
        }
        else
        {
            p.detailBeside = false;
            p.detailRows = rowsFor(detail.getFont(), detailText, inner, kTextRow, kMostDetailRows);
        }
        // With no badge and nothing kept at the right, a long detail starts where the status row would.
        p.statusRow = p.detailBeside || p.badgeWidth > 0 || reservedRight > 0;
        p.hintRows = hint.getText().isEmpty() ? 0 : rowsFor(hint.getFont(), hint.getText(), inner, kTextRow, kMostHintRows);
        p.notesHeight = notes.heightNeeded(width - 2 * kNotesInset);

        int height = kTopPad;
        if (p.statusRow)
            height += kStatusRow;
        if (!p.detailBeside)
            height += p.detailRows * kTextRow;
        if (p.hintRows > 0)
            height += kPartGap + p.hintRows * kTextRow;
        if (p.notesHeight > 0)
            height += kPartGap + p.notesHeight;
        p.height = height + kBottomPad;
        return p;
    }

    const StatusFooter::Plan& StatusFooter::plan(int width) const
    {
        // The window asks at every refresh; the texts are measured only when one of them has changed.
        if (width != plannedWidth)
        {
            planned = planFor(width);
            plannedWidth = width;
        }
        return planned;
    }

    int StatusFooter::heightNeeded(int width) const
    {
        return plan(width).height;
    }

    bool StatusFooter::detailShowsWhole() const
    {
        return detail.getText().isEmpty() || labelShowsWhole(detail);
    }

    void StatusFooter::resized()
    {
        const Plan p = plan(getWidth());
        const int inner = std::max(100, getWidth() - 2 * kMargin);
        int y = kTopPad;
        badge.setBounds(kMargin, y, p.badgeWidth, p.statusRow ? kStatusRow : 0);
        aside.setBounds(0, y, 0, 0);
        if (p.statusRow)
        {
            const int x = kMargin + (p.badgeWidth > 0 ? p.badgeWidth + kBadgeGap : 0);
            const int width = std::max(0, kMargin + inner - reservedRight - x);
            if (p.badgeWidth > 0 && aside.getText().isNotEmpty())
                aside.setBounds(x, y, width, kStatusRow);
            else if (p.detailBeside)
                detail.setBounds(x, y, width, kStatusRow);
            y += kStatusRow;
        }
        if (!p.detailBeside)
        {
            detail.setBounds(kMargin, y, inner, p.detailRows * kTextRow);
            y += p.detailRows * kTextRow;
        }
        if (p.hintRows > 0)
            y += kPartGap;
        hint.setBounds(kMargin, y, inner, p.hintRows * kTextRow);
        y += p.hintRows * kTextRow;
        if (p.notesHeight > 0)
            y += kPartGap;
        // In a footer cut short (a window too small for it all) the notes get what is left, and keep to one row each.
        notes.setBounds(kNotesInset, y, getWidth() - 2 * kNotesInset,
                        std::max(0, std::min(p.notesHeight, getHeight() - kBottomPad - y)));
    }

    void StatusFooter::paint(juce::Graphics& g)
    {
        // The window's own ground, so the footer is one with it wherever it starts; then the hairline.
        const auto* parent = getParentComponent();
        ui::drawGround(g, parent != nullptr ? parent->getLocalBounds().translated(-getX(), -getY()) : getLocalBounds());
        g.setColour(tokens::line);
        g.fillRect(kMargin, 0, getWidth() - 2 * kMargin, 1);
    }
}
