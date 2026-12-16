// The Deck window's tab layout (docs/design/deck-layout.md), label "deck":
//   - the shared rows (plugins/common: the TOTAL row, the fader row, the key row) lay out in their default mode as
//     they did before they could show a subset, child for child, so the old window and the parked Host see no change;
//   - each row shows only the parts asked for: the TOTAL row its four readings or its Hz pair, the fader row its
//     ruler or its range buttons, the key row its compact form or its tuning; the parts not shown take no room, and
//     content and callbacks work in every mode;
//   - the readings keep their places while their numbers change, the ruler stays whole with the side line under it,
//     and the compact key reading shows whole on one line or two;
//   - a value field in the display style: the display face, its box only under the mouse or while typed in;
//   - the tabbed window: 720 x 430, the top bar with its four tabs, the status footer; every control has one home,
//     shows only on its tab and overlaps nothing; the selected tab lives with the instance and is not saved;
//   - one left edge and one right edge on every tab: what a tab writes, heads or outlines starts on the left margin
//     and what reaches the right ends on the right margin; a ruler's thumb stops on the margins and its heading and
//     end labels stand on them; the Hz pair's arrow stands midway between the field and the result;
//   - the footer: the badge and the status detail, the detail under the badge when it is long, the warnings and the
//     sticky notes whole on every tab, over the tab and never under it; PRINT INCOMPLETE among the warnings on every
//     tab; a real note dismissed by its button; a hint after an edit on a tab that has no hint line;
//   - in the everyday states that make the footer taller (TAPE stopped or starved, the standing export warning,
//     reopened, FL at the new tempo, a print left incomplete) nothing a tab shows is under it: the Print tab's list
//     gives it the room, so the pre-fader line and the folder stay in view; under a taller footer a row its top
//     edge would cut through is covered whole;
//   - the Speed tab's hint and tempo note show whole, and so does the key's advice; its arm button and the Print
//     tab's are one switch;
//   - STEP on the Speed tab (8.5 "Steps"): its row between the readings and the ruler, which keeps its place with
//     PRINT ON EXPORT; each step, by a button or a notch of the wheel, one host gesture, and none at a limit; Up and
//     Down after a click on a step button, every other key left to the host, and the keyboard kept on the buttons
//     when one greys out at a limit; each button's tooltip says where it goes or why it cannot;
//   - leaving a tab lets go of what was held and commits what was being typed, and a question stays on top;
//   - the Live tab keeps its shape in THRU, disabled; the controls that moved to Speed and Settings still drive the
//     processor;
//   - the Settings tab's rows keep to one grid: every heading in the heading column or in the heading style, the
//     latency and the version in the range's row, no text squeezed;
//   - the Print tab: its rows fit the tab and its smallest height without overlap; the file's key and tempos lines
//     take room only while they say something; the export's print and the prints are tiles in a list that scrolls,
//     the newest first, each tile whole in the list's window or not in it; a name too long for its place is cut in
//     its middle and whole in its tooltip; the print's role and format are on Settings and still work;
//   - snapshots of every state DESIGN 8.7 and 8.8 name, on the tab where it shows, at 100 % and 150 %, and TAPE
//     looping at 200 %, each tab checked as it is drawn: <build>/snapshots/tabs-<nn>-<state>-<tab>-<scale>.png.
// The settings file is the test's own (SPOOL_TEST_SETTINGS, development builds), so nothing of the user's is read or
// written.

#include "DeckStyle.h"
#include "DeckViewModel.h"
#include "Editor.h"
#include "Processor.h"
#include "deck_test_support.h"

#include "common/KeyView.h"
#include "common/Notifications.h"
#include "common/StripControls.h"
#include "common/StripModel.h"
#include "common/StripRows.h"
#include "common/Style.h"

#include "spool_core/GesturePlan.h"
#include "spool_core/LoopTracker.h"
#include "spool_core/Units.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <vector>

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter();

using namespace spool;
using namespace spool::deck;

namespace
{
    // Every component under `parent` with its bounds in its own parent, depth first: "0:0,0,56,30", "2.0:0,0,82,30".
    // The path is the child's index at each level.
    void collectBounds(const juce::Component& parent, const std::string& prefix, std::vector<std::string>& out)
    {
        for (int i = 0; i < parent.getNumChildComponents(); ++i)
        {
            const juce::Component& child = *parent.getChildComponent(i);
            const std::string path = prefix + std::to_string(i);
            const juce::Rectangle<int> b = child.getBounds();
            out.push_back(path + ":" + std::to_string(b.getX()) + "," + std::to_string(b.getY()) + ","
                          + std::to_string(b.getWidth()) + "," + std::to_string(b.getHeight()));
            collectBounds(child, path + ".", out);
        }
    }

    std::vector<std::string> boundsUnder(juce::Component& row, int width, int height)
    {
        row.setSize(width, height);
        std::vector<std::string> out;
        collectBounds(row, {}, out);
        return out;
    }

    // Whether every component under `parent` is set visible.
    bool allVisible(const juce::Component& parent)
    {
        for (int i = 0; i < parent.getNumChildComponents(); ++i)
            if (!parent.getChildComponent(i)->isVisible() || !allVisible(*parent.getChildComponent(i)))
                return false;
        return true;
    }
}

TEST_CASE("rows: the default parts lay out as before", "[deck][editor][tabs]")
{
    const juce::ScopedJuceInitialiser_GUI juce;
    REQUIRE(style::fontsEmbedded());  // the buttons' widths come from the faces
    const common::ui::StyleUse use(style::fontFiles());

    // The lists are the rows' layout as the MS3 window had it (1280 wide, 24 px margins), taken from the code before
    // the rows learned to show a subset.
    common::ui::TotalRow total;
    const std::vector<std::string> totalBefore = {
        "0:0,0,56,30",     "1:56,0,18,30",    "2:74,0,82,30",   "2.0:0,0,82,30",  "2.1:82,0,0,30",  "3:166,0,22,30",
        "4:188,0,74,30",   "4.0:0,0,74,30",   "4.1:74,0,0,30",  "5:272,0,14,30",  "6:286,0,82,30",  "6.0:0,0,82,30",
        "6.1:82,0,0,30",   "7:378,0,14,30",   "8:392,0,88,30",  "8.0:0,0,88,30",  "8.1:88,0,0,30",  "9:502,0,24,30",
        "10:526,0,84,30",  "10.0:0,0,84,30",  "10.1:84,0,0,30", "11:610,0,26,30", "12:636,0,84,30", "12.0:0,0,84,30",
        "12.1:84,0,0,30",  "13:726,2,54,26"};
    CHECK(boundsUnder(total, 1232, 30) == totalBefore);
    CHECK(allVisible(total));

    common::ui::FaderRow fader{"SPEED"};
    const std::vector<std::string> faderBefore = {
        "0:0,12,56,24",    "1:56,0,804,60",   "2:872,2,294,24", "2.0:0,0,33,24",  "2.1:39,0,33,24", "2.2:78,0,38,24",
        "2.3:122,0,37,24", "2.4:165,0,54,24", "2.5:225,0,65,24", "3:1170,2,46,24", "3.0:0,0,46,24", "3.1:46,0,0,24",
        "4:1216,2,16,24",  "5:872,28,360,32"};
    CHECK(boundsUnder(fader, 1232, 60) == faderBefore);
    CHECK(allVisible(fader));

    common::KeyView key;
    const std::vector<std::string> keyBefore = {
        "0:0,0,56,30",     "1:56,0,118,30",   "1.0:0,0,118,30", "1.1:118,0,0,30", "2:180,0,80,30",  "2.0:0,0,80,30",
        "2.1:80,0,0,30",   "3:260,0,30,30",   "4:290,0,830,30", "5:1120,0,112,30", "6:56,30,1176,18"};
    CHECK(boundsUnder(key, 1232, 48) == keyBefore);
    CHECK(allVisible(key));

    // The snap row, the Host's whole row (the Deck's tabs have their own STEP row and glide field).
    common::ui::SnapRow snap;
    const std::vector<std::string> snapBefore = {
        "0:0,0,40,30",    "1:40,2,158,26", "1.0:0,0,36,26", "1.1:42,0,70,26", "1.2:118,0,40,26",
        "2:220,0,44,30",  "3:264,0,52,30", "3.0:0,0,52,30", "3.1:52,0,0,30",  "4:316,0,26,30"};
    CHECK(boundsUnder(snap, 1232, 30) == snapBefore);
    CHECK(allVisible(snap));
    CHECK(snap.idealWidth() == 342);
}

//==================================================================================================
// The rows' parts: one row class shows a subset, so a tab takes only what it needs.

namespace
{
    using common::KeyView;
    using common::ui::FaderRow;
    using common::ui::TotalRow;
    using common::ui::ValueField;
    using Tone = common::strip::Tone;

    // The children of a row that show: set visible, with bounds that are not empty.
    std::vector<juce::Component*> shownIn(juce::Component& row)
    {
        std::vector<juce::Component*> out;
        for (auto* child : row.getChildren())
            if (child->isVisible() && !child->getBounds().isEmpty())
                out.push_back(child);
        return out;
    }

    // `count` parts show, inside the row and beside each other; every other child is hidden and takes no room.
    void checkParts(juce::Component& row, std::size_t count)
    {
        const auto shown = shownIn(row);
        CHECK(shown.size() == count);
        for (std::size_t i = 0; i < shown.size(); ++i)
        {
            INFO("part " << i << " at " << shown[i]->getBounds().toString().toStdString());
            CHECK(row.getLocalBounds().contains(shown[i]->getBounds()));
            for (std::size_t j = i + 1; j < shown.size(); ++j)
                CHECK_FALSE(shown[i]->getBounds().intersects(shown[j]->getBounds()));
        }
        for (auto* child : row.getChildren())
        {
            if (std::find(shown.begin(), shown.end(), child) != shown.end())
                continue;
            CHECK_FALSE(child->isVisible());
            CHECK(child->getBounds().isEmpty());
        }
    }

    TotalRow::Content totals(const char* percent, const char* semitones, const char* cents, const char* ratio)
    {
        return {percent, semitones, "+1 st +19.4 c", cents, ratio, "440.00", "471.43"};
    }

    KeyView::Content keyContent(const char* reading, const char* advice = "exact +1 st at RESULT 148.325")
    {
        return {"A min (8A)", "+0.00 c", reading, "A4 = 445.0", advice, Tone::Normal};
    }

    // The text box of a value field (its first child).
    juce::Label& boxOf(juce::Component& field)
    {
        auto* label = dynamic_cast<juce::Label*>(field.getChildComponent(0));
        REQUIRE(label != nullptr);
        return *label;
    }

    // Commits a text as Enter does after typing it.
    void typeInto(juce::Component& field, const juce::String& text)
    {
        boxOf(field).setText(text, juce::sendNotification);
    }

    juce::String textOf(juce::Component* field)
    {
        auto* value = dynamic_cast<ValueField*>(field);
        REQUIRE(value != nullptr);
        return value->getText();
    }

    juce::Label& labelAt(juce::Component& row, int child)
    {
        auto* label = dynamic_cast<juce::Label*>(row.getChildComponent(child));
        REQUIRE(label != nullptr);
        return *label;
    }

    // Whether a label draws its whole text: fitted as the look-and-feel fits it (LookAndFeel_V2::drawLabel), every
    // character of the text is there, in order, and none lies outside the label.
    bool showsWhole(const juce::Label& label)
    {
        const juce::Font font = label.getFont();
        const auto area = label.getBorderSize().subtractedFrom(label.getLocalBounds()).toFloat();
        juce::GlyphArrangement fitted;
        fitted.addFittedText(font, label.getText(), area.getX(), area.getY(), area.getWidth(), area.getHeight(),
                             label.getJustificationType(), juce::jmax(1, static_cast<int>(area.getHeight() / font.getHeight())),
                             label.getMinimumHorizontalScale());
        juce::GlyphArrangement line;
        line.addLineOfText(font, label.getText(), 0.0f, 0.0f);
        const auto ink = [](const juce::GlyphArrangement& glyphs) {
            juce::String out;
            for (int i = 0; i < glyphs.getNumGlyphs(); ++i)
                if (!glyphs.getGlyph(i).isWhitespace())
                    out += glyphs.getGlyph(i).getCharacter();
            return out;
        };
        const auto box = fitted.getBoundingBox(0, fitted.getNumGlyphs(), false);
        return ink(line).isNotEmpty() && ink(fitted) == ink(line) && box.getX() >= area.getX() - 0.5f
               && box.getRight() <= area.getRight() + 0.5f;
    }

    // The mouse comes over a value field's box, or leaves it.
    void hover(ValueField& field, bool over)
    {
        juce::Label& box = boxOf(field);
        const juce::Point<float> at{4.0f, 4.0f};
        const juce::Time now = juce::Time::getCurrentTime();
        const juce::MouseEvent e(juce::Desktop::getInstance().getMainMouseSource(), at, juce::ModifierKeys(), 1.0f, 0.0f, 0.0f,
                                 0.0f, 0.0f, &box, &box, now, at, now, 1, false);
        if (over)
            box.mouseEnter(e);
        else
            box.mouseExit(e);
    }

    // Whether a value field's box is drawn (its fill and its outline): the pixels at the middle of its left edge.
    bool boxDrawn(ValueField& field)
    {
        const juce::Image image = field.createComponentSnapshot(field.getLocalBounds(), true, 1.0f, juce::SoftwareImageType{});
        const int y = field.getHeight() / 2;
        return image.getPixelAt(0, y).getAlpha() > 0 || image.getPixelAt(3, y).getAlpha() > 0;
    }
}

TEST_CASE("rows: Readings Tuning Fader Ranges Compact show only their parts", "[deck][editor][tabs]")
{
    const juce::ScopedJuceInitialiser_GUI juce;
    REQUIRE(style::fontsEmbedded());
    const common::ui::StyleUse use(style::fontFiles());

    // The four totals, each a number and its unit: 8 parts and no caption, whatever caption is passed, in 400 px.
    for (const char* caption : {"", "TOTAL"})
    {
        TotalRow readings{caption, TotalRow::Parts::Readings};
        CHECK(readings.idealWidth() <= 400);
        readings.setSize(readings.idealWidth(), 28);
        readings.setContent(totals("+7.143", "+1.194", "+119.44", "1.071429"));
        checkParts(readings, 8);
        // The longest numbers the fields show.
        readings.setContent(totals("+100.000", "-24.000", "-2400.00", "0.250000"));
        checkParts(readings, 8);
    }

    // The Hz pair: from, the arrow, to, Hz and the pairs menu. It fits the Settings tab's right column (268 px) beside
    // an 84 px caption.
    TotalRow tuning{"", TotalRow::Parts::Tuning};
    CHECK(tuning.idealWidth() <= 184);
    tuning.setSize(tuning.idealWidth(), 30);
    tuning.setContent(totals("+7.143", "+1.194", "+119.44", "1.071429"));
    checkParts(tuning, 5);
    // "pairs" has its own width in its pill, which draws its words a third of its height in from each side.
    {
        auto* pairs = dynamic_cast<juce::TextButton*>(tuning.getChildComponent(13));
        REQUIRE(pairs != nullptr);
        REQUIRE(pairs->getButtonText() == "pairs");
        const float words = juce::GlyphArrangement::getStringWidth(common::ui::font(12.5f, true), pairs->getButtonText());
        const int room = pairs->getWidth() - 2 * std::max(4, pairs->getHeight() / 3);
        INFO("pairs at " << pairs->getBounds().toString().toStdString() << ": " << words << " px of words in " << room);
        CHECK(words <= static_cast<float>(room));
        CHECK(pairs->getRight() == tuning.idealWidth());
    }

    // Everything: the width the strip's row takes.
    CHECK(TotalRow{}.idealWidth() == 780);

    // The ruler with the side line under it, over the whole width; no caption.
    FaderRow ruler{"SPEED", FaderRow::Parts::Fader};
    ruler.setSize(664, ruler.idealHeight());
    checkParts(ruler, 2);
    CHECK(ruler.fader.isVisible());
    CHECK(ruler.side.isVisible());

    // The range buttons, the custom span and its "%".
    FaderRow ranges{"SPEED", FaderRow::Parts::Ranges};
    ranges.setSize(580, 30);
    checkParts(ranges, 3);
    CHECK(ranges.ranges.isVisible());
    CHECK(ranges.custom.isVisible());
    // They end at the row's own width, so a window can put something after them; a ruler has no width of its own.
    {
        int ends = 0;
        for (const auto* part : shownIn(ranges))
            ends = std::max(ends, part->getRight());
        CHECK(ranges.idealWidth() == ends);
        CHECK(ranges.idealWidth() < 400);
        CHECK(ruler.idealWidth() == 0);
        CHECK(FaderRow{"SPEED"}.idealWidth() == 0);
    }

    // KEY, the typed key, the arrow, the reading, and the advice under them.
    KeyView compact{KeyView::Layout::Compact};
    compact.setSize(280, 44);
    compact.setContent(keyContent("Bb min (3A) +19.4 c"));
    checkParts(compact, 5);

    // The tuning field and the equivalent A4.
    KeyView keyTuning{KeyView::Layout::Tuning};
    keyTuning.setSize(184, 30);
    keyTuning.setContent(keyContent("Bb min (3A) +19.4 c"));
    checkParts(keyTuning, 2);
}

TEST_CASE("rows: every part keeps its content and its callbacks", "[deck][editor][tabs]")
{
    const juce::ScopedJuceInitialiser_GUI juce;
    const common::ui::StyleUse use(style::fontFiles());

    // The TOTAL row's children: the caption, then unit and field for %, st, c and x, then Hz, from, the arrow, to, pairs.
    for (const auto parts : {TotalRow::Parts::All, TotalRow::Parts::Readings, TotalRow::Parts::Tuning})
    {
        INFO("TotalRow parts " << static_cast<int>(parts));
        TotalRow row{"TOTAL", parts};
        row.setSize(row.idealWidth(), 30);
        std::vector<std::string> typed;
        row.onTotalTyped = [&typed](common::strip::Field field, const juce::String& text) {
            typed.push_back((field == common::strip::Field::Percent ? "percent " : "another total ") + text.toStdString());
        };
        row.onHzFromTyped = [&typed](const juce::String& text) { typed.push_back("from " + text.toStdString()); };
        row.onHzToTyped = [&typed](const juce::String& text) { typed.push_back("to " + text.toStdString()); };

        row.setContent(totals("+7.143", "+1.194", "+119.44", "1.071429"));
        REQUIRE(row.getNumChildComponents() == 14);
        CHECK(textOf(row.getChildComponent(2)) == "+7.143");
        CHECK(textOf(row.getChildComponent(4)) == "+1.194");
        CHECK(textOf(row.getChildComponent(6)) == "+119.44");
        CHECK(textOf(row.getChildComponent(8)) == "1.071429");
        CHECK(textOf(row.getChildComponent(10)) == "440.00");
        CHECK(textOf(row.getChildComponent(12)) == "471.43");

        typeInto(*row.getChildComponent(2), "5");
        typeInto(*row.getChildComponent(10), "444");
        typeInto(*row.getChildComponent(12), "432");
        CHECK(typed == std::vector<std::string>{"percent 5", "from 444", "to 432"});
    }

    // The KEY row's children: the caption, the key, the tuning, the arrow, the reading, A4, the advice.
    for (const auto layout : {KeyView::Layout::Full, KeyView::Layout::Compact, KeyView::Layout::Tuning})
    {
        INFO("KeyView layout " << static_cast<int>(layout));
        KeyView key{layout};
        key.setSize(280, 44);
        std::vector<std::string> typed;
        key.onKeyTyped = [&typed](const juce::String& text) { typed.push_back("key " + text.toStdString()); };
        key.onTuningTyped = [&typed](const juce::String& text) { typed.push_back("tuning " + text.toStdString()); };

        key.setContent(keyContent("Bb min (3A) +19.4 c"));
        REQUIRE(key.getNumChildComponents() == 7);
        CHECK(textOf(key.getChildComponent(1)) == "A min (8A)");
        CHECK(textOf(key.getChildComponent(2)) == "+0.00 c");
        CHECK(labelAt(key, 4).getText() == "Bb min (3A) +19.4 c");
        CHECK(labelAt(key, 5).getText() == "A4 = 445.0");
        CHECK(labelAt(key, 6).getText() == "exact +1 st at RESULT 148.325");

        typeInto(*key.getChildComponent(1), "C maj");
        typeInto(*key.getChildComponent(2), "+7.85");
        CHECK(typed == std::vector<std::string>{"key C maj", "tuning +7.85"});
    }

    for (const auto parts : {FaderRow::Parts::All, FaderRow::Parts::Fader, FaderRow::Parts::Ranges})
    {
        INFO("FaderRow parts " << static_cast<int>(parts));
        FaderRow row{"SPEED", parts};
        row.setSize(664, row.idealHeight());
        std::vector<std::string> done;
        row.onCustomTyped = [&done](const juce::String& text) { done.push_back("custom " + text.toStdString()); };
        row.ranges.onChoose = [&done](int index) { done.push_back("range " + std::to_string(index)); };

        row.custom.setText("12");
        CHECK(row.custom.getText() == "12");
        typeInto(row.custom, "16");
        auto* wide = dynamic_cast<juce::Button*>(row.ranges.getChildComponent(4));
        REQUIRE(wide != nullptr);
        REQUIRE(wide->onClick != nullptr);
        wide->onClick();
        CHECK(done == std::vector<std::string>{"custom 16", "range 4"});

        row.fader.setRange(-10.0, 10.0, 0.05);
        row.fader.setValue(7.15);
        CHECK(row.fader.value() == 7.15);
    }

    // The snap row (the Host's; the Deck has its own STEP row, "speed tab: the STEP row ...").
    {
        common::ui::SnapRow row;
        row.setSize(row.idealWidth(), 30);
        std::vector<std::string> done;
        row.onGlideTyped = [&done](const juce::String& text) { done.push_back("glide " + text.toStdString()); };
        row.snap.onChoose = [&done](int index) { done.push_back("snap " + std::to_string(index)); };

        row.glide.setText("80");
        CHECK(row.glide.getText() == "80");
        typeInto(row.glide, "120");
        auto* semitone = dynamic_cast<juce::Button*>(row.snap.getChildComponent(1));
        REQUIRE(semitone != nullptr);
        REQUIRE(semitone->onClick != nullptr);
        semitone->onClick();
        CHECK(done == std::vector<std::string>{"glide 120", "snap 1"});
    }
}

TEST_CASE("rows: each reading keeps its place and its unit follows the number", "[deck][editor][tabs]")
{
    const juce::ScopedJuceInitialiser_GUI juce;
    REQUIRE(style::fontsEmbedded());
    const common::ui::StyleUse use(style::fontFiles());

    TotalRow row{"", TotalRow::Parts::Readings};
    row.setSize(row.idealWidth(), 28);

    // Unit and field of each total, in child order: 1 and 2 for %, 3 and 4 for st, 5 and 6 for c, 7 and 8 for x.
    const auto unit = [&row](int total) { return row.getChildComponent(1 + 2 * total); };
    const auto field = [&row](int total) { return row.getChildComponent(2 + 2 * total); };
    const auto checkEach = [&] {
        for (int total = 0; total < 4; ++total)
        {
            INFO("total " << total << ": " << textOf(field(total)).toStdString());
            // The number shows whole in its box, the box is the whole field, and the unit starts where it ends.
            const juce::Label& box = boxOf(*field(total));
            const float text = juce::GlyphArrangement::getStringWidth(box.getFont(), box.getText());
            CHECK(text <= static_cast<float>(box.getBorderSize().subtractedFrom(box.getLocalBounds()).getWidth()));
            CHECK(box.getWidth() == field(total)->getWidth());
            CHECK(unit(total)->getX() == field(total)->getRight());
            // The box hugs the number: no more than a few pixels to spare, so number and unit read as one.
            CHECK(static_cast<float>(field(total)->getWidth()) <= text + 16.0f);
        }
    };

    row.setContent(totals("+7.143", "+1.194", "+119.44", "1.071429"));
    checkEach();
    const int places[] = {field(0)->getX(), field(1)->getX(), field(2)->getX(), field(3)->getX()};
    const int percentWidth = field(0)->getWidth();
    CHECK(places[0] == 0);

    // Longer numbers: every reading starts where it did, only its own unit moves.
    row.setContent(totals("+100.000", "+12.000", "+1200.00", "2.000000"));
    checkEach();
    for (int total = 0; total < 4; ++total)
        CHECK(field(total)->getX() == places[total]);
    CHECK(field(0)->getWidth() > percentWidth);
    CHECK(unit(3)->getRight() <= row.getWidth());

    // The readings are quiet: a number shows its box only under the mouse or while it is typed in.
    auto* percent = dynamic_cast<ValueField*>(field(0));
    REQUIRE(percent != nullptr);
    CHECK_FALSE(boxDrawn(*percent));
    hover(*percent, true);
    CHECK(boxDrawn(*percent));
    hover(*percent, false);
    CHECK_FALSE(boxDrawn(*percent));
}

TEST_CASE("rows: the fader part keeps the ruler whole with the side line under it", "[deck][editor][tabs]")
{
    const juce::ScopedJuceInitialiser_GUI juce;
    const common::ui::StyleUse use(style::fontFiles());

    // The ruler needs 56 px: its line 30 px down, the labels' centre 19 px under the line. The side line needs 16 more.
    FaderRow row{"SPEED", FaderRow::Parts::Fader};
    CHECK(row.idealHeight() == 72);
    row.setSize(664, row.idealHeight());
    CHECK(row.fader.getBounds() == juce::Rectangle<int>(0, 0, 664, 56));
    CHECK(row.fader.lineY() == 30.0f);
    CHECK(row.side.getY() >= row.fader.getBottom());
    CHECK(row.side.getHeight() >= 14);
    CHECK(row.side.getBottom() <= row.getHeight());
    // The side line's text starts on the row's left edge, where the ruler's first label does ("rows: the fader
    // part's ruler runs from edge to edge"), and may run to the row's right edge.
    CHECK(row.side.getX() + row.side.getBorderSize().getLeft() == 0);
    CHECK(row.side.getRight() == row.getWidth());

    // In less than that the ruler stays whole and the side line is left out, never drawn over the ruler.
    row.setSize(664, 56);
    CHECK(row.fader.getBounds() == juce::Rectangle<int>(0, 0, 664, 56));
    CHECK(row.side.getBounds().isEmpty());

    // The other parts' heights.
    CHECK(FaderRow{"SPEED"}.idealHeight() == 60);
    CHECK(FaderRow{"SPEED", FaderRow::Parts::Ranges}.idealHeight() == 28);
}

namespace
{
    // The columns of a component's own drawing that hold ink in the rows from `top` to `bottom`: from the first to
    // one past the last, or nothing. A hairline, a wash or a field's outline is no ink: only what is drawn at more
    // than half strength counts (text, a pill's fill, a major tick).
    juce::Range<int> inkColumns(juce::Component& part, int top, int bottom)
    {
        const juce::Image image = part.createComponentSnapshot(part.getLocalBounds(), true, 1.0f, juce::SoftwareImageType{});
        int first = -1;
        int last = -1;
        for (int x = 0; x < image.getWidth(); ++x)
            for (int y = std::max(0, top); y < std::min(bottom, image.getHeight()); ++y)
                if (image.getPixelAt(x, y).getAlpha() > 128)
                {
                    first = first < 0 ? x : first;
                    last = x;
                    break;
                }
        return first < 0 ? juce::Range<int>() : juce::Range<int>(first, last + 1);
    }
}

TEST_CASE("rows: the fader part's ruler runs from edge to edge", "[deck][editor][tabs]")
{
    // In a tab the ruler is a row of its own, so it keeps to the tab's edges: its line is inset by half the thumb's
    // square and no more, the thumb at an end of the range stops on the row's edge, and the end labels, the value
    // over the thumb and the line under the ruler start and end on the edges too.
    const juce::ScopedJuceInitialiser_GUI juce;
    REQUIRE(style::fontsEmbedded());
    const common::ui::StyleUse use(style::fontFiles());

    FaderRow row{"SPEED", FaderRow::Parts::Fader};
    row.setSize(664, row.idealHeight());
    common::ui::StripFader& fader = row.fader;
    fader.setRange(-10.0, 10.0, 0.05);
    fader.setEndTexts("-10", "+10");
    CHECK(fader.trackArea().getX() == 6.0f);
    CHECK(fader.trackArea().getRight() == 658.0f);

    const int line = juce::roundToInt(fader.lineY());
    // Whether the thumb's silver is drawn in a column, on a row through the square.
    const auto silverAt = [&fader, line](int column) {
        const juce::Image image = fader.createComponentSnapshot(fader.getLocalBounds(), true, 1.0f, juce::SoftwareImageType{});
        const juce::Colour pixel = image.getPixelAt(column, line + 3);
        return pixel.getAlpha() == 255 && pixel.getGreen() > 150;
    };
    // The value's text, over the thumb.
    const auto valueInk = [&fader] { return inkColumns(fader, 0, 18); };

    fader.setValue(-10.0);
    fader.setValueText("-10.000 %");
    CHECK(silverAt(0));
    CHECK(silverAt(11));
    CHECK_FALSE(silverAt(13));
    CHECK(valueInk().getStart() <= 2);

    fader.setValue(10.0);
    fader.setValueText("+10.000 %");
    CHECK(silverAt(663));
    CHECK(silverAt(652));
    CHECK_FALSE(silverAt(650));
    CHECK(valueInk().getEnd() >= 662);

    // Away from the ends the value is centred over the thumb, as it was.
    fader.setValue(0.0);
    fader.setValueText("0.000 %");
    const juce::Range<int> centred = valueInk();
    CHECK(std::abs((centred.getStart() + centred.getEnd()) / 2 - 332) <= 2);

    // The end labels, 19 px under the line: the first starts on the left edge, the last ends on the right edge.
    const juce::Range<int> labels = inkColumns(fader, line + 12, line + 26);
    INFO("the labels' ink from " << labels.getStart() << " to " << labels.getEnd());
    CHECK(labels.getStart() <= 2);
    CHECK(labels.getEnd() >= 662);

    // The line under the ruler starts on the left edge as well.
    CHECK(row.side.getX() + row.side.getBorderSize().getLeft() == 0);

    // The whole row keeps its ruler as it was: the line 18 px in, the end labels centred under its ends.
    FaderRow whole{"SPEED"};
    whole.setSize(1232, 60);
    whole.fader.setRange(-10.0, 10.0, 0.05);
    whole.fader.setEndTexts("-10", "+10");
    CHECK(whole.fader.trackArea().getX() == 18.0f);
    const int wholeLine = juce::roundToInt(whole.fader.lineY());
    const juce::Range<int> wholeLabels = inkColumns(whole.fader, wholeLine + 12, wholeLine + 26);
    CHECK(wholeLabels.getStart() >= 6);
    CHECK(wholeLabels.getStart() <= 14);
}

TEST_CASE("rows: the Hz pair's arrow stands midway between the field and the result", "[deck][editor][tabs]")
{
    const juce::ScopedJuceInitialiser_GUI juce;
    REQUIRE(style::fontsEmbedded());
    const common::ui::StyleUse use(style::fontFiles());

    TotalRow tuning{"", TotalRow::Parts::Tuning};
    tuning.setSize(tuning.idealWidth(), 30);
    juce::Component& from = *tuning.getChildComponent(10);
    juce::Component& result = *tuning.getChildComponent(12);
    juce::Component& pairs = *tuning.getChildComponent(13);
    for (const char* to : {"492.80", "471.43", "440.00", "111.11"})
    {
        INFO("440.00 -> " << to);
        tuning.setContent({"+12.000", "+1.962", "+1 st +96.2 c", "+196.20", "1.120000", "440.00", to});
        // What is drawn after the field, on the text's rows: the arrow, a gap, then the result's digits, the unit and
        // the pill's words. The field's own outline and wash are no ink.
        const juce::Image image = tuning.createComponentSnapshot(tuning.getLocalBounds(), true, 1.0f, juce::SoftwareImageType{});
        const auto inked = [&image](int x) {
            for (int y = 9; y < 21; ++y)
                if (image.getPixelAt(x, y).getAlpha() > 128)
                    return true;
            return false;
        };
        int arrowFirst = from.getRight();
        while (arrowFirst < pairs.getX() && !inked(arrowFirst))
            ++arrowFirst;
        // The arrow's two characters may stand a pixel or two apart; the result is further off than that.
        int arrowEnd = arrowFirst;
        for (int x = arrowFirst; x < pairs.getX(); ++x)
        {
            if (inked(x))
                arrowEnd = x + 1;
            else if (x - arrowEnd >= 4)
                break;
        }
        int resultFirst = arrowEnd;
        while (resultFirst < pairs.getX() && !inked(resultFirst))
            ++resultFirst;
        const int before = arrowFirst - from.getRight();
        const int after = resultFirst - arrowEnd;
        INFO("the field ends at " << from.getRight() << ", the arrow from " << arrowFirst << " to " << arrowEnd
                                  << ", the result from " << resultFirst << ": " << before << " px before the arrow, " << after
                                  << " px after it");
        REQUIRE(arrowEnd > arrowFirst);
        REQUIRE(resultFirst < pairs.getX());
        CHECK(arrowEnd - arrowFirst <= 14);
        CHECK(std::abs(before - after) <= 1);
        CHECK(before >= 5);
        // The result's box shows under the mouse: the arrow keeps clear of it too.
        CHECK(arrowEnd <= result.getX());
    }
    // The pair still takes the Settings tab's 184 px, and "pairs" ends them.
    CHECK(tuning.idealWidth() == 184);
    CHECK(pairs.getRight() == 184);
    checkParts(tuning, 5);
}

TEST_CASE("rows: the compact key reading shows whole on one line or two", "[deck][editor][tabs]")
{
    const juce::ScopedJuceInitialiser_GUI juce;
    REQUIRE(style::fontsEmbedded());
    const common::ui::StyleUse use(style::fontFiles());

    // The check itself: a label too small for its text does not show it whole.
    juce::Label cut;
    cut.setFont(common::ui::font(13.0f));
    cut.setText("between F# min (11A) +45.0 c and G min (6A) -55.0 c", juce::dontSendNotification);
    cut.setSize(90, 16);
    REQUIRE_FALSE(showsWhole(cut));

    KeyView key{KeyView::Layout::Compact};
    key.setSize(280, 44);
    juce::Label& reading = labelAt(key, 4);
    juce::Label& advice = labelAt(key, 6);

    // One key, or both neighbours (9.1), note names or Camelot first, or no key at all.
    for (const char* text : {"Bb min (3A) +19.4 c", "between F# min (11A) +45.0 c and G min (6A) -55.0 c",
                             "between 11A (F# min) +45.0 c and 6A (G min) -55.0 c", "+1 st +19.4 c",
                             "between +1 st +45.0 c and +2 st -55.0 c", "-"})
    {
        INFO(text);
        key.setContent(keyContent(text));
        CHECK(showsWhole(reading));
        // The words are the view-model's; only the places where the line may break are chosen.
        CHECK(reading.getText().replaceCharacter(juce::juce_wchar(0x00a0), ' ') == juce::String(text));
        CHECK(reading.getTooltip() == juce::String(text));
    }

    // A reading that fits one line is drawn larger than one that needs two.
    key.setContent(keyContent("Bb min (3A) +19.4 c"));
    const float oneLine = reading.getFont().getHeight();
    key.setContent(keyContent("between F# min (11A) +45.0 c and G min (6A) -55.0 c"));
    CHECK(reading.getFont().getHeight() < oneLine);
    // Both neighbours break between them, not inside one.
    CHECK(reading.getText() == juce::String(juce::CharPointer_UTF8("between\xc2\xa0"
                                                                    "F#\xc2\xa0min\xc2\xa0(11A)\xc2\xa0+45.0\xc2\xa0"
                                                                    "c and\xc2\xa0G\xc2\xa0min\xc2\xa0(6A)\xc2\xa0-55.0\xc2\xa0"
                                                                    "c")));

    // The advice shows whole when it is the landing alone; a longer one is whole in the tooltip.
    CHECK(showsWhole(advice));
    const char* longAdvice = "set FL to 148.325 for exactly Bb min     keep 124.000: shift the vocal -45.04 c (no longer pure "
                             "varispeed), or retune the beat +45.04 c (its channels' pitch)";
    key.setContent(keyContent("Bb min (3A) +19.4 c", longAdvice));
    CHECK(advice.getText() == juce::String(longAdvice));
    CHECK(advice.getTooltip() == juce::String(longAdvice));
}

TEST_CASE("rows: a value field in the display style is the display face with a quiet box", "[deck][editor][tabs]")
{
    const juce::ScopedJuceInitialiser_GUI juce;
    REQUIRE(style::fontsEmbedded());
    const common::ui::StyleUse use(style::fontFiles());

    // As it was: Inter, in a box.
    ValueField plain;
    plain.setValueWidth(240);
    plain.setSize(240, 70);
    plain.setText("150.000");
    CHECK(boxOf(plain).getFont().getTypefacePtr()->getName().startsWith("Inter"));
    CHECK(boxDrawn(plain));
    hover(plain, true);
    hover(plain, false);
    CHECK(boxDrawn(plain));

    // The display style: Instrument Sans at the height asked for; the box only under the mouse.
    ValueField display;
    display.setValueWidth(240);
    display.setSize(240, 70);
    display.setText("150.000");
    display.setDisplayStyle(60.0f);
    const juce::Font font = boxOf(display).getFont();
    CHECK(font.getTypefacePtr()->getName().startsWith("Instrument Sans"));
    CHECK(std::abs(font.getHeight() - 60.0f) < 0.01f);
    CHECK_FALSE(boxDrawn(display));
    hover(display, true);
    CHECK(boxDrawn(display));
    hover(display, false);
    CHECK_FALSE(boxDrawn(display));

    // The number is drawn all the same, and the field says how wide its number is.
    const juce::Image image = display.createComponentSnapshot(display.getLocalBounds(), true, 1.0f, juce::SoftwareImageType{});
    int inked = 0;
    for (int x = 0; x < image.getWidth(); ++x)
        inked += image.getPixelAt(x, image.getHeight() / 2).getAlpha() > 0 ? 1 : 0;
    CHECK(inked > 40);
    const float text = juce::GlyphArrangement::getStringWidth(font, "150.000");
    CHECK(static_cast<float>(display.fittedWidth()) >= text + 12.0f);
    CHECK(static_cast<float>(display.fittedWidth()) <= text + 16.0f);

    // A field that is not typed into has no box at all, as before.
    display.setEditable(false);
    hover(display, true);
    CHECK_FALSE(boxDrawn(display));
}

//==================================================================================================
// The tabbed window: the top bar, the four tabs, the status footer.

namespace
{
    constexpr double kRate = 48000.0;
    constexpr int kBlock = 512;
    constexpr int kMargin = 28;
    constexpr int kTopBar = 56;

    double centsOf(double ratio)
    {
        return 1200.0 * std::log2(ratio);
    }

    bool waitFor(const std::function<bool()>& condition, int timeoutMs)
    {
        const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
        while (std::chrono::steady_clock::now() < until)
        {
            if (condition())
                return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        return condition();
    }

    // The test's own settings file, the print format already answered.
    class OwnSettings
    {
    public:
        OwnSettings()
            : dir(test::deck::freshDirectory("tab-layout-settings"))
        {
            REQUIRE(dir.getChildFile("settings.json").replaceWithText(R"({"printFormat":"int24","printOvers":"trim"})"));
            spool::test::deck::setTestEnvironment("SPOOL_TEST_SETTINGS", dir.getChildFile("settings.json").getFullPathName());
            if (juce::SystemStats::getEnvironmentVariable("SPOOL_LOG_DIR", {}).isEmpty())
                spool::test::deck::setTestEnvironment("SPOOL_LOG_DIR", juce::File(SPOOL_DECK_TEST_DIR).getChildFile("logs").getFullPathName());
        }
        ~OwnSettings() { spool::test::deck::setTestEnvironment("SPOOL_TEST_SETTINGS", {}); }
        OwnSettings(const OwnSettings&) = delete;
        OwnSettings& operator=(const OwnSettings&) = delete;
        const juce::File dir;
    };

    // The host's transport, read by the audio thread. It can stop sending a tempo.
    class Head final : public juce::AudioPlayHead
    {
    public:
        std::atomic<double> bpm{140.0};
        std::atomic<bool> playing{true};
        std::atomic<bool> hasTempo{true};
        std::atomic<double> ppq{0.0};

        juce::Optional<PositionInfo> getPosition() const override
        {
            PositionInfo info;
            info.setIsPlaying(playing.load());
            if (hasTempo.load())
                info.setBpm(bpm.load());
            info.setPpqPosition(ppq.load());
            info.setTimeSignature(TimeSignature{4, 4});
            return info;
        }
    };

    // The host's audio thread: 512-sample blocks of a 220 Hz tone, at real-time pace (faster, or on the message
    // thread, the Deck would take the blocks for an export).
    class AudioThread
    {
    public:
        AudioThread(juce::AudioProcessor& p, Head& h)
            : processor(p),
              head(h)
        {
            thread = std::thread([this] { run(); });
        }

        ~AudioThread()
        {
            stop.store(true);
            thread.join();
        }

    private:
        void run()
        {
            juce::AudioBuffer<float> buffer(2, kBlock);
            juce::MidiBuffer midi;
            double phase = 0.0;
            const auto start = std::chrono::steady_clock::now();
            const auto blockTime = std::chrono::duration<double>(kBlock / kRate);
            for (std::int64_t n = 0; !stop.load(); ++n)
            {
                for (int i = 0; i < kBlock; ++i)
                {
                    const float v = static_cast<float>(0.25 * std::sin(phase));
                    phase += 2.0 * 3.141592653589793 * 220.0 / kRate;
                    buffer.setSample(0, i, v);
                    buffer.setSample(1, i, v);
                }
                {
                    const juce::ScopedLock lock(processor.getCallbackLock());
                    processor.processBlock(buffer, midi);
                }
                if (head.playing.load())
                    head.ppq.store(head.ppq.load() + kBlock * head.bpm.load() / (60.0 * kRate));
                std::this_thread::sleep_until(start + std::chrono::duration_cast<std::chrono::steady_clock::duration>(blockTime * (n + 1)));
            }
        }

        juce::AudioProcessor& processor;
        Head& head;
        std::atomic<bool> stop{false};
        std::thread thread;
    };

    // One block on the calling thread, stopped, so the processor publishes the host's tempo (or its absence) without
    // counting as a render.
    void processOneBlock(Processor& processor)
    {
        juce::AudioBuffer<float> buffer(2, kBlock);
        buffer.clear();
        juce::MidiBuffer midi;
        const juce::ScopedLock lock(processor.getCallbackLock());
        processor.processBlock(buffer, midi);
    }

    // Closing a window as JUCE's VST3 wrapper does: the processor is told first, then the editor goes.
    struct EditorCloser
    {
        Processor* processor = nullptr;

        void operator()(Editor* editor) const
        {
            if (editor == nullptr)
                return;
            processor->editorBeingDeleted(editor);
            delete editor;
        }
    };

    using EditorPtr = std::unique_ptr<Editor, EditorCloser>;

    struct Deck
    {
        std::unique_ptr<juce::AudioProcessor> owner;
        Processor* processor = nullptr;

        Deck()
        {
            owner.reset(createPluginFilter());
            processor = dynamic_cast<Processor*>(owner.get());
            REQUIRE(processor != nullptr);
        }

        void prepare(juce::AudioPlayHead& head)
        {
            processor->setPlayHead(&head);
            processor->setRateAndBufferSizeDetails(kRate, kBlock);
            processor->prepareToPlay(kRate, kBlock);
        }

        EditorPtr openEditor()
        {
            auto* editor = dynamic_cast<Editor*>(processor->createEditorAndMakeActive());
            REQUIRE(editor != nullptr);
            return EditorPtr(editor, EditorCloser{processor});
        }
    };

    // ---- the states, as the processor would report them ----

    // THRU with FL at `hostBpm`, on the Master, nothing else set: what a new instance shows.
    view::Inputs thruAt(double hostBpm)
    {
        view::Inputs in;
        auto& b = in.status.block;
        in.status.sampleRate = kRate;
        in.status.maxBlock = kBlock;
        in.status.latencySamples = 66;
        b.hostTempoValid = 1;
        b.hostBpm = hostBpm;
        in.status.effectiveBpm = hostBpm;
        b.restLag = 66;
        b.ppqValid = 1;
        b.beatsPerBar = 4.0;
        in.status.placement = static_cast<int>(Placement::Master);
        in.status.trackNameKnown = 1;
        in.status.notificationSeen = 1;
        return in;
    }

    view::Inputs tapeAt(double hostBpm, double resultBpm, EngineState state)
    {
        view::Inputs in = thruAt(hostBpm);
        auto& b = in.status.block;
        in.settings.speedCents = centsOf(resultBpm / hostBpm);
        in.status.speedCents = in.settings.speedCents;
        in.settings.mode = DeckMode::Tape;
        in.status.mode = static_cast<int>(DeckMode::Tape);
        in.status.tapeEffective = 1;
        b.tapeEngaged = 1;
        b.tapeRequested = 1;
        b.ringReady = 1;
        b.playing = state != EngineState::Stopped ? 1 : 0;
        b.engineState = static_cast<int>(state);
        b.corridor = static_cast<std::int64_t>(60.0 * kRate);
        b.requestedRate = resultBpm / hostBpm;
        b.playedRate = b.requestedRate;
        in.settings.key = "A min";
        in.settings.projectName = "beat";
        return in;
    }

    void loopOf(view::Inputs& in, double bars, double hostBpm)
    {
        auto& b = in.status.block;
        b.loopStatus = static_cast<int>(LoopStatus::Confirmed);
        b.loopSource = static_cast<int>(LoopSource::HostPoints);
        b.loopBeats = 4.0 * bars;
        b.loopSamples = 4.0 * bars * 60.0 * kRate / hostBpm;
        b.loopFitsRing = 1;
        b.loopTempoSteady = 1;
    }

    // DESIGN 8.7's own example: TAPE on the Master, the project at 125, the result 140, looping four bars, the print
    // armed.
    view::Inputs tapeLoop()
    {
        view::Inputs in = tapeAt(125.0, 140.0, EngineState::Loop);
        auto& b = in.status.block;
        loopOf(in, 4.0, 125.0);
        b.heardKnown = 1;
        b.heardHasPpq = 1;
        b.heardPpq = 4.0 * (37.2 - 1.0);
        b.ppq = 4.0 * (38.4 - 1.0);
        b.lag = 2.3 * kRate - 66.0;
        b.nextSpliceIn = static_cast<std::int64_t>(19.0 * kRate);
        b.slipReady = 1;
        b.reachMaxRate = 2.0;
        b.reachUnlimited = 1;
        in.settings.printArmed = true;
        in.status.printArmed = 1;
        in.settings.glideMs = 80.0;
        return in;
    }

    // THRU with FL at the new tempo and the original typed: the Inspector's long guide, and the /2 and x2 buttons.
    view::Inputs newTempoThru()
    {
        view::Inputs in = thruAt(140.0);
        in.settings.tempoRef = DeckSettings::TempoRef::New;
        in.settings.originalBpm = 125.0;
        in.settings.key = "A min";
        return in;
    }

    // Reopened from a TAPE save without "reopen in TAPE": THRU with the resume button.
    view::Inputs reopened()
    {
        view::Inputs in = thruAt(125.0);
        in.settings.speedCents = centsOf(140.0 / 125.0);
        in.status.speedCents = in.settings.speedCents;
        in.status.resumePending = 1;
        in.status.resumeCents = in.settings.speedCents;
        in.status.resumeArmed = 1;
        return in;
    }

    // The last export's print left incomplete (8.8): PRINT INCOMPLETE, red and sticky.
    const char* const kIncompleteMessage = "PRINT INCOMPLETE: 0.42 s missing at bar 17";

    void exportIncomplete(view::Inputs& in)
    {
        auto& e = in.exportPrint;
        e = {};
        e.status = PrintService::ExportResult::Status::Incomplete;
        e.file = juce::File(spool::test::deck::platformPath("C:\\Prints\\beat\\beat 2026-12-12 1412 [140-150bpm +119c].wav"));
        e.message = kIncompleteMessage;
        e.frames = static_cast<std::int64_t>(65.6 * kRate);
        e.sampleRate = 48000;
        e.peak = 0.69;
    }

    // The standing export warning (6.8.4): TAPE with a speed, and FL has not yet said that it renders.
    void standingWarning(view::Inputs& in)
    {
        in.status.notificationSeen = 0;
        in.status.standingWarning = 1;
    }

    // Everything up at once (8.8): TAPE with a speed it cannot play, a loop longer than the ring (the guide's longest
    // form), the standing export warning, the automated-speed line, a print left incomplete and the four sticky notes.
    view::Inputs crowdedTape()
    {
        view::Inputs in = tapeAt(140.0, 150.0, EngineState::Starved);
        in.status.block.playedRate = 1.0;
        loopOf(in, 64.0, 140.0);
        in.status.block.loopFitsRing = 0;
        standingWarning(in);
        in.status.speedAutomated = 1;
        in.status.notes = kNoteSpeedNotRendered | kNoteLateRenderDetection | kNoteEffectBacklogCut | kNoteEffectStarved;
        in.status.effectCutSeconds = 0.6;
        in.status.effectStarvedBar = 9.0;
        exportIncomplete(in);
        return in;
    }

    // ---- the window's parts ----

    const Tab kTabs[] = {Tab::Speed, Tab::Live, Tab::Print, Tab::Settings};

    const char* nameOf(Tab tab)
    {
        switch (tab)
        {
        case Tab::Speed: return "speed";
        case Tab::Live: return "live";
        case Tab::Print: return "print";
        case Tab::Settings: return "settings";
        }
        return "?";
    }

    // The component IDs of the controls that live on each tab (docs/design/deck-layout.md). The print's role and its
    // format are the print panel's controls, placed on Settings by the window.
    std::vector<std::string> idsOn(Tab tab)
    {
        switch (tab)
        {
        case Tab::Speed:
            return {"bpm.left", "bpm.right",    "bpm.leftLabel", "bpm.rightLabel", "bpm.hint",  "bpm.tempoNote",
                    "readings", "key",          "step.caption",  "step",           "step.down", "step.up",
                    "fader",    "arm.speed",    "arm.sentence"};
        case Tab::Live:
            return {"corridor", "lookahead",    "lookahead.note", "loop",         "loop.bars",      "reprime",  "hearLive",
                    "return",   "gesture.stop", "gesture.dip",    "gesture.bend", "gesture.return", "live.note"};
        case Tab::Print:
            return {"print"};
        case Tab::Settings:
            return {"tempoRef",  "source.equalsHost", "source.manual", "source.half", "source.twice", "placement.buttons",
                    "placement.text", "glide",        "notation",      "trim",        "tuning.hz",    "tuning.key",
                    "ring",      "restoreTape",       "lookahead.report", "outputPeak", "ranges",     "print.role",
                    "print.format", "latency"};
        }
        return {};
    }

    juce::Component* withId(const std::vector<juce::Component*>& parts, const std::string& id)
    {
        for (auto* part : parts)
            if (part != nullptr && part->getComponentID() == juce::String(id))
                return part;
        return nullptr;
    }

    // A control of a tab, by its ID.
    juce::Component& partOn(Editor& editor, Tab tab, const std::string& id)
    {
        juce::Component* part = withId(editor.controlsOn(tab), id);
        INFO("the part '" << id << "' on " << nameOf(tab));
        REQUIRE(part != nullptr);
        return *part;
    }

    juce::Label& labelOn(Editor& editor, Tab tab, const std::string& id)
    {
        auto* label = dynamic_cast<juce::Label*>(&partOn(editor, tab, id));
        INFO("the label '" << id << "' on " << nameOf(tab));
        REQUIRE(label != nullptr);
        return *label;
    }

    juce::Button& buttonOn(Editor& editor, Tab tab, const std::string& id)
    {
        auto* button = dynamic_cast<juce::Button*>(&partOn(editor, tab, id));
        INFO("the button '" << id << "' on " << nameOf(tab));
        REQUIRE(button != nullptr);
        return *button;
    }

    // One pill of a row of them.
    juce::Button& pillOf(juce::Component& choice, int index)
    {
        auto* pill = dynamic_cast<juce::Button*>(choice.getChildComponent(index));
        REQUIRE(pill != nullptr);
        REQUIRE(pill->onClick != nullptr);
        return *pill;
    }

    // Whether a part is on show in the window: it and everything it sits in, up to the window, are set visible, and it
    // takes room. (A test's window is never put on the desktop, so Component::isShowing() is never true.)
    bool onShow(const Editor& editor, const juce::Component& part)
    {
        if (part.getBounds().isEmpty())
            return false;
        for (const juce::Component* c = &part; c != nullptr; c = c->getParentComponent())
        {
            if (c == &editor)
                return true;
            if (!c->isVisible())
                return false;
        }
        return false;
    }

    // A part's bounds in the window.
    juce::Rectangle<int> inWindow(const Editor& editor, const juce::Component& part)
    {
        return editor.getLocalArea(part.getParentComponent(), part.getBounds());
    }

    std::string describe(const Editor& editor, const juce::Component& part)
    {
        return "'" + part.getComponentID().toStdString() + "' at " + inWindow(editor, part).toString().toStdString();
    }

    // Whether a part lies in the body. A number that reads as text (the Speed tab's left tempo and its readings) has
    // its first digit on the left margin, and its box, which shows only under the mouse, reaches Editor::kNumberHang
    // px into the margin; the tempo's label starts with its box. Those three may start that much before the body, and
    // no further ("tabs: every tab keeps to one left edge and one right edge" has their words on the margin).
    bool inBody(const Editor& editor, const juce::Component& part)
    {
        juce::Rectangle<int> at = inWindow(editor, part);
        const juce::String id = part.getComponentID();
        if (id == "bpm.left" || id == "bpm.leftLabel" || id == "readings")
            at = at.withTrimmedLeft(std::min(Editor::kNumberHang, at.getWidth()));
        return editor.bodyArea().contains(at);
    }

    // A press of the left button on a component, at a place in it.
    juce::MouseEvent pressAt(juce::Component& c, juce::Point<int> at)
    {
        const juce::Time now = juce::Time::getCurrentTime();
        return juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), at.toFloat(),
                                juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier), 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, &c, &c,
                                now, at.toFloat(), now, 1, false);
    }

    // The parts of a tab that are on show, with the top bar's and the footer.
    std::vector<juce::Component*> shownOn(Editor& editor, Tab tab)
    {
        std::vector<juce::Component*> shown;
        for (auto* part : editor.controlsOn(tab))
            if (onShow(editor, *part))
                shown.push_back(part);
        return shown;
    }

    juce::File snapshotFolder()
    {
        const juce::File folder(SPOOL_DECK_SNAPSHOT_DIR);
        folder.createDirectory();
        return folder;
    }

    // The folder the Print tab's last line names in the pictures: a short one that is the same on every machine, so a
    // picture does not carry the path of the build it was made in. The panel shows a folder's whole path (cut in its
    // middle when it is long) and has no shorter form of it, so the line is given a folder to name, not one to use:
    // nothing is written to it, and the prints the pictures show are files in the test's own folders. A picture of
    // what the line says of a real folder (its size, a print a crash left in it) keeps that folder.
    juce::File pictureFolder()
    {
        return juce::File(spool::test::deck::platformPath("C:\\Prints\\beat"));
    }

    // The window drawn offscreen with JUCE's software renderer: <build>/snapshots/tabs-<name>-<scale>.png.
    void snapshot(Editor& editor, const juce::String& name, float scale = 1.0f)
    {
        const juce::Image image = editor.createComponentSnapshot(editor.getLocalBounds(), true, scale, juce::SoftwareImageType{});
        CHECK(image.getWidth() == juce::roundToInt(Editor::kWidth * scale));
        CHECK(image.getHeight() == juce::roundToInt(Editor::kHeight * scale));
        const juce::File file = snapshotFolder().getChildFile("tabs-" + name + "-" + juce::String(juce::roundToInt(scale * 100.0f)) + ".png");
        file.deleteFile();
        {
            juce::FileOutputStream out(file);
            REQUIRE(out.openedOk());
            juce::PNGImageFormat png;
            REQUIRE(png.writeImageToStream(image, out));
        }
        CHECK(file.getSize() > 10000);
    }
}

TEST_CASE("tabs: the window is 720 x 430 and opens on Speed", "[deck][editor][tabs]")
{
    const juce::ScopedJuceInitialiser_GUI juce;
    const OwnSettings settings;
    Deck deck;
    Head head;
    head.playing = false;
    deck.prepare(head);
    auto editor = deck.openEditor();

    CHECK(Editor::kWidth == 720);
    CHECK(Editor::kHeight == 430);
    CHECK(editor->getWidth() == 720);
    CHECK(editor->getHeight() == 430);
    CHECK_FALSE(editor->isResizable());
    CHECK(editor->currentTab() == Tab::Speed);
    CHECK(editor->tabBar().selected() == 0);

    // The body: 28 px margins, from under the 56 px top bar to the footer's top while the footer holds the status row
    // alone.
    editor->showInputs(thruAt(140.0));
    const juce::Rectangle<int> body = editor->bodyArea();
    CHECK(body.getX() == kMargin);
    CHECK(body.getRight() == 720 - kMargin);
    CHECK(body.getY() == kTopBar);
    CHECK(body.getBottom() == 430 - StatusFooter::kNormalHeight);
    CHECK(editor->footer().getBounds() == juce::Rectangle<int>(0, body.getBottom(), 720, StatusFooter::kNormalHeight));
    CHECK(StatusFooter::kStatusRow == 26);

    // The top bar: the four tabs from x 150, 30 px high, 22 px apart, and the mode pills at the right margin.
    TabBar& bar = editor->tabBar();
    CHECK(bar.getX() == 150);
    CHECK(bar.getHeight() == 30);
    CHECK(bar.getY() >= 0);
    CHECK(bar.getBottom() <= kTopBar);
    for (int i = 0; i < 4; ++i)
    {
        INFO("tab " << i << " at " << bar.tabBounds(i).toString().toStdString());
        CHECK_FALSE(bar.tabBounds(i).isEmpty());
        CHECK(bar.getLocalBounds().contains(bar.tabBounds(i)));
        if (i > 0)
            CHECK(bar.tabBounds(i).getX() == bar.tabBounds(i - 1).getRight() + 22);
    }
    CHECK(bar.tabBounds(0).getX() == 0);
    CHECK(bar.tabBounds(4).isEmpty());
    CHECK(bar.tabBounds(-1).isEmpty());
    juce::Component* mode = withId(editor->controlsAlways(), "mode");
    REQUIRE(mode != nullptr);
    CHECK(mode->getWidth() == 150);
    CHECK(mode->getHeight() == 28);
    CHECK(mode->getRight() == 720 - kMargin);
    CHECK(mode->getBottom() <= kTopBar);
    CHECK(bar.getRight() < mode->getX());
    juce::Component* identity = withId(editor->controlsAlways(), "identity");
    REQUIRE(identity != nullptr);
    CHECK(identity->getX() >= kMargin);
    CHECK(identity->getRight() <= bar.getX());
    CHECK(identity->getBottom() <= kTopBar);

    // A press on a tab's name chooses it.
    for (const Tab tab : {Tab::Print, Tab::Settings, Tab::Live, Tab::Speed})
    {
        INFO(nameOf(tab));
        const int index = static_cast<int>(tab);
        bar.mouseDown(pressAt(bar, bar.tabBounds(index).getCentre()));
        CHECK(editor->currentTab() == tab);
        CHECK(bar.selected() == index);
    }
    // Choosing the tab that is already up changes nothing; a number that is no tab is not taken.
    bar.setSelected(7);
    CHECK(bar.selected() == 0);
    editor->selectTab(Tab::Speed);
    CHECK(editor->currentTab() == Tab::Speed);
}

TEST_CASE("tabs: every control has exactly one home", "[deck][editor][tabs]")
{
    const juce::ScopedJuceInitialiser_GUI juce;
    const OwnSettings settings;
    Deck deck;
    Head head;
    head.playing = false;
    deck.prepare(head);
    auto editor = deck.openEditor();

    // FL at the new tempo, so the Source row's /2 and x2 are there too.
    editor->showInputs(newTempoThru());

    std::map<const juce::Component*, int> listed;  // how many tabs list a part
    for (const Tab tab : kTabs)
    {
        editor->selectTab(tab);
        REQUIRE(editor->currentTab() == tab);
        const auto parts = editor->controlsOn(tab);
        for (auto* part : parts)
        {
            REQUIRE(part != nullptr);
            ++listed[part];
        }

        // The tab's own controls: listed, on show, inside the body, and on no other tab.
        for (const std::string& id : idsOn(tab))
        {
            INFO(nameOf(tab) << ": " << id);
            juce::Component* part = withId(parts, id);
            REQUIRE(part != nullptr);
            CHECK(onShow(*editor, *part));
            INFO("at " << inWindow(*editor, *part).toString().toStdString() << " in the body "
                       << editor->bodyArea().toString().toStdString());
            CHECK(inBody(*editor, *part));
            for (const Tab other : kTabs)
                if (other != tab)
                    CHECK(withId(editor->controlsOn(other), id) == nullptr);
            CHECK(withId(editor->controlsAlways(), id) == nullptr);
        }

        // Every part of the tab is inside the body; no part of another tab is on show.
        for (auto* part : parts)
        {
            if (!onShow(*editor, *part))
                continue;
            INFO(nameOf(tab) << ": " << describe(*editor, *part));
            CHECK(inBody(*editor, *part));
        }
        for (const Tab other : kTabs)
        {
            if (other == tab)
                continue;
            for (auto* part : editor->controlsOn(other))
            {
                INFO(nameOf(tab) << " is up; a part of " << nameOf(other) << ": " << describe(*editor, *part));
                CHECK_FALSE(onShow(*editor, *part));
            }
        }

        // The top bar and the footer are there on every tab.
        for (const char* id : {"tabs", "mode", "identity", "footer"})
        {
            INFO(nameOf(tab) << ": " << id);
            juce::Component* part = withId(editor->controlsAlways(), id);
            REQUIRE(part != nullptr);
            CHECK(onShow(*editor, *part));
            CHECK(editor->getLocalBounds().contains(inWindow(*editor, *part)));
        }
    }

    // One home each: no part is on two tabs, or on a tab and in the top bar or the footer; and the window has no part
    // without a home (but the question over it, and the tooltips).
    for (const auto& [part, count] : listed)
    {
        INFO("'" << part->getComponentID().toStdString() << "'");
        CHECK(count == 1);
    }
    const auto always = editor->controlsAlways();
    for (auto* part : always)
        CHECK(listed.count(part) == 0);
    for (auto* child : editor->getChildren())
    {
        if (child == &editor->questionBox() || dynamic_cast<juce::TooltipWindow*>(child) != nullptr)
            continue;
        INFO("a part of the window with the ID '" << child->getComponentID().toStdString() << "' at "
                                                   << child->getBounds().toString().toStdString());
        CHECK((listed.count(child) == 1 || std::find(always.begin(), always.end(), child) != always.end()));
    }

    // The resume button (after reopening a TAPE save) is there only then: on every tab, in the footer's status row
    // at the right margin, with the status beside or under it and never behind it.
    juce::Component* resume = withId(always, "resume");
    REQUIRE(resume != nullptr);
    CHECK_FALSE(onShow(*editor, *resume));
    editor->showInputs(reopened());
    REQUIRE_FALSE(editor->currentView().resume.empty());
    for (const Tab tab : kTabs)
    {
        INFO(nameOf(tab));
        editor->selectTab(tab);
        CHECK(onShow(*editor, *resume));
        const auto at = inWindow(*editor, *resume);
        StatusFooter& footer = editor->footer();
        INFO("resume at " << at.toString().toStdString() << ", the footer at " << footer.getBounds().toString().toStdString());
        CHECK(at.getRight() == 720 - kMargin);
        CHECK(at.getY() >= footer.getY());
        CHECK(at.getBottom() <= footer.getY() + StatusFooter::kTopPad + StatusFooter::kStatusRow);
        CHECK(footer.getBottom() == 430);
        CHECK(footer.detailShowsWhole());
        CHECK_FALSE(inWindow(*editor, footer.detailLabel()).intersects(at));
        CHECK_FALSE(inWindow(*editor, footer.badgeLabel()).intersects(at));
    }

    // With FL at the original tempo the Source row has no /2 and x2.
    editor->showInputs(thruAt(140.0));
    editor->selectTab(Tab::Settings);
    CHECK_FALSE(onShow(*editor, *resume));
    CHECK_FALSE(onShow(*editor, partOn(*editor, Tab::Settings, "source.half")));
    CHECK_FALSE(onShow(*editor, partOn(*editor, Tab::Settings, "source.twice")));
    CHECK(onShow(*editor, partOn(*editor, Tab::Settings, "source.equalsHost")));
    CHECK(onShow(*editor, partOn(*editor, Tab::Settings, "source.manual")));
}

TEST_CASE("tabs: no two controls on a tab overlap", "[deck][editor][tabs]")
{
    const juce::ScopedJuceInitialiser_GUI juce;
    REQUIRE(style::fontsEmbedded());  // the widths come from the faces
    const OwnSettings settings;
    Deck deck;
    Head head;
    head.playing = false;
    deck.prepare(head);
    auto editor = deck.openEditor();

    struct State
    {
        const char* name;
        view::Inputs inputs;
        bool footerAtRest;  // the footer holds its status row alone
    };
    // The longest numbers the BPM row and the readings show.
    view::Inputs wide = tapeAt(999.0, 999.0, EngineState::Locked);
    wide.settings.speedCents = -2400.0;
    wide.status.speedCents = -2400.0;
    for (const State& state : {State{"THRU as a new instance", thruAt(140.0), true}, State{"TAPE LOOP", tapeLoop(), true},
                               State{"THRU at the new tempo", newTempoThru(), false},
                               State{"reopened with the resume button", reopened(), false},
                               State{"the longest numbers", wide, false}})
    {
        editor->showInputs(state.inputs);
        for (const Tab tab : kTabs)
        {
            INFO(state.name << ", " << nameOf(tab));
            editor->selectTab(tab);
            const auto shown = shownOn(*editor, tab);
            REQUIRE_FALSE(shown.empty());
            for (std::size_t i = 0; i < shown.size(); ++i)
            {
                INFO(describe(*editor, *shown[i]));
                CHECK(inBody(*editor, *shown[i]));
                for (std::size_t j = i + 1; j < shown.size(); ++j)
                {
                    INFO("and " << describe(*editor, *shown[j]));
                    CHECK_FALSE(inWindow(*editor, *shown[i]).intersects(inWindow(*editor, *shown[j])));
                }
            }

            // The top bar's parts lie in the top bar, beside each other.
            std::vector<juce::Component*> top;
            for (const char* id : {"tabs", "mode", "identity"})
                top.push_back(withId(editor->controlsAlways(), id));
            for (std::size_t i = 0; i < top.size(); ++i)
            {
                REQUIRE(top[i] != nullptr);
                INFO(describe(*editor, *top[i]));
                CHECK(inWindow(*editor, *top[i]).getBottom() <= kTopBar);
                for (std::size_t j = i + 1; j < top.size(); ++j)
                    CHECK_FALSE(inWindow(*editor, *top[i]).intersects(inWindow(*editor, *top[j])));
            }

            // The footer ends at the window's bottom; with the status row alone it starts where the body ends, so it
            // covers nothing.
            CHECK(editor->footer().getBottom() == 430);
            CHECK(editor->footer().getY() <= editor->bodyArea().getBottom());
            if (state.footerAtRest)
                CHECK(editor->footer().getY() == editor->bodyArea().getBottom());
        }
    }
}

TEST_CASE("tabs: the tab is remembered while the instance lives", "[deck][editor][tabs]")
{
    const juce::ScopedJuceInitialiser_GUI juce;
    const OwnSettings settings;
    Head head;
    head.playing = false;
    Deck deck;
    deck.prepare(head);
    CHECK(deck.processor->editorTab() == 0);
    {
        auto editor = deck.openEditor();
        CHECK(editor->currentTab() == Tab::Speed);
        editor->selectTab(Tab::Live);
        CHECK(editor->currentTab() == Tab::Live);
        CHECK(deck.processor->editorTab() == static_cast<int>(Tab::Live));
    }
    // The window closed and opened again on the same instance: Live, with Live's controls.
    {
        auto editor = deck.openEditor();
        CHECK(editor->currentTab() == Tab::Live);
        CHECK(editor->tabBar().selected() == static_cast<int>(Tab::Live));
        CHECK(onShow(*editor, partOn(*editor, Tab::Live, "corridor")));
        CHECK_FALSE(onShow(*editor, partOn(*editor, Tab::Speed, "fader")));
        editor->selectTab(Tab::Settings);
    }
    CHECK(deck.processor->editorTab() == static_cast<int>(Tab::Settings));

    // The tab is the instance's, not the project's: another instance given this one's saved state opens on Speed.
    juce::MemoryBlock state;
    deck.processor->getStateInformation(state);
    Deck other;
    other.prepare(head);
    other.processor->setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    CHECK(other.processor->editorTab() == 0);
    {
        auto editor = other.openEditor();
        CHECK(editor->currentTab() == Tab::Speed);
        CHECK(onShow(*editor, partOn(*editor, Tab::Speed, "fader")));
    }
    // A number that is no tab opens on Speed.
    other.processor->setEditorTab(99);
    {
        auto editor = other.openEditor();
        CHECK(editor->currentTab() == Tab::Speed);
    }
}

TEST_CASE("footer: the detail sits beside the badge or under it when it is long", "[deck][editor][tabs]")
{
    const juce::ScopedJuceInitialiser_GUI juce;
    REQUIRE(style::fontsEmbedded());
    const common::ui::StyleUse use(style::fontFiles());
    common::ui::StripLookAndFeel lookAndFeel;

    StatusFooter footer;
    footer.setLookAndFeel(&lookAndFeel);
    const auto place = [&footer] { footer.setBounds(0, 0, 720, footer.heightNeeded(720)); };
    juce::Label& badge = footer.badgeLabel();
    juce::Label& detail = footer.detailLabel();
    const int rowTop = StatusFooter::kTopPad;
    const int rowBottom = StatusFooter::kTopPad + StatusFooter::kStatusRow;

    // Nothing to say: the status row alone.
    view::View v;
    footer.setContent(v);
    CHECK(footer.heightNeeded(720) == StatusFooter::kNormalHeight);
    CHECK(footer.detailShowsWhole());

    // The badge in the display face at 16 px, the detail after it in Inter at 13 px, in one row.
    v.badge = "TRUE VARISPEED";
    v.badgeTone = Tone::Accent;
    v.statusDetail = "LOOP 4 bars - audio 2.3 s old (max 7.7 s) - next splice in 0:19";
    footer.setContent(v);
    place();
    CHECK(footer.getHeight() == StatusFooter::kNormalHeight);
    CHECK(badge.getText() == "TRUE VARISPEED");
    CHECK(badge.getFont().getTypefacePtr()->getName().startsWith("Instrument Sans"));
    CHECK(std::abs(badge.getFont().getHeight() - 16.0f) < 0.01f);
    CHECK(detail.getText() == juce::String(v.statusDetail));
    CHECK(detail.getFont().getTypefacePtr()->getName().startsWith("Inter"));
    CHECK(std::abs(detail.getFont().getHeight() - 13.0f) < 0.01f);
    CHECK(badge.getX() == kMargin);
    CHECK(showsWhole(badge));
    CHECK(badge.getY() >= rowTop);
    CHECK(badge.getBottom() <= rowBottom);
    CHECK(detail.getX() >= badge.getRight());
    CHECK(detail.getY() >= rowTop);
    CHECK(detail.getBottom() <= rowBottom);
    CHECK(detail.getRight() <= 720 - kMargin);
    CHECK(footer.detailShowsWhole());
    CHECK(showsWhole(detail));
    CHECK(detail.findColour(juce::Label::textColourId) == common::ui::tokens::steel);

    // A warning's detail is red (8.8).
    v.statusDetailTone = Tone::Warning;
    footer.setContent(v);
    CHECK(detail.findColour(juce::Label::textColourId) == common::ui::tokens::red);
    v.statusDetailTone = Tone::Normal;

    // Room kept at the right for the resume button: the detail no longer fits beside the badge, and goes under it,
    // over the whole width.
    footer.setReservedRight(420);
    place();
    CHECK(footer.getHeight() > StatusFooter::kNormalHeight);
    CHECK(detail.getY() >= rowBottom);
    CHECK(detail.getX() == kMargin);
    CHECK(detail.getRight() == 720 - kMargin);
    CHECK(detail.getBottom() <= footer.getHeight() - StatusFooter::kBottomPad);
    CHECK(footer.detailShowsWhole());
    footer.setReservedRight(0);
    place();
    CHECK(footer.getHeight() == StatusFooter::kNormalHeight);

    // The longest guide (TAPE, a speed-up it cannot play, a loop longer than the ring): under the badge, whole.
    v.badge = "1.00x (STARVED)";
    v.badgeTone = Tone::Warning;
    v.statusDetail = "To hear 150.000 now: the 64-bar loop is longer than the 60 s ring: set the ring to 120 s (used from the "
                     "next stop), or set a lookahead (2.00 s buys 0:28). For the faster file, arm PRINT ON EXPORT or drop FL's "
                     "export on Print.";
    footer.setContent(v);
    place();
    CHECK(detail.getY() >= rowBottom);
    CHECK(detail.getX() == kMargin);
    CHECK(detail.getHeight() % StatusFooter::kTextRow == 0);
    CHECK(detail.getHeight() >= 2 * StatusFooter::kTextRow);
    CHECK(footer.detailShowsWhole());
    CHECK(showsWhole(detail));
    CHECK(footer.getHeight() == rowBottom + detail.getHeight() + StatusFooter::kBottomPad);
    const int withDetail = footer.getHeight();

    // In THRU there is no badge: a guide that fits takes the status row, a longer one starts where the row does.
    v.badge.clear();
    v.statusDetail = "FL is at 140.000. Nothing is processed: the strip is a calculator, and Print lives here.";
    footer.setContent(v);
    place();
    CHECK(footer.getHeight() == StatusFooter::kNormalHeight);
    CHECK(detail.getX() == kMargin);
    CHECK(footer.detailShowsWhole());
    v.statusDetail = "FL is at 140.000, original 125.000. Resample clips are already varispeeded; this plugin passes audio "
                     "through. Sampler one-shot channels: set their pitch to +196 c. For a pitch shifter on the master (an "
                     "approximation): +196.20 c.";
    footer.setContent(v);
    place();
    CHECK(detail.getY() == rowTop);
    CHECK(detail.getX() == kMargin);
    CHECK(detail.getRight() == 720 - kMargin);
    CHECK(footer.detailShowsWhole());
    CHECK(footer.getHeight() == rowTop + detail.getHeight() + StatusFooter::kBottomPad);

    // The warnings and the sticky notes come under the status, and the footer grows by what they take.
    v.badge = "1.00x (STARVED)";
    v.statusDetail = "To hear 150.000 now: the 64-bar loop is longer than the 60 s ring: set the ring to 120 s (used from the "
                     "next stop), or set a lookahead (2.00 s buys 0:28). For the faster file, arm PRINT ON EXPORT or drop FL's "
                     "export on Print.";
    v.warnings = {{common::notifications::kStandingExportWarning, Tone::Warning},
                  {common::notifications::kAutomatedSpeedLine, Tone::Normal}};
    v.notes = {{kNoteSpeedNotRendered, common::notifications::kSpeedNotRenderedNote},
               {kNoteLateRenderDetection, common::notifications::kLateRenderDetectionNote}};
    footer.setContent(v);
    place();
    LinesView& notes = footer.notesView();
    CHECK(notes.placedAreas().size() == 4);
    CHECK(notes.dismissAreas().size() == 2);
    CHECK(notes.showsWhole());
    CHECK(notes.getY() >= detail.getBottom());
    CHECK(notes.getBottom() <= footer.getHeight() - StatusFooter::kBottomPad);
    CHECK(notes.getHeight() == notes.heightNeeded(notes.getWidth()));
    CHECK(footer.getHeight() > withDetail + notes.getHeight());
    CHECK(footer.getHeight() <= withDetail + notes.getHeight() + 4);
    for (const auto& area : notes.placedAreas())
    {
        INFO("placed at " << area.toString().toStdString());
        CHECK(notes.getLocalBounds().contains(area));
        // The text starts at the window's margin and ends at it.
        CHECK(notes.getX() + area.getX() == kMargin);
        CHECK(notes.getX() + area.getRight() <= 720 - kMargin);
    }
    for (const auto& area : notes.dismissAreas())
    {
        INFO("dismiss at " << area.toString().toStdString());
        CHECK(notes.getLocalBounds().contains(area));
        CHECK(notes.getX() + area.getRight() <= 720 - kMargin);
    }
    // A long warning or note takes two rows, a short one one.
    const auto placed = notes.placedAreas();
    CHECK(placed[0].getHeight() == 2 * LinesView::kRowHeight);
    CHECK(placed[2].getHeight() == LinesView::kRowHeight);
    CHECK(placed[3].getHeight() == 2 * LinesView::kRowHeight);

    // A note's button dismisses that note.
    std::vector<std::uint32_t> dismissed;
    footer.onDismiss = [&dismissed](std::uint32_t bit) { dismissed.push_back(bit); };
    std::vector<juce::Button*> buttons;
    for (auto* child : notes.getChildren())
        if (auto* button = dynamic_cast<juce::Button*>(child); button != nullptr && button->isVisible())
            buttons.push_back(button);
    REQUIRE(buttons.size() == 2);
    buttons[1]->onClick();
    buttons[0]->onClick();
    CHECK(dismissed == std::vector<std::uint32_t>{kNoteLateRenderDetection, kNoteSpeedNotRendered});

    // A hint for a tab that has no hint line: between the status and the notes, in its tone.
    const int withoutHint = footer.getHeight();
    footer.setHint("not a ring size in seconds: abc", Tone::Warning);
    place();
    juce::Label& hint = footer.hintLabel();
    CHECK(hint.getText() == "not a ring size in seconds: abc");
    CHECK(hint.findColour(juce::Label::textColourId) == common::ui::tokens::red);
    CHECK(showsWhole(hint));
    CHECK(hint.getX() == kMargin);
    CHECK(hint.getY() >= detail.getBottom());
    CHECK(hint.getBottom() <= notes.getY());
    CHECK(footer.getHeight() > withoutHint);
    footer.setHint({}, Tone::Hint);
    place();
    CHECK(footer.getHeight() == withoutHint);

    // The footer covers what is under it: an opaque ground, a hairline at its top.
    CHECK(footer.isOpaque());
    const juce::Image image = footer.createComponentSnapshot(footer.getLocalBounds(), true, 1.0f, juce::SoftwareImageType{});
    for (const int x : {0, 1, 360, 719})
        for (const int y : {0, 3, footer.getHeight() / 2, footer.getHeight() - 1})
        {
            INFO("pixel " << x << ", " << y);
            CHECK(image.getPixelAt(x, y).getAlpha() == 255);
        }
    // The hairline is the top row between the margins, lighter than the ground under it.
    const auto lightness = [&image](int x, int y) { return static_cast<int>(image.getPixelAt(x, y).getGreen()); };
    CHECK(lightness(360, 0) > lightness(360, 3) + 20);
    CHECK(lightness(kMargin + 1, 0) > lightness(kMargin + 1, 3) + 20);
    CHECK(lightness(720 - kMargin - 2, 0) > lightness(720 - kMargin - 2, 3) + 20);
    CHECK(std::abs(lightness(4, 0) - lightness(4, 3)) <= 2);
    CHECK(std::abs(lightness(716, 0) - lightness(716, 3)) <= 2);

    footer.setLookAndFeel(nullptr);
}

TEST_CASE("footer: the state's own words stand beside the badge over the guidance", "[deck][editor][tabs]")
{
    // 8.8: LOOP NOT REPEATING must be impossible to miss. While the guidance has the detail, what the state says after
    // its badge stands beside the badge, in the row the long guidance leaves empty: the footer is no taller for it.
    const juce::ScopedJuceInitialiser_GUI juce;
    REQUIRE(style::fontsEmbedded());
    const OwnSettings settings;
    Deck deck;
    Head head;
    head.playing = false;
    deck.prepare(head);
    auto editor = deck.openEditor();
    StatusFooter& footer = editor->footer();
    juce::Label& badge = footer.badgeLabel();
    juce::Label& aside = footer.asideLabel();
    juce::Label& detail = footer.detailLabel();

    view::Inputs notRepeating = tapeAt(140.0, 150.0, EngineState::Starved);
    loopOf(notRepeating, 4.0, 140.0);
    notRepeating.status.block.notRepeating = 1;
    notRepeating.status.block.playedRate = 1.0;
    view::Inputs longLoop = tapeAt(125.0, 140.0, EngineState::Starved);
    loopOf(longLoop, 32.0, 125.0);
    longLoop.status.block.loopFitsRing = 0;
    longLoop.status.block.playedRate = 1.0;
    view::Inputs clamped = tapeAt(140.0, 150.0, EngineState::Stopped);
    clamped.status.block.speedClamped = 1;
    view::Inputs nothingBanked = tapeAt(125.0, 140.0, EngineState::Starved);
    nothingBanked.status.block.playedRate = 1.0;

    struct Case
    {
        const view::Inputs* in;
        const char* said;
        bool red;
    };
    for (const Case& c : {Case{&notRepeating, "LOOP NOT REPEATING", true}, Case{&longLoop, "loop longer than the ring", true},
                          Case{&nothingBanked, "nothing banked", true}, Case{&clamped, "CLAMPED at 2.00x", false}})
        for (const Tab tab : kTabs)
        {
            INFO(c.said << " on " << nameOf(tab));
            editor->selectTab(tab);
            editor->showInputs(*c.in);
            const view::View v = editor->currentView();
            REQUIRE(v.statusAside == c.said);
            REQUIRE(v.statusDetail == v.guide);
            INFO("the badge at " << badge.getBounds().toString().toStdString() << ", the aside at "
                                 << aside.getBounds().toString().toStdString() << ", the detail at "
                                 << detail.getBounds().toString().toStdString());

            // Beside the badge, in its row, whole, inside the margins; red when the state is a warning.
            CHECK(aside.isVisible());
            CHECK(aside.getText() == juce::String(c.said));
            CHECK(showsWhole(aside));
            CHECK(aside.getX() >= badge.getRight() + 8);
            CHECK(aside.getY() == badge.getY());
            CHECK(aside.getHeight() == StatusFooter::kStatusRow);
            CHECK(aside.getRight() <= 720 - kMargin);
            CHECK(std::abs(aside.getFont().getHeight() - 13.0f) < 0.01f);
            CHECK((aside.findColour(juce::Label::textColourId) == common::ui::tokens::red) == c.red);

            // The guidance under them, whole, and the footer as tall as the badge row and the guidance need.
            CHECK(detail.getText() == juce::String(v.guide));
            CHECK(detail.getY() >= badge.getBottom());
            CHECK(footer.detailShowsWhole());
            CHECK(detail.getHeight() % StatusFooter::kTextRow == 0);
            CHECK(footer.getHeight()
                  == StatusFooter::kTopPad + StatusFooter::kStatusRow + detail.getHeight() + StatusFooter::kBottomPad);
            CHECK(footer.getBottom() == 430);
        }

    // A short guidance that would fit beside the badge still goes under it when the state has words of its own.
    {
        common::ui::StripLookAndFeel lookAndFeel;
        StatusFooter alone;
        alone.setLookAndFeel(&lookAndFeel);
        view::View v;
        v.badge = "1.00x (STARVED)";
        v.statusAside = "LOOP NOT REPEATING";
        v.statusAsideTone = Tone::Warning;
        v.statusDetail = "Loop a section.";
        alone.setContent(v);
        alone.setBounds(0, 0, 720, alone.heightNeeded(720));
        CHECK(alone.getHeight() == StatusFooter::kNormalHeight + StatusFooter::kTextRow);
        CHECK(alone.asideLabel().getY() == alone.badgeLabel().getY());
        CHECK(alone.asideLabel().getX() > alone.badgeLabel().getRight());
        CHECK(alone.detailLabel().getY() >= alone.badgeLabel().getBottom());
        CHECK_FALSE(alone.asideLabel().getBounds().intersects(alone.detailLabel().getBounds()));
        CHECK(alone.detailShowsWhole());
        // Without the words the same guidance is beside the badge, as before.
        v.statusAside.clear();
        alone.setContent(v);
        alone.setBounds(0, 0, 720, alone.heightNeeded(720));
        CHECK(alone.getHeight() == StatusFooter::kNormalHeight);
        CHECK(alone.asideLabel().getText().isEmpty());
        CHECK(alone.asideLabel().getWidth() == 0);
        CHECK(alone.detailLabel().getY() == alone.badgeLabel().getY());
        alone.setLookAndFeel(nullptr);
    }

    // Where the state is the detail there is no aside: the row is the badge and the state, as before.
    editor->selectTab(Tab::Live);
    editor->showInputs(tapeLoop());
    CHECK(aside.getText().isEmpty());
    CHECK(aside.getWidth() == 0);
    CHECK(detail.getY() == badge.getY());
    CHECK(footer.getHeight() == StatusFooter::kNormalHeight);
    editor->showInputs(thruAt(140.0));
    CHECK(aside.getText().isEmpty());
    CHECK(aside.getWidth() == 0);
}

TEST_CASE("footer: every warning and note shows whole on every tab", "[deck][editor][tabs]")
{
    // 8.8: the standing export warning and the sticky notes "must be impossible to miss". Everything at once: the
    // longest guide as the status detail, the three warning lines (the standing export warning, the automated-speed
    // line, PRINT INCOMPLETE) and the four notes. The footer grows over the tab; it is never the other way round.
    const juce::ScopedJuceInitialiser_GUI juce;
    REQUIRE(style::fontsEmbedded());
    const OwnSettings settings;
    Deck deck;
    Head head;
    head.playing = false;
    deck.prepare(head);
    auto editor = deck.openEditor();
    editor->printPanel().setFolderForDisplay(pictureFolder());

    const view::Inputs in = crowdedTape();
    const view::View v = view::makeView(in);
    REQUIRE(v.warnings.size() == 3);
    REQUIRE(v.warnings[0].text == common::notifications::kStandingExportWarning);
    REQUIRE(v.warnings[1].text == common::notifications::kAutomatedSpeedLine);
    REQUIRE(v.warnings[2].text == kIncompleteMessage);
    REQUIRE(v.notes.size() == 4);
    REQUIRE(v.statusDetail == v.guide);
    REQUIRE(v.guide.size() > 200);

    for (const Tab tab : kTabs)
    {
        INFO(nameOf(tab));
        editor->selectTab(tab);
        editor->showInputs(in);
        StatusFooter& footer = editor->footer();
        LinesView& notes = editor->linesView();
        CHECK(&notes == &footer.notesView());
        INFO("the footer at " << footer.getBounds().toString().toStdString() << ", its notes at "
                              << notes.getBounds().toString().toStdString());

        // The status: the badge and the whole guide.
        CHECK(footer.badgeLabel().getText() == juce::String(v.badge));
        CHECK(footer.detailLabel().getText() == juce::String(v.statusDetail));
        CHECK(footer.detailShowsWhole());
        CHECK(&editor->stateLabel() == &footer.detailLabel());

        // The three warning lines and the four notes, each whole, each note with its button, all inside the window.
        const auto placed = notes.placedAreas();
        const auto buttons = notes.dismissAreas();
        CHECK(placed.size() == 7);
        CHECK(buttons.size() == 4);
        CHECK(notes.showsWhole());
        const auto window = editor->getLocalBounds();
        for (const auto& area : placed)
        {
            INFO("placed at " << area.toString().toStdString());
            CHECK(notes.getLocalBounds().contains(area));
            CHECK(window.contains(editor->getLocalArea(&notes, area)));
        }
        for (const auto& area : buttons)
        {
            INFO("dismiss at " << area.toString().toStdString());
            CHECK(notes.getLocalBounds().contains(area));
            CHECK(window.contains(editor->getLocalArea(&notes, area)));
        }
        for (std::size_t i = 0; i < placed.size(); ++i)
            for (std::size_t j = i + 1; j < placed.size(); ++j)
                CHECK_FALSE(placed[i].intersects(placed[j]));

        // The footer: from under the top bar at the highest, to the window's bottom, over the whole width, opaque,
        // and in front of every control of the tab.
        CHECK(footer.getBottom() == 430);
        CHECK(footer.getX() == 0);
        CHECK(footer.getWidth() == 720);
        CHECK(footer.getY() >= kTopBar);
        CHECK(footer.getHeight() == footer.heightNeeded(720));
        CHECK(footer.isOpaque());
        const int footerIndex = editor->getIndexOfChildComponent(&footer);
        for (auto* part : editor->controlsOn(tab))
        {
            INFO(describe(*editor, *part));
            CHECK(editor->getIndexOfChildComponent(part) < footerIndex);
        }
        // The tab under it stays where it is: its controls do not move when the footer grows.
        std::vector<juce::Rectangle<int>> crowdedBounds;
        for (auto* part : editor->controlsOn(tab))
            crowdedBounds.push_back(part->getBounds());
        const int crowdedTop = footer.getY();
        view::Inputs calm = in;
        calm.status.standingWarning = 0;
        calm.status.speedAutomated = 0;
        calm.status.notes = 0;
        calm.exportPrint = {};
        editor->showInputs(calm);
        CHECK(footer.getY() > crowdedTop);
        CHECK(footer.getBottom() == 430);
        const auto parts = editor->controlsOn(tab);
        REQUIRE(parts.size() == crowdedBounds.size());
        for (std::size_t i = 0; i < parts.size(); ++i)
        {
            INFO(describe(*editor, *parts[i]));
            CHECK(parts[i]->getBounds() == crowdedBounds[i]);
        }
        CHECK(notes.placedAreas().empty());
        CHECK(notes.dismissAreas().empty());

        editor->showInputs(in);
        snapshot(*editor, juce::String("03-everything-at-once-") + nameOf(tab));
        snapshot(*editor, juce::String("03-everything-at-once-") + nameOf(tab), 1.5f);
    }
}

TEST_CASE("footer: a note's button dismisses it in the processor", "[deck][editor][tabs]")
{
    const juce::ScopedJuceInitialiser_GUI juce;
    const OwnSettings settings;
    for (const Tab tab : kTabs)
    {
        INFO(nameOf(tab));
        Deck deck;
        Head head;
        head.playing = false;
        deck.prepare(head);
        Processor& p = *deck.processor;

        // A note the processor really holds (6.8.4): FL renders with the Deck in the MASTER role (blocks on this
        // thread with the transport running are a render), and the speed moves in the middle of it, so "Speed
        // automation was not rendered" is raised.
        p.setSpeedCents(centsOf(150.0 / 140.0));
        head.playing = true;
        for (int block = 0; block < 300; ++block)
        {
            if (block == 150)
                p.setSpeedCents(300.0);
            processOneBlock(p);
            head.ppq.store(head.ppq.load() + kBlock * head.bpm.load() / (60.0 * kRate));
        }
        head.playing = false;
        processOneBlock(p);
        REQUIRE(waitFor([&p] { return (p.status().notes & kNoteSpeedNotRendered) != 0; }, 5000));

        // The window shows it in the footer on this tab, with its button, inside the window.
        auto editor = deck.openEditor();
        editor->selectTab(tab);
        editor->refresh();
        REQUIRE(editor->currentView().notes.size() == 1);
        StatusFooter& footer = editor->footer();
        LinesView& notes = footer.notesView();
        const auto visibleButtons = [&notes] {
            std::vector<juce::Button*> buttons;
            for (auto* child : notes.getChildren())
                if (auto* button = dynamic_cast<juce::Button*>(child); button != nullptr && button->isVisible())
                    buttons.push_back(button);
            return buttons;
        };
        const auto buttons = visibleButtons();
        REQUIRE(buttons.size() == 1);
        CHECK(onShow(*editor, *buttons[0]));
        CHECK(editor->getLocalBounds().contains(editor->getLocalArea(&notes, buttons[0]->getBounds())));
        CHECK(editor->currentView().notes[0].bit == kNoteSpeedNotRendered);
        CHECK(editor->currentView().notes[0].text == common::notifications::kSpeedNotRenderedNote);
        REQUIRE(notes.placedAreas().size() == 1);
        CHECK(notes.showsWhole());
        const int withNote = footer.getHeight();
        CHECK(withNote > StatusFooter::kNormalHeight);

        // The button, pressed: the processor lets the note go, the window reads the processor again, and the footer
        // gives the room back. The tab stays.
        REQUIRE(buttons[0]->onClick != nullptr);
        buttons[0]->onClick();
        CHECK(p.status().notes == 0u);
        CHECK(editor->currentView().notes.empty());
        CHECK(visibleButtons().empty());
        CHECK(notes.dismissAreas().empty());
        CHECK(footer.getHeight() < withNote);
        CHECK(footer.getBottom() == 430);
        CHECK(editor->currentTab() == tab);
    }
}

TEST_CASE("footer: PRINT INCOMPLETE shows on every tab", "[deck][editor][tabs]")
{
    // 8.8 has PRINT INCOMPLETE "red and sticky in the window". On one page the export's tile was always in view; in
    // the tabs it is on Print, so the footer says the print's first line with the warnings, on every tab, until the
    // next export.
    using ExportStatus = PrintService::ExportResult::Status;
    const juce::ScopedJuceInitialiser_GUI juce;
    REQUIRE(style::fontsEmbedded());
    const OwnSettings settings;
    Deck deck;
    Head head;
    head.playing = false;
    deck.prepare(head);
    auto editor = deck.openEditor();
    editor->printPanel().setFolderForDisplay(pictureFolder());

    const view::Inputs calm = tapeLoop();
    view::Inputs in = calm;
    exportIncomplete(in);
    const view::View v = view::makeView(in);
    const view::View before = view::makeView(calm);
    REQUIRE(v.exportPrint.size() >= 2);
    REQUIRE(v.exportPrint[0].text == kIncompleteMessage);
    REQUIRE(v.exportPrint[0].tone == Tone::Warning);

    // The view-model lists it with the warnings. The lines and the notes are what they were without it.
    REQUIRE(v.warnings.size() == 1);
    CHECK(v.warnings[0].text == kIncompleteMessage);
    CHECK(v.warnings[0].tone == Tone::Warning);
    CHECK(before.warnings.empty());
    REQUIRE(v.lines.size() == before.lines.size());
    for (std::size_t i = 0; i < v.lines.size(); ++i)
    {
        CHECK(v.lines[i].text == before.lines[i].text);
        CHECK(v.lines[i].tone == before.lines[i].tone);
    }
    CHECK(v.notes.empty());
    CHECK(v.guide == before.guide);
    CHECK(v.statusDetail == before.statusDetail);

    // A print that failed is a warning too; one that is done, skipped or still being captured is not.
    {
        view::Inputs failed = calm;
        failed.exportPrint.status = ExportStatus::Failed;
        failed.exportPrint.message = "the disk is full";
        const view::View f = view::makeView(failed);
        REQUIRE(f.warnings.size() == 1);
        CHECK(f.warnings[0].text == "export print failed: the disk is full");
        CHECK(f.warnings[0].tone == Tone::Warning);
        for (const ExportStatus status : {ExportStatus::Done, ExportStatus::Skipped, ExportStatus::Capturing, ExportStatus::None})
        {
            view::Inputs fine = in;
            fine.exportPrint.status = status;
            INFO("export status " << static_cast<int>(status));
            CHECK(view::makeView(fine).warnings.empty());
        }
    }
    // With the lines' own warnings it comes after them.
    {
        view::Inputs all = in;
        standingWarning(all);
        all.status.speedAutomated = 1;
        const view::View a = view::makeView(all);
        REQUIRE(a.warnings.size() == 3);
        CHECK(a.warnings[0].text == common::notifications::kStandingExportWarning);
        CHECK(a.warnings[1].text == common::notifications::kAutomatedSpeedLine);
        CHECK(a.warnings[2].text == kIncompleteMessage);
    }

    for (const Tab tab : kTabs)
    {
        INFO(nameOf(tab));
        editor->selectTab(tab);
        editor->showInputs(calm);
        StatusFooter& footer = editor->footer();
        LinesView& notes = editor->linesView();
        CHECK(notes.placedAreas().empty());
        const int atRest = footer.getY();
        CHECK(atRest == editor->bodyArea().getBottom());

        // The line is in the footer: whole, in the warning colour, inside the window, with no button (it goes with
        // the next export).
        editor->showInputs(in);
        const auto placed = notes.placedAreas();
        REQUIRE(placed.size() == 1);
        REQUIRE(editor->currentView().warnings.size() == 1);
        CHECK(editor->currentView().warnings[0].text == kIncompleteMessage);
        CHECK(notes.showsWhole());
        CHECK(notes.dismissAreas().empty());
        CHECK(onShow(*editor, notes));
        const auto lineInWindow = editor->getLocalArea(&notes, placed[0]);
        INFO("the line at " << lineInWindow.toString().toStdString() << ", the footer at " << footer.getBounds().toString().toStdString());
        CHECK(editor->getLocalBounds().contains(lineInWindow));
        CHECK(footer.getBounds().contains(lineInWindow));
        CHECK(lineInWindow.getX() == kMargin);
        CHECK(footer.getY() < atRest);
        CHECK(footer.getBottom() == 430);
        CHECK(footer.getHeight() == footer.heightNeeded(720));
        // The status row above it is what it was.
        CHECK(footer.badgeLabel().getText() == juce::String(before.badge));
        CHECK(footer.detailLabel().getText() == juce::String(before.statusDetail));
        CHECK(footer.detailShowsWhole());

        // As drawn: red type in the line's area, and none in the footer without the line.
        const auto redPixels = [&](juce::Rectangle<int> area) {
            const juce::Image image = editor->createComponentSnapshot(area, true, 1.0f, juce::SoftwareImageType{});
            int count = 0;
            for (int y = 0; y < image.getHeight(); ++y)
                for (int x = 0; x < image.getWidth(); ++x)
                {
                    const juce::Colour c = image.getPixelAt(x, y);
                    if (c.getRed() > 150 && c.getRed() - c.getGreen() > 60)
                        ++count;
                }
            return count;
        };
        CHECK(redPixels(lineInWindow) > 40);
        snapshot(*editor, juce::String("15-print-incomplete-") + nameOf(tab));
        snapshot(*editor, juce::String("15-print-incomplete-") + nameOf(tab), 1.5f);
        editor->showInputs(calm);
        CHECK(redPixels(footer.getBounds()) == 0);
    }

    // On Print the export's tile says it too, in red, as before.
    editor->selectTab(Tab::Print);
    editor->showInputs(in);
    CHECK(editor->printPanel().exportTileText().startsWith(kIncompleteMessage));
    juce::Component* list = editor->printPanel().tilesView().getViewedComponent();
    REQUIRE(list != nullptr);
    juce::Component* tile = list->findChildWithID("tile.export");
    REQUIRE(tile != nullptr);
    auto* name = dynamic_cast<juce::Label*>(tile->findChildWithID("name"));
    REQUIRE(name != nullptr);
    CHECK(name->getText() == kIncompleteMessage);
    CHECK(name->findColour(juce::Label::textColourId) == common::ui::tokens::red);
}

TEST_CASE("footer: a hint after an edit shows on a tab that has no hint line", "[deck][editor][tabs]")
{
    const juce::ScopedJuceInitialiser_GUI juce;
    REQUIRE(style::fontsEmbedded());
    const OwnSettings settings;
    Deck deck;
    Head head;
    head.playing = false;
    deck.prepare(head);
    auto editor = deck.openEditor();
    processOneBlock(*deck.processor);
    editor->refresh();
    REQUIRE(editor->footer().getY() == editor->bodyArea().getBottom());

    // A ring size that is no number, typed on Settings: the problem is said there, in the footer, in red.
    editor->selectTab(Tab::Settings);
    auto* ring = dynamic_cast<ValueField*>(&partOn(*editor, Tab::Settings, "ring"));
    REQUIRE(ring != nullptr);
    typeInto(*ring, "abc");
    const juce::String problem = "not a ring size in seconds: abc";
    REQUIRE(editor->hintText() == problem);
    juce::Label& inFooter = editor->footer().hintLabel();
    CHECK(inFooter.getText() == problem);
    CHECK(inFooter.findColour(juce::Label::textColourId) == common::ui::tokens::red);
    CHECK(onShow(*editor, inFooter));
    CHECK(showsWhole(inFooter));
    CHECK(editor->getLocalBounds().contains(inWindow(*editor, inFooter)));
    CHECK(editor->footer().getY() < editor->bodyArea().getBottom());
    CHECK(editor->footer().getBottom() == 430);

    // On the other tabs without a hint line too; on Speed the hint has its own place and the footer does not say it
    // twice.
    for (const Tab tab : {Tab::Live, Tab::Print})
    {
        editor->selectTab(tab);
        CHECK(inFooter.getText() == problem);
        CHECK(onShow(*editor, inFooter));
    }
    editor->selectTab(Tab::Speed);
    CHECK(inFooter.getText().isEmpty());
    CHECK(editor->footer().getY() == editor->bodyArea().getBottom());
    CHECK(editor->hintLabel().getText() == problem);
    CHECK(onShow(*editor, editor->hintLabel()));
    CHECK(showsWhole(editor->hintLabel()));

    // A good value: the hint that follows it, in the hint's own colour.
    editor->selectTab(Tab::Settings);
    typeInto(*ring, "120");
    CHECK(deck.processor->settings().ringSec == 120.0);
    CHECK(inFooter.getText() == "the 120 s ring is used from the next stop");
    CHECK(inFooter.findColour(juce::Label::textColourId) == common::ui::tokens::silver);
    CHECK(showsWhole(inFooter));
}

TEST_CASE("speed tab: the hint and the tempo note show whole", "[deck][editor][tabs]")
{
    // 6.2's hint after a tempo step in TAPE and 8.8's "the host sends no tempo", at once: the manual tempo is typed
    // while TAPE has a speed. Then FL at the new tempo with no host tempo: ORIGINAL and HOST over the numbers.
    const juce::ScopedJuceInitialiser_GUI juce;
    REQUIRE(style::fontsEmbedded());
    const OwnSettings settings;
    Deck deck;
    Head head;
    head.playing = false;  // stopped: the blocks this test makes on the message thread are no render
    deck.prepare(head);
    auto editor = deck.openEditor();
    REQUIRE(editor->currentTab() == Tab::Speed);
    const auto in = [&] { return editor->inputs(); };

    // TAPE with a speed: RESULT 140 at the manual 120, SOURCE on "= host".
    editor->pressMode(DeckMode::Tape);
    editor->applyEdit(view::typeResult(in(), "140"));

    // Where the hint goes with a host tempo.
    processOneBlock(*deck.processor);
    REQUIRE(deck.processor->status().block.hostTempoValid == 1);
    editor->refresh();
    CHECK(editor->currentView().tempoNote.empty());
    juce::Label& hint = editor->hintLabel();
    juce::Label& note = editor->tempoNoteLabel();
    CHECK(&hint == &labelOn(*editor, Tab::Speed, "bpm.hint"));
    CHECK(&note == &labelOn(*editor, Tab::Speed, "bpm.tempoNote"));
    const juce::Rectangle<int> hintWithTempo = hint.getBounds();
    const juce::Rectangle<int> noteWithTempo = note.getBounds();

    // The host stops sending a tempo: HOST 120.000 MANUAL, and the note.
    head.hasTempo = false;
    processOneBlock(*deck.processor);
    REQUIRE(deck.processor->status().block.hostTempoValid == 0);
    editor->refresh();
    REQUIRE(editor->currentView().tempoNote == "the host sends no tempo");
    REQUIRE(editor->currentView().leftTag == "MANUAL");

    // The manual tempo typed as 128: a tempo step while TAPE has a speed.
    editor->applyEdit(view::typeLeft(in(), "128"));
    const juce::String held = units::formatCents(deck.processor->settings().speedCents);
    const juce::String text = "RESULT follows FL's tempo; speed held at " + held
                              + " c. Changing FL's tempo and the Deck's speed at the same time applies both";
    REQUIRE(editor->hintText() == text);

    const auto checkBoth = [&] {
        INFO("the hint at " << hint.getBounds().toString().toStdString() << ", the note at "
                            << note.getBounds().toString().toStdString());
        // Both whole, in the places they always have, the note over the hint, inside the body.
        CHECK(onShow(*editor, hint));
        CHECK(showsWhole(hint));
        CHECK(hint.getBounds() == hintWithTempo);
        CHECK(onShow(*editor, note));
        CHECK(showsWhole(note));
        CHECK(note.getBounds() == noteWithTempo);
        CHECK(note.getBottom() <= hint.getY());
        CHECK(note.getX() == hint.getX());
        CHECK(editor->bodyArea().contains(hint.getBounds()));
        CHECK(editor->bodyArea().contains(note.getBounds()));
        // Nothing else that shows is under either, the footer included.
        for (auto* child : editor->getChildren())
        {
            if (child == &hint || child == &note || !child->isVisible())
                continue;
            INFO("beside '" << child->getComponentID().toStdString() << "' at " << child->getBounds().toString().toStdString());
            CHECK_FALSE(child->getBounds().intersects(hint.getBounds()));
            CHECK_FALSE(child->getBounds().intersects(note.getBounds()));
        }
    };
    checkBoth();

    // The labels over the numbers, each whole, with its tag after it (a tag that only repeats its label is left out).
    const auto checkLabels = [&] {
        const view::View& v = editor->currentView();
        juce::Label& left = labelOn(*editor, Tab::Speed, "bpm.leftLabel");
        juce::Label& right = labelOn(*editor, Tab::Speed, "bpm.rightLabel");
        juce::Label& leftTag = labelOn(*editor, Tab::Speed, "bpm.leftTag");
        juce::Label& rightTag = labelOn(*editor, Tab::Speed, "bpm.rightTag");
        juce::Component& leftNumber = partOn(*editor, Tab::Speed, "bpm.left");
        juce::Component& rightNumber = partOn(*editor, Tab::Speed, "bpm.right");
        INFO("labels '" << left.getText().toStdString() << "' at " << left.getBounds().toString().toStdString() << " and '"
                        << right.getText().toStdString() << "' at " << right.getBounds().toString().toStdString()
                        << "; tags '" << leftTag.getText().toStdString() << "' at " << leftTag.getBounds().toString().toStdString()
                        << " and '" << rightTag.getText().toStdString() << "' at " << rightTag.getBounds().toString().toStdString()
                        << "; numbers at " << leftNumber.getBounds().toString().toStdString() << " and "
                        << rightNumber.getBounds().toString().toStdString());
        CHECK(left.getText() == juce::String(v.leftLabel));
        CHECK(right.getText() == juce::String(v.rightLabel));
        CHECK(leftTag.getText() == juce::String(v.leftTag == v.leftLabel ? std::string() : v.leftTag));
        CHECK(rightTag.getText() == juce::String(v.rightTag == v.rightLabel ? std::string() : v.rightTag));
        CHECK(showsWhole(left));
        CHECK(showsWhole(right));
        // Each label starts where its number does, above it; the tag follows its label in the same row.
        CHECK(left.getX() == leftNumber.getX());
        CHECK(right.getX() == rightNumber.getX());
        CHECK(left.getBottom() <= leftNumber.getY());
        CHECK(right.getBottom() <= rightNumber.getY());
        CHECK(left.getHeight() == 14);
        CHECK(right.getY() == left.getY());
        if (leftTag.getText().isNotEmpty())
        {
            CHECK(showsWhole(leftTag));
            CHECK(leftTag.getX() >= left.getRight());
            CHECK(leftTag.getRight() <= right.getX());
            CHECK(leftTag.getY() == left.getY());
        }
        else
        {
            CHECK(left.getRight() <= right.getX());
        }
        if (rightTag.getText().isNotEmpty())
        {
            CHECK(showsWhole(rightTag));
            CHECK(rightTag.getX() >= right.getRight());
            CHECK(rightTag.getRight() <= hint.getX());
            CHECK(rightTag.getY() == right.getY());
        }
        // The numbers show whole in their boxes, the left one small, the right one in the display face at 60 px.
        for (auto* number : {&leftNumber, &rightNumber})
        {
            const juce::Label& box = boxOf(*number);
            if (box.getText().isEmpty())
                continue;
            const float width = juce::GlyphArrangement::getStringWidth(box.getFont(), box.getText());
            CHECK(width <= static_cast<float>(box.getBorderSize().subtractedFrom(box.getLocalBounds()).getWidth()));
        }
        CHECK(std::abs(boxOf(leftNumber).getFont().getHeight() - 18.0f) < 0.01f);
        CHECK(std::abs(boxOf(rightNumber).getFont().getHeight() - 60.0f) < 0.01f);
        CHECK(boxOf(rightNumber).getFont().getTypefacePtr()->getName().startsWith("Instrument Sans"));
    };
    REQUIRE(editor->currentView().leftLabel == "HOST");
    REQUIRE(editor->currentView().rightLabel == "RESULT");
    checkLabels();
    snapshot(*editor, "04-no-host-tempo-step-hint-speed");
    snapshot(*editor, "04-no-host-tempo-step-hint-speed", 1.5f);

    // Shorter numbers (the manual tempo typed as 64, another step): the note and the hint keep their places, though
    // the large number and "BPM" after it end further left.
    const int bpmEnds = partOn(*editor, Tab::Speed, "bpm.right").getRight();
    editor->applyEdit(view::typeLeft(in(), "64"));
    REQUIRE(textOf(&partOn(*editor, Tab::Speed, "bpm.left")) == "64.000");
    REQUIRE(editor->hintText() == text);
    CHECK(partOn(*editor, Tab::Speed, "bpm.right").getRight() < bpmEnds);
    checkBoth();
    checkLabels();
    editor->applyEdit(view::typeLeft(in(), "128"));
    REQUIRE(editor->hintText() == text);
    checkBoth();

    // FL at the new tempo, still with no host tempo: ORIGINAL -> HOST MANUAL, the note, and the flip's hint.
    editor->pressMode(DeckMode::Thru);
    editor->selectTab(Tab::Settings);
    editor->pressTempoRef(true);
    REQUIRE(editor->questionBox().isAsking());
    editor->questionBox().answer(1);  // "No, I am about to change it"
    REQUIRE(deck.processor->settings().tempoRef == DeckSettings::TempoRef::New);
    editor->selectTab(Tab::Speed);
    REQUIRE(editor->currentView().tempoNote == "the host sends no tempo");
    REQUIRE(editor->hintText().startsWith("now set FL's tempo to "));
    REQUIRE(editor->currentView().leftLabel == "ORIGINAL");
    REQUIRE(editor->currentView().rightLabel == "HOST");
    REQUIRE(editor->currentView().rightTag == "MANUAL");
    checkBoth();
    checkLabels();
    snapshot(*editor, "05-no-host-tempo-new-tempo-speed");
    snapshot(*editor, "05-no-host-tempo-new-tempo-speed", 1.5f);
}

TEST_CASE("speed tab: the key's advice shows whole", "[deck][editor][tabs]")
{
    // 9.1's advice beside the key. With FL at the original tempo it is one short line ("exact +1 st at RESULT
    // 148.325"). With FL at the new tempo it is two longer sentences: where the nearest exact landings are, and how
    // to keep the project's tempo. Each has a line long enough for it: the landing under the key, at the right of
    // STEP's line, starting further left when it is long but never over the step buttons; the other under the ruler,
    // where TAPE says its bank (and TAPE is never at the new tempo).
    const juce::ScopedJuceInitialiser_GUI juce;
    REQUIRE(style::fontsEmbedded());
    const OwnSettings settings;
    Deck deck;
    Head head;
    head.playing = false;
    deck.prepare(head);
    auto editor = deck.openEditor();
    REQUIRE(editor->currentTab() == Tab::Speed);

    juce::Component& key = partOn(*editor, Tab::Speed, "key");
    auto& ruler = dynamic_cast<FaderRow&>(partOn(*editor, Tab::Speed, "fader"));
    juce::Label& advice = labelOn(*editor, Tab::Speed, "key.advice");
    juce::Component& stepUp = partOn(*editor, Tab::Speed, "step.up");
    juce::Label& side = ruler.side;
    // A text at its own width: not squeezed, not cut.
    const auto atItsWidth = [](const juce::Label& label) {
        const float width = juce::GlyphArrangement::getStringWidth(label.getFont(), label.getText());
        const int room = label.getBorderSize().subtractedFrom(label.getLocalBounds()).getWidth();
        INFO("'" << label.getText().toStdString() << "': " << width << " px in " << room);
        CHECK(label.getText().isNotEmpty());
        CHECK(width <= static_cast<float>(room));
        CHECK(showsWhole(label));
    };
    const auto checkPlaces = [&] {
        INFO("the advice at " << advice.getBounds().toString().toStdString() << ", the key at " << key.getBounds().toString().toStdString()
                              << ", the ruler at " << ruler.getBounds().toString().toStdString());
        // The advice: STEP's line, under the key, a little over the line's middle (clear of the value over the
        // ruler's thumb), ending at the right margin, 16 px or more after the step buttons, never over the ruler or
        // outside the tab.
        CHECK(onShow(*editor, advice));
        CHECK(advice.getY() == key.getBottom());
        CHECK(advice.getHeight() == 22);
        CHECK(advice.getY() == labelOn(*editor, Tab::Speed, "step.caption").getY());
        CHECK(advice.getRight() == 720 - kMargin);
        CHECK(advice.getX() >= stepUp.getRight() + 16);
        CHECK(advice.getBottom() <= ruler.getY());
        // The key keeps its place and its line.
        CHECK(key.getWidth() == 280);
        CHECK(key.getRight() == 720 - kMargin);
        CHECK(key.getY() == partOn(*editor, Tab::Speed, "readings").getY());
        // The line under the ruler is over PRINT ON EXPORT.
        CHECK(inWindow(*editor, side).getBottom() <= editor->armOnSpeed().getY());
    };

    // FL at the original tempo, a key typed: the landing, short, starting where the key's field does.
    editor->showInputs(tapeLoop());
    {
        const view::View v = editor->currentView();
        REQUIRE_FALSE(v.landing.empty());
        REQUIRE(v.keepTempo.empty());
        REQUIRE(v.snapAdvice.empty());
        CHECK(advice.getText() == juce::String(v.landing));
        CHECK(advice.getText() == "exact +2 st at RESULT 140.308");
        atItsWidth(advice);
        checkPlaces();
        CHECK(advice.getX() == key.getX() + 30);
        CHECK(advice.getX() == 442);
    }
    const juce::Rectangle<int> daily = advice.getBounds();

    // FL at the new tempo, a key typed: both sentences, each whole at its own width.
    const view::Inputs flipped = newTempoThru();
    editor->showInputs(flipped);
    {
        const view::View v = editor->currentView();
        REQUIRE_FALSE(v.landing.empty());
        REQUIRE_FALSE(v.keepTempo.empty());
        REQUIRE(v.bankText.empty());
        CHECK(advice.getText() == juce::String(v.landing));
        CHECK(advice.getText() == "B min exactly with the project at 140.308; Bb min at 132.433");
        atItsWidth(advice);
        checkPlaces();
        CHECK(advice.getBounds().getY() == daily.getY());
        CHECK(side.getText() == juce::String(v.keepTempo));
        CHECK(onShow(*editor, side));
        atItsWidth(side);
        CHECK(inWindow(*editor, side).getX() >= kMargin);
        CHECK(inWindow(*editor, side).getRight() <= 720 - kMargin);
        // Nothing is said twice: the key's own part holds no advice.
        for (auto* child : key.getChildren())
            if (auto* label = dynamic_cast<juce::Label*>(child); label != nullptr && onShow(*editor, *label))
            {
                CHECK_FALSE(label->getText().contains(juce::String(v.landing)));
                CHECK_FALSE(label->getText().contains(juce::String(v.keepTempo)));
            }
        snapshot(*editor, "16-thru-new-tempo-advice-speed");
        snapshot(*editor, "16-thru-new-tempo-advice-speed", 1.5f);
    }

    // With a snap the snap's advice is the landing's line (8.5).
    {
        view::Inputs snapped = flipped;
        snapped.settings.snap = DeckSettings::Snap::Semitone;
        editor->showInputs(snapped);
        const view::View v = editor->currentView();
        REQUIRE_FALSE(v.snapAdvice.empty());
        CHECK(advice.getText() == juce::String(v.snapAdvice));
        CHECK(advice.getText() == "set FL to 140.308 for exactly +2 st");
        atItsWidth(advice);
        checkPlaces();
    }

    // In TAPE the line under the ruler is the bank's, as before.
    {
        view::Inputs bank = tapeAt(140.0, 150.0, EngineState::Bank);
        bank.status.block.bank = 4.0 * kRate;
        editor->showInputs(bank);
        const view::View v = editor->currentView();
        REQUIRE_FALSE(v.bankText.empty());
        REQUIRE(v.keepTempo.empty());
        CHECK(side.getText() == juce::String(v.bankText));
        atItsWidth(side);
        checkPlaces();
    }

    // No key and no speed: nothing to advise, and the line is empty.
    editor->showInputs(thruAt(140.0));
    CHECK(advice.getText() == juce::String(editor->currentView().landing));
    CHECK(side.getText().isEmpty());
}

//==================================================================================================
// STEP on the Speed tab (DESIGN 8.5 "Steps", 8.7; docs/design/deck-layout.md "Stepping"): the stepping system where the
// speed is changed.

namespace
{
    // The host's side of the speed parameter: its edit gestures.
    struct GestureCounter final : juce::AudioProcessorListener
    {
        int begins = 0;
        int ends = 0;
        void audioProcessorParameterChanged(juce::AudioProcessor*, int, float) override {}
        void audioProcessorChanged(juce::AudioProcessor*, const ChangeDetails&) override {}
        void audioProcessorParameterChangeGestureBegin(juce::AudioProcessor*, int) override { ++begins; }
        void audioProcessorParameterChangeGestureEnd(juce::AudioProcessor*, int) override { ++ends; }
    };

    // A notch of the mouse wheel over a component, up or down, with Shift or not: one notch as JUCE reports it on this
    // system (a Mac's line where each event is a notch).
    void wheelNotch(juce::Component& c, int direction, bool shift = false)
    {
        const juce::Point<float> at{40.0f, 30.0f};
        const juce::Time now = juce::Time::getCurrentTime();
        const juce::MouseEvent e(juce::Desktop::getInstance().getMainMouseSource(), at,
                                 shift ? juce::ModifierKeys(juce::ModifierKeys::shiftModifier) : juce::ModifierKeys(), 1.0f, 0.0f,
                                 0.0f, 0.0f, 0.0f, &c, &c, now, at, now, 1, false);
        constexpr float notch = common::ui::StripFader::kWheelNotch > 0.0f ? common::ui::StripFader::kWheelNotch : 10.0f / 256.0f;
        juce::MouseWheelDetails wheel{};
        wheel.deltaY = direction > 0 ? notch : -notch;
        c.mouseWheelMove(e, wheel);
    }

    // RESULT 150 at SOURCE 140 (THRU, the key A min) with a grid.
    view::Inputs result150(DeckSettings::Snap snap)
    {
        view::Inputs in = thruAt(140.0);
        in.settings.speedCents = centsOf(150.0 / 140.0);
        in.status.speedCents = in.settings.speedCents;
        in.settings.key = "A min";
        in.settings.snap = snap;
        return in;
    }
}

TEST_CASE("speed tab: the STEP row sits between the readings and the ruler, and the ruler and PRINT ON EXPORT do not move",
          "[deck][editor][tabs]")
{
    // One row headed STEP under the readings: the grid's pills (the stored snap), then - and +; the key's advice at its
    // right. The readings moved up 8 px and the gap over the ruler lost 2, so the ruler, the line under it and PRINT ON
    // EXPORT keep their places, and the everyday footers still leave every row whole.
    const juce::ScopedJuceInitialiser_GUI juce;
    REQUIRE(style::fontsEmbedded());
    const OwnSettings settings;
    Deck deck;
    Head head;
    head.playing = false;
    deck.prepare(head);
    auto editor = deck.openEditor();
    REQUIRE(editor->currentTab() == Tab::Speed);
    const auto at = [&](const char* id) { return inWindow(*editor, partOn(*editor, Tab::Speed, id)); };

    struct State
    {
        const char* name;
        view::Inputs in;
    };
    view::Inputs keyGrid = tapeLoop();
    keyGrid.settings.snap = DeckSettings::Snap::Key;
    for (const State& state : {State{"THRU as a new instance", thruAt(140.0)}, State{"RESULT 150 at 140, semitone",
                                                                                     result150(DeckSettings::Snap::Semitone)},
                               State{"TAPE LOOP, key", keyGrid}, State{"THRU at the new tempo", newTempoThru()}})
    {
        INFO(state.name);
        editor->showInputs(state.in);

        // The readings and the key on one line from y 148, STEP's line from 176 to 202, the ruler from 204.
        CHECK(at("readings").getY() == 148);
        CHECK(at("key").getY() == 148);
        CHECK(at("key").getBottom() == 176);

        // STEP: a heading of the tab, on the left margin, at its own width, in the face and size of KEY, the heading on
        // the line just over it.
        juce::Label& heading = labelOn(*editor, Tab::Speed, "step.caption");
        CHECK(heading.getText() == "STEP");
        const juce::Label* keyHeading = nullptr;
        for (juce::Component* child : partOn(*editor, Tab::Speed, "key").getChildren())
            if (auto* label = dynamic_cast<juce::Label*>(child); label != nullptr && label->getText() == "KEY")
                keyHeading = label;
        REQUIRE(keyHeading != nullptr);
        CHECK(heading.getFont() == keyHeading->getFont());
        CHECK(heading.findColour(juce::Label::textColourId) == common::ui::tokens::slate);
        CHECK(heading.getBounds().getX() == kMargin);
        CHECK(heading.getY() == 176);
        CHECK(heading.getHeight() == 26);
        CHECK(showsWhole(heading));
        CHECK(juce::GlyphArrangement::getStringWidth(heading.getFont(), heading.getText())
              <= static_cast<float>(heading.getBorderSize().subtractedFrom(heading.getLocalBounds()).getWidth()));

        // The grid's three pills, lit as stored; - and +, the same glyphs as BEND's.
        auto& grid = dynamic_cast<common::ui::ChoiceButtons&>(partOn(*editor, Tab::Speed, "step"));
        CHECK(pillOf(grid, 0).getButtonText() == "1 %");
        CHECK(pillOf(grid, 1).getButtonText() == "semitone");
        CHECK(pillOf(grid, 2).getButtonText() == "key");
        CHECK(grid.selected() == static_cast<int>(state.in.settings.snap));
        CHECK(buttonOn(*editor, Tab::Speed, "step.down").getButtonText() == "-");
        CHECK(buttonOn(*editor, Tab::Speed, "step.up").getButtonText() == "+");
        for (const char* id : {"step", "step.down", "step.up"})
        {
            INFO(id << " at " << at(id).toString().toStdString());
            CHECK(at(id).getY() == 177);
            CHECK(at(id).getHeight() == 24);
        }
        CHECK(at("step").getX() >= heading.getRight() + 8);
        CHECK(at("step.down").getX() >= at("step").getRight() + 8);
        CHECK(at("step.up").getX() >= at("step.down").getRight() + 4);
        CHECK(at("step.down").getWidth() == at("step.up").getWidth());

        // Their signs are drawn as bars 10 px long and 2 px thick, centred, as heavy as the pills' words: a typed
        // minus was a short thin dash.
        for (const char* id : {"step.down", "step.up"})
        {
            juce::Component& button = partOn(*editor, Tab::Speed, id);
            const juce::Image image = button.createComponentSnapshot(button.getLocalBounds(), true, 1.0f, juce::SoftwareImageType{});
            const auto inner = button.getLocalBounds().reduced(5);
            float darkest = 1.0f;
            float brightest = 0.0f;
            for (int y = inner.getY(); y < inner.getBottom(); ++y)
                for (int x = inner.getX(); x < inner.getRight(); ++x)
                {
                    const float b = image.getPixelAt(x, y).getPerceivedBrightness();
                    darkest = std::min(darkest, b);
                    brightest = std::max(brightest, b);
                }
            const float mid = (darkest + brightest) * 0.5f;
            const auto inked = [&](int x, int y) { return image.getPixelAt(x, y).getPerceivedBrightness() > mid; };
            const int centreX = button.getWidth() / 2;
            const int centreY = button.getHeight() / 2;
            int across = 0;
            for (int x = inner.getX(); x < inner.getRight(); ++x)
                across += inked(x, centreY) ? 1 : 0;
            int thick = 0;  // the bar across, beside the middle (where the plus's upright bar is not)
            for (int y = inner.getY(); y < inner.getBottom(); ++y)
                thick += inked(centreX - 3, y) ? 1 : 0;
            int upright = 0;
            for (int y = inner.getY(); y < inner.getBottom(); ++y)
                upright += inked(centreX, y) ? 1 : 0;
            INFO(id << ": " << across << " px across, " << thick << " thick, " << upright << " down the middle");
            CHECK(brightest - darkest > 0.15f);
            CHECK(across == 10);
            CHECK(thick == 2);
            CHECK(upright == (juce::String(id) == "step.up" ? 10 : 2));
        }

        // The key's advice ends the line on the right margin, clear of the buttons. Its middle stands 2 px over the
        // pills', for more room over the value above the ruler's thumb, which comes right under it near the ruler's
        // right end.
        CHECK(at("key.advice").getY() == 176);
        CHECK(at("key.advice").getCentreY() == at("step").getCentreY() - 2);
        CHECK(at("key.advice").getBottom() <= at("fader").getY() - 6);
        CHECK(at("key.advice").getRight() == 720 - kMargin);
        CHECK(at("key.advice").getX() >= at("step.up").getRight() + 16);

        // The ruler and PRINT ON EXPORT where they were.
        CHECK(at("fader").getY() == 204);
        CHECK(at("arm.speed").getY() == 284);
        CHECK(at("arm.speed").getBottom() == 312);
    }
}

TEST_CASE("speed tab: a step is one host gesture", "[deck][editor][tabs]")
{
    // 8.1: a step is a direct user action, one edit gesture the host sees, as a typed value is; a notch of the wheel
    // over the ruler is one as well. At a limit nothing reaches the host.
    const juce::ScopedJuceInitialiser_GUI juce;
    const OwnSettings settings;
    Deck deck;
    Head head;
    head.playing = false;
    deck.prepare(head);
    auto editor = deck.openEditor();
    processOneBlock(*deck.processor);
    editor->refresh();
    GestureCounter host;
    deck.processor->addListener(&host);
    const auto stored = [&] { return deck.processor->settings(); };

    editor->applyEdit(view::typeResult(editor->inputs(), "150"));
    editor->applyEdit(view::chooseSnap(editor->inputs(), DeckSettings::Snap::Semitone));
    REQUIRE(std::abs(stored().speedCents - centsOf(150.0 / 140.0)) < 1e-9);
    const int begins = host.begins;
    const int ends = host.ends;

    // A click on +: +2 st, one gesture.
    buttonOn(*editor, Tab::Speed, "step.up").onClick();
    CHECK(std::abs(stored().speedCents - 200.0) < 1e-9);
    CHECK(host.begins == begins + 1);
    CHECK(host.ends == ends + 1);
    CHECK(textOf(&partOn(*editor, Tab::Speed, "bpm.right")) == "157.145");

    // A notch of the wheel over the ruler: +3 st, one more.
    auto& ruler = dynamic_cast<FaderRow&>(partOn(*editor, Tab::Speed, "fader"));
    wheelNotch(ruler.fader, +1);
    CHECK(std::abs(stored().speedCents - 300.0) < 1e-9);
    CHECK(host.begins == begins + 2);
    CHECK(host.ends == ends + 2);
    // With Shift: one fine step off the grid (+3 st is 18.921 %: 18.90 % on the 0.05 % grid, then 18.95 %).
    wheelNotch(ruler.fader, +1, true);
    CHECK(std::abs(stored().speedCents - centsOf(1.1895)) < 1e-9);
    CHECK(host.begins == begins + 3);
    CHECK(host.ends == ends + 3);

    // TAPE at 2x: + is greyed; neither a notch up nor a click on it sends anything.
    editor->pressMode(DeckMode::Tape);
    editor->applyEdit(view::typeTotal(editor->inputs(), common::strip::Field::Cents, "+1200"));
    processOneBlock(*deck.processor);
    editor->refresh();
    REQUIRE(view::tapeSelected(editor->inputs()));
    const double atTop = stored().speedCents;
    REQUIRE(std::abs(atTop - 1200.0) < 1e-9);
    juce::Button& up = buttonOn(*editor, Tab::Speed, "step.up");
    CHECK_FALSE(up.isEnabled());
    CHECK(buttonOn(*editor, Tab::Speed, "step.down").isEnabled());
    const int beginsAtTop = host.begins;
    const int endsAtTop = host.ends;
    wheelNotch(ruler.fader, +1);
    up.onClick();
    CHECK(stored().speedCents == atTop);
    CHECK(host.begins == beginsAtTop);
    CHECK(host.ends == endsAtTop);
    CHECK(editor->hintText().isEmpty());
    // Down still steps.
    buttonOn(*editor, Tab::Speed, "step.down").onClick();
    CHECK(std::abs(stored().speedCents - 1100.0) < 1e-9);
    CHECK(host.begins == beginsAtTop + 1);
    deck.processor->removeListener(&host);
}

TEST_CASE("speed tab: Up and Down step after a click on a step button", "[deck][editor][tabs]")
{
    // A click gives the button the keyboard, as it does every pill: Up and Down step, with Shift one fine step. Every
    // other key goes on to the host (Space stays FL's), and the ruler never takes the keyboard.
    const juce::ScopedJuceInitialiser_GUI juce;
    const OwnSettings settings;
    Deck deck;
    Head head;
    head.playing = false;
    deck.prepare(head);
    auto editor = deck.openEditor();
    processOneBlock(*deck.processor);
    editor->refresh();
    const auto stored = [&] { return deck.processor->settings().speedCents; };
    editor->applyEdit(view::typeResult(editor->inputs(), "150"));
    editor->applyEdit(view::chooseSnap(editor->inputs(), DeckSettings::Snap::Semitone));

    auto& up = dynamic_cast<StepButton&>(partOn(*editor, Tab::Speed, "step.up"));
    auto& down = dynamic_cast<StepButton&>(partOn(*editor, Tab::Speed, "step.down"));
    CHECK(up.getWantsKeyboardFocus());
    CHECK(down.getWantsKeyboardFocus());
    up.onClick();
    REQUIRE(std::abs(stored() - 200.0) < 1e-9);

    CHECK(up.keyPressed(juce::KeyPress(juce::KeyPress::upKey)));
    CHECK(std::abs(stored() - 300.0) < 1e-9);
    CHECK(up.keyPressed(juce::KeyPress(juce::KeyPress::downKey)));
    CHECK(std::abs(stored() - 200.0) < 1e-9);
    // Shift: one fine step off the grid. +2 st is 12.246 %: 12.25 % on the 0.05 % grid, then 12.30 %.
    CHECK(up.keyPressed(juce::KeyPress(juce::KeyPress::upKey, juce::ModifierKeys::shiftModifier, 0)));
    CHECK(std::abs(stored() - centsOf(1.123)) < 1e-9);
    // Down on the other button: back onto the grid, at +2 st.
    CHECK(down.keyPressed(juce::KeyPress(juce::KeyPress::downKey)));
    CHECK(std::abs(stored() - 200.0) < 1e-9);

    // Every other key, and Up with Ctrl, Alt or Cmd, is the host's.
    for (const juce::KeyPress& key : {juce::KeyPress(juce::KeyPress::spaceKey), juce::KeyPress(juce::KeyPress::leftKey),
                                      juce::KeyPress(juce::KeyPress::rightKey), juce::KeyPress('a'),
                                      juce::KeyPress(juce::KeyPress::upKey, juce::ModifierKeys::ctrlModifier, 0),
                                      juce::KeyPress(juce::KeyPress::upKey, juce::ModifierKeys::altModifier, 0)})
    {
        INFO(key.getTextDescription().toStdString());
        CHECK_FALSE(up.keyPressed(key));
        CHECK_FALSE(down.keyPressed(key));
    }
    CHECK(std::abs(stored() - 200.0) < 1e-9);

    // The ruler does not take the keyboard; while it is dragged, the keys do nothing.
    auto& ruler = dynamic_cast<FaderRow&>(partOn(*editor, Tab::Speed, "fader"));
    CHECK_FALSE(ruler.fader.getWantsKeyboardFocus());
    const juce::Point<int> onTrack{juce::roundToInt(ruler.fader.xForPercent(-5.0)), juce::roundToInt(ruler.fader.lineY())};
    ruler.fader.mouseDown(pressAt(ruler.fader, onTrack));
    const double dragged = stored();
    CHECK(std::abs(dragged + 100.0) < 1e-9);  // -5 %, snapped to -1 st
    CHECK(up.keyPressed(juce::KeyPress(juce::KeyPress::upKey)));
    CHECK(stored() == dragged);
    ruler.fader.mouseUp(pressAt(ruler.fader, onTrack));
    CHECK(up.keyPressed(juce::KeyPress(juce::KeyPress::upKey)));
    CHECK(std::abs(stored() - 0.0) < 1e-9);
}

#if JUCE_WINDOWS
TEST_CASE("speed tab: the keyboard stays on the step buttons when one of them greys out", "[deck][editor][tabs]")
{
    // Holding Up until TAPE reaches 2x greys + out. A component that greys out gives the keyboard away, and the host
    // would then take Up and Down; the keyboard moves to - instead, so the keys go on stepping. It leaves the window
    // only when neither button can step.
    //
    // Windows only: the keyboard needs a real window, and there one far out of sight takes it without coming to the
    // front. The hand-over itself is JUCE's focus code, the same on every system.
    const juce::ScopedJuceInitialiser_GUI juce;
    const OwnSettings settings;
    Deck deck;
    Head head;
    head.playing = false;
    deck.prepare(head);
    auto editor = deck.openEditor();
    // A button holds the keyboard only in a window on the desktop: this one is far out of sight and is never brought to
    // the front.
    editor->setTopLeftPosition(-30000, -30000);
    editor->addToDesktop(juce::ComponentPeer::windowIsTemporary);
    editor->setVisible(true);
    processOneBlock(*deck.processor);
    editor->refresh();
    const auto stored = [&] { return deck.processor->settings().speedCents; };
    editor->pressMode(DeckMode::Tape);
    editor->applyEdit(view::chooseSnap(editor->inputs(), DeckSettings::Snap::Semitone));
    editor->applyEdit(view::typeTotal(editor->inputs(), common::strip::Field::Cents, "+1000"));
    processOneBlock(*deck.processor);
    editor->refresh();
    REQUIRE(view::tapeSelected(editor->inputs()));

    auto& up = dynamic_cast<StepButton&>(partOn(*editor, Tab::Speed, "step.up"));
    auto& down = dynamic_cast<StepButton&>(partOn(*editor, Tab::Speed, "step.down"));
    const auto press = [&](StepButton& button, int keyCode) {
        CHECK(button.keyPressed(juce::KeyPress(keyCode)));
        processOneBlock(*deck.processor);
        editor->refresh();
    };
    up.grabKeyboardFocus();
    if (!up.hasKeyboardFocus(false))
    {
        editor->removeFromDesktop();
        SKIP("the system gave the hidden window no keyboard focus");
    }

    press(up, juce::KeyPress::upKey);
    CHECK(std::abs(stored() - 1100.0) < 1e-9);
    CHECK(up.hasKeyboardFocus(false));
    press(up, juce::KeyPress::upKey);
    CHECK(std::abs(stored() - 1200.0) < 1e-9);
    CHECK_FALSE(up.isEnabled());
    CHECK(down.hasKeyboardFocus(false));

    // From -, Down and Up go on stepping, and the keyboard stays there.
    press(down, juce::KeyPress::downKey);
    CHECK(std::abs(stored() - 1100.0) < 1e-9);
    CHECK(up.isEnabled());
    CHECK(down.hasKeyboardFocus(false));
    press(down, juce::KeyPress::upKey);
    CHECK(std::abs(stored() - 1200.0) < 1e-9);
    CHECK(down.hasKeyboardFocus(false));

    // At the bottom the same, the other way round.
    editor->pressMode(DeckMode::Thru);
    editor->applyEdit(view::typeTotal(editor->inputs(), common::strip::Field::Cents, "-2300"));
    processOneBlock(*deck.processor);
    editor->refresh();
    REQUIRE(down.hasKeyboardFocus(false));
    press(down, juce::KeyPress::downKey);
    CHECK(std::abs(stored() + 2400.0) < 1e-9);
    CHECK_FALSE(down.isEnabled());
    CHECK(up.hasKeyboardFocus(false));

    // Neither button can step (FL at the new tempo): the keyboard leaves them, and the window, as JUCE has it.
    editor->showInputs(newTempoThru());
    REQUIRE_FALSE(up.isEnabled());
    REQUIRE_FALSE(down.isEnabled());
    CHECK_FALSE(up.hasKeyboardFocus(false));
    CHECK_FALSE(down.hasKeyboardFocus(false));
    editor->removeFromDesktop();
}
#endif

TEST_CASE("speed tab: the step buttons say where they go or why they cannot", "[deck][editor][tabs]")
{
    // Each button's tooltip is the view-model's: where a step goes, with RESULT there, or why it cannot step; a button
    // that cannot step is greyed. The grid's pills say what each grid does to the ruler.
    const juce::ScopedJuceInitialiser_GUI juce;
    REQUIRE(style::fontsEmbedded());
    const OwnSettings settings;
    Deck deck;
    Head head;
    head.playing = false;
    deck.prepare(head);
    auto editor = deck.openEditor();
    juce::Button& up = buttonOn(*editor, Tab::Speed, "step.up");
    juce::Button& down = buttonOn(*editor, Tab::Speed, "step.down");
    const auto checkMirrors = [&] {
        const view::View& v = editor->currentView();
        CHECK(up.getTooltip() == juce::String(v.stepUpTip));
        CHECK(down.getTooltip() == juce::String(v.stepDownTip));
        CHECK(up.isEnabled() == v.stepUpEnabled);
        CHECK(down.isEnabled() == v.stepDownEnabled);
    };

    editor->showInputs(result150(DeckSettings::Snap::Semitone));
    checkMirrors();
    CHECK(up.getTooltip() == "Up to +2 st: RESULT 157.145");
    CHECK(down.getTooltip() == "Down to +1 st: RESULT 148.325");
    CHECK(up.isEnabled());
    CHECK(down.isEnabled());

    view::Inputs top = tapeAt(140.0, 280.0, EngineState::Locked);
    top.settings.snap = DeckSettings::Snap::Semitone;
    editor->showInputs(top);
    checkMirrors();
    CHECK_FALSE(up.isEnabled());
    CHECK(up.getTooltip() == "TAPE plays up to 2x");
    CHECK(down.getTooltip() == "Down to +11 st: RESULT 264.285");

    view::Inputs flipped = newTempoThru();
    flipped.settings.snap = DeckSettings::Snap::Semitone;
    editor->showInputs(flipped);
    checkMirrors();
    CHECK_FALSE(up.isEnabled());
    CHECK_FALSE(down.isEnabled());
    CHECK(up.getTooltip() == "FL is at the new tempo: change FL's tempo, as the line at the right says");
    CHECK(down.getTooltip() == up.getTooltip());
    CHECK(labelOn(*editor, Tab::Speed, "key.advice").getText() == "set FL to 140.308 for exactly +2 st");

    auto& grid = dynamic_cast<common::ui::ChoiceButtons&>(partOn(*editor, Tab::Speed, "step"));
    CHECK(pillOf(grid, 0).getTooltip() == "Step by 1 %. The ruler moves freely");
    CHECK(pillOf(grid, 1).getTooltip() == "Step by a semitone. The ruler keeps to whole semitones");
    CHECK(pillOf(grid, 2).getTooltip()
          == "Step from key to key, in tune for the source's tuning (KEY TUNING on Settings). The ruler keeps to them");
}

TEST_CASE("tabs: the arm button on Speed and on Print are one switch", "[deck][editor][tabs]")
{
    const juce::ScopedJuceInitialiser_GUI juce;
    REQUIRE(style::fontsEmbedded());
    const OwnSettings settings;
    Deck deck;
    Head head;
    head.playing = false;
    deck.prepare(head);
    auto editor = deck.openEditor();
    processOneBlock(*deck.processor);
    editor->applyEdit(view::typeResult(editor->inputs(), "150"));

    juce::Button& onSpeed = editor->armOnSpeed();
    juce::Button& onPrint = editor->printPanel().armButton();
    CHECK(&onSpeed != &onPrint);
    CHECK(&onSpeed == &buttonOn(*editor, Tab::Speed, "arm.speed"));
    REQUIRE(onSpeed.onClick != nullptr);
    juce::Label& sentence = labelOn(*editor, Tab::Speed, "arm.sentence");

    // The same words and the same state, and the view-model's sentence beside it.
    const auto same = [&] {
        CHECK(onSpeed.getButtonText() == onPrint.getButtonText());
        CHECK(onSpeed.getToggleState() == onPrint.getToggleState());
        CHECK(onSpeed.getToggleState() == editor->currentView().printArmed);
        CHECK(onSpeed.getButtonText().isNotEmpty());
        CHECK(sentence.getText() == juce::String(editor->currentView().exportShort));
        if (sentence.getText().isNotEmpty())
            CHECK(showsWhole(sentence));
        // The pill is as wide as its words need, and the sentence comes after it.
        const float words = juce::GlyphArrangement::getStringWidth(common::ui::font(12.5f, true), onSpeed.getButtonText());
        CHECK(static_cast<float>(onSpeed.getWidth()) >= words + 20.0f);
        CHECK(sentence.getX() >= onSpeed.getRight());
        CHECK(sentence.getRight() <= 720 - kMargin);
    };
    editor->refresh();
    same();
    CHECK_FALSE(onSpeed.getToggleState());
    CHECK(sentence.getText() == "FL's export stays at 140.000 BPM. Arm this to also get 150.000.");

#if SPOOL_TEST_FEATURES
    // The format was answered (the test's own settings file, development builds), so it arms at once.
    onSpeed.onClick();
    CHECK(deck.processor->effectivePrintArmed());
    editor->refresh();
    same();
    CHECK(onSpeed.getToggleState());
    CHECK(onSpeed.getButtonText().endsWith("armed"));
    CHECK(sentence.getText() == "Your export also writes the 150.000 BPM print.");

    // Disarmed on the Print tab: the Speed tab's button goes out with it.
    editor->selectTab(Tab::Print);
    onPrint.onClick();
    CHECK_FALSE(deck.processor->effectivePrintArmed());
    editor->refresh();
    same();
    CHECK_FALSE(onSpeed.getToggleState());
    editor->selectTab(Tab::Speed);
    same();
#endif

    // A state the window is shown (8.7's example): armed, with the print's tempo in the words.
    editor->showInputs(tapeLoop());
    same();
    CHECK(onSpeed.getToggleState());
    CHECK(sentence.getText() == "Your export also writes the 140.000 BPM print.");
    // The EFFECT role's sentence, and none at ratio 1.
    view::Inputs effect = tapeLoop();
    effect.settings.exportRole = ExportRole::Effect;
    editor->showInputs(effect);
    same();
    CHECK(sentence.getText() == "EFFECT role: FL's own file gets what TAPE plays.");
    editor->showInputs(thruAt(140.0));
    same();
    CHECK(sentence.getText().isEmpty());
}

TEST_CASE("tabs: leaving Live lets go of hear live", "[deck][editor][tabs]")
{
    const juce::ScopedJuceInitialiser_GUI juce;
    const OwnSettings settings;
    Deck deck;
    Head head;
    deck.prepare(head);
    auto editor = deck.openEditor();
    std::unique_ptr<AudioThread> audio = std::make_unique<AudioThread>(*deck.processor, head);
    const auto hearingLive = [&] { return deck.processor->status().block.hearLive == 1; };
    editor->applyEdit(view::typeRing(editor->inputs(), "10"));
    editor->pressMode(DeckMode::Tape);
    REQUIRE(waitFor([&] { return deck.processor->status().block.ringReady == 1 && deck.processor->status().block.tapeEngaged == 1; }, 15000));

    // Hear live held, and another tab chosen: it lets go.
    editor->selectTab(Tab::Live);
    editor->holdHearLive(true);
    REQUIRE(waitFor(hearingLive, 5000));
    editor->refresh();
    CHECK(editor->currentView().hearLive);
    editor->selectTab(Tab::Speed);
    REQUIRE(waitFor([&] { return !hearingLive(); }, 5000));
    editor->refresh();
    CHECK_FALSE(editor->currentView().hearLive);

    // The button itself held down while the tab goes: it comes up.
    editor->selectTab(Tab::Live);
    editor->refresh();
    REQUIRE(editor->hearLiveButton().isEnabled());
    editor->hearLiveButton().setState(juce::Button::buttonDown);
    CHECK(editor->hearLiveButton().getToggleState());
    REQUIRE(waitFor(hearingLive, 5000));
    editor->selectTab(Tab::Settings);
    CHECK_FALSE(editor->hearLiveButton().isDown());
    CHECK_FALSE(editor->hearLiveButton().getToggleState());
    REQUIRE(waitFor([&] { return !hearingLive(); }, 5000));

    // A bend held: let go too, so the speed comes back.
    editor->selectTab(Tab::Live);
    editor->refresh();
    REQUIRE(editor->currentView().gesturesEnabled);
    editor->bendButton().press(1);
    CHECK(deck.processor->settings().bend == 1.0);
    editor->selectTab(Tab::Print);
    CHECK(editor->bendButton().heldSide() == 0);
    CHECK(deck.processor->settings().bend == 0.0);

    // Choosing Live again while on Live lets nothing go.
    editor->selectTab(Tab::Live);
    editor->holdHearLive(true);
    REQUIRE(waitFor(hearingLive, 5000));
    editor->selectTab(Tab::Live);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    CHECK(hearingLive());
    editor->holdHearLive(false);
    REQUIRE(waitFor([&] { return !hearingLive(); }, 5000));

    audio.reset();
}

TEST_CASE("tabs: leaving a tab commits what was being typed and a question stays on top", "[deck][editor][tabs]")
{
    const juce::ScopedJuceInitialiser_GUI juce;
    const OwnSettings settings;
    Deck deck;
    Head head;
    head.playing = false;
    deck.prepare(head);
    auto editor = deck.openEditor();
    processOneBlock(*deck.processor);
    editor->refresh();

    // The ring's size being typed on Settings, and Speed chosen before Enter: the text is taken, as when the field
    // loses the focus.
    editor->selectTab(Tab::Settings);
    auto* ring = dynamic_cast<ValueField*>(&partOn(*editor, Tab::Settings, "ring"));
    REQUIRE(ring != nullptr);
    juce::Label& box = boxOf(*ring);
    box.showEditor();
    REQUIRE(box.getCurrentTextEditor() != nullptr);
    box.getCurrentTextEditor()->setText("120", false);
    REQUIRE(ring->isBeingEdited());
    REQUIRE(deck.processor->settings().ringSec != 120.0);
    editor->selectTab(Tab::Speed);
    CHECK_FALSE(ring->isBeingEdited());
    CHECK(deck.processor->settings().ringSec == 120.0);
    CHECK(editor->currentTab() == Tab::Speed);
    CHECK(editor->hintText() == "the 120 s ring is used from the next stop");

    // The same on the Speed tab: RESULT being typed, and Live chosen.
    auto* result = dynamic_cast<ValueField*>(&partOn(*editor, Tab::Speed, "bpm.right"));
    REQUIRE(result != nullptr);
    juce::Label& resultBox = boxOf(*result);
    resultBox.showEditor();
    REQUIRE(resultBox.getCurrentTextEditor() != nullptr);
    resultBox.getCurrentTextEditor()->setText("150", false);
    editor->selectTab(Tab::Live);
    CHECK_FALSE(result->isBeingEdited());
    CHECK(std::abs(deck.processor->settings().speedCents - centsOf(150.0 / 140.0)) < 1e-9);

    // A question asked on Settings ("FL is at", flipped to the new tempo) stays up, over everything, on the tab chosen
    // next; its answer is still taken.
    editor->selectTab(Tab::Settings);
    pillOf(partOn(*editor, Tab::Settings, "tempoRef"), 1).onClick();
    REQUIRE(editor->questionBox().isAsking());
    editor->selectTab(Tab::Live);
    CHECK(editor->currentTab() == Tab::Live);
    CHECK(editor->questionBox().isAsking());
    CHECK(editor->questionBox().question() == view::kFlipQuestion);
    CHECK(editor->questionBox().getBounds() == editor->getLocalBounds());
    juce::Component* front = nullptr;
    for (auto* child : editor->getChildren())
        if (child->isVisible())
            front = child;
    CHECK(front == &editor->questionBox());
    editor->questionBox().answer(0);  // "Yes, FL is already there"
    CHECK_FALSE(editor->questionBox().isAsking());
    CHECK(deck.processor->settings().tempoRef == DeckSettings::TempoRef::New);
}

TEST_CASE("live tab: in THRU the controls stay in place, disabled", "[deck][editor][tabs]")
{
    const juce::ScopedJuceInitialiser_GUI juce;
    REQUIRE(style::fontsEmbedded());
    const OwnSettings settings;
    Deck deck;
    Head head;
    head.playing = false;
    deck.prepare(head);
    auto editor = deck.openEditor();
    editor->selectTab(Tab::Live);

    const std::vector<std::string> controls = {"lookahead", "loop",         "loop.bars",   "reprime",      "hearLive",
                                               "return",    "gesture.stop", "gesture.dip", "gesture.bend", "gesture.return"};

    // TAPE, looping: every control works, and the note has nothing to say.
    editor->showInputs(tapeLoop());
    REQUIRE(editor->currentView().gesturesEnabled);
    std::map<std::string, juce::Rectangle<int>> inTape;
    for (auto* part : editor->controlsOn(Tab::Live))
    {
        CHECK(onShow(*editor, *part));
        inTape[describe(*editor, *part)] = part->getBounds();
    }
    for (const char* id : {"lookahead", "loop", "loop.bars", "hearLive", "gesture.stop", "gesture.dip", "gesture.bend", "gesture.return"})
    {
        INFO(id);
        CHECK(partOn(*editor, Tab::Live, id).isEnabled());
    }
    CHECK(partOn(*editor, Tab::Live, "reprime").isEnabled() == editor->currentView().reprimeEnabled);
    CHECK(partOn(*editor, Tab::Live, "return").isEnabled() == editor->currentView().returnEnabled);
    CHECK(editor->currentView().reprimeEnabled);
    juce::Label& note = labelOn(*editor, Tab::Live, "live.note");
    CHECK(note.getText().isEmpty());
    CHECK(editor->corridorMeter().content().tape);
    CHECK(&editor->corridorMeter() == &partOn(*editor, Tab::Live, "corridor"));
    CHECK(editor->corridorMeter().getWidth() == 720 - 2 * kMargin);
    CHECK(editor->corridorMeter().getHeight() == 78);
    // The read head's line of words starts and ends inside the meter.
    CHECK(editor->corridorMeter().headLabelArea().getX() >= 0.0f);
    CHECK(editor->corridorMeter().headLabelArea().getRight() <= static_cast<float>(editor->corridorMeter().getWidth()));
    // The lookahead's note says what it buys, whole.
    juce::Label& buys = labelOn(*editor, Tab::Live, "lookahead.note");
    CHECK(buys.getText().contains(juce::String(editor->currentView().lookaheadBuys)));
    if (buys.getText().isNotEmpty())
        CHECK(showsWhole(buys));
    view::Inputs pending = tapeLoop();
    pending.settings.lookaheadSec = 2.0;
    pending.status.block.lookaheadPending = 1;
    editor->showInputs(pending);
    REQUIRE_FALSE(editor->currentView().lookaheadTag.empty());
    CHECK(buys.getText().startsWith(juce::String(editor->currentView().lookaheadTag)));
    CHECK(showsWhole(buys));
    editor->showInputs(tapeLoop());

    // TAPE, stopped: the gestures wait for the tape, and the note says so; the rest still works.
    editor->showInputs(tapeAt(140.0, 150.0, EngineState::Stopped));
    REQUIRE_FALSE(editor->currentView().gesturesEnabled);
    CHECK(note.getText() == "the gestures act while TAPE plays");
    CHECK(showsWhole(note));
    for (const char* id : {"gesture.stop", "gesture.dip", "gesture.bend", "gesture.return"})
        CHECK_FALSE(partOn(*editor, Tab::Live, id).isEnabled());
    for (const char* id : {"lookahead", "loop", "loop.bars", "hearLive"})
        CHECK(partOn(*editor, Tab::Live, id).isEnabled());
    CHECK(partOn(*editor, Tab::Live, "reprime").isEnabled() == editor->currentView().reprimeEnabled);
    CHECK(partOn(*editor, Tab::Live, "return").isEnabled() == editor->currentView().returnEnabled);

    // THRU: every part is where it was, each control disabled, and the note says where they work.
    editor->showInputs(thruAt(140.0));
    for (auto* part : editor->controlsOn(Tab::Live))
    {
        INFO(describe(*editor, *part));
        CHECK(onShow(*editor, *part));
        CHECK(part->getBounds() == inTape[describe(*editor, *part)]);
    }
    CHECK(editor->controlsOn(Tab::Live).size() == inTape.size());
    for (const std::string& id : controls)
    {
        INFO(id);
        CHECK_FALSE(partOn(*editor, Tab::Live, id).isEnabled());
    }
    CHECK(note.getText() == "Live controls work in TAPE.");
    CHECK(showsWhole(note));
    CHECK(note.findColour(juce::Label::textColourId) == common::ui::tokens::steel);
    // The meter says what THRU does, on one line that fits it.
    const CorridorMeter& meter = editor->corridorMeter();
    CHECK_FALSE(meter.content().tape);
    CHECK(meter.content().thruText.startsWith("THRU"));
    CHECK(juce::GlyphArrangement::getStringWidth(common::ui::font(13.5f), meter.content().thruText)
          <= static_cast<float>(meter.getWidth()) - 2.0f * CorridorMeter::kSideInset);
    // A press on a disabled control does nothing.
    editor->bendButton().press(1);
    CHECK(editor->bendButton().heldSide() == 0);
    CHECK(deck.processor->settings().bend == 0.0);
    editor->hearLiveButton().setState(juce::Button::buttonDown);
    CHECK_FALSE(editor->hearLiveButton().getToggleState());
    editor->hearLiveButton().setState(juce::Button::buttonNormal);
}

TEST_CASE("tabs: the controls that moved to Speed and Settings still drive the processor", "[deck][editor][tabs]")
{
    const juce::ScopedJuceInitialiser_GUI juce;
    REQUIRE(style::fontsEmbedded());
    const OwnSettings settings;
    Deck deck;
    Head head;
    head.playing = false;
    deck.prepare(head);
    auto editor = deck.openEditor();
    processOneBlock(*deck.processor);
    editor->refresh();
    const auto stored = [&] { return deck.processor->settings(); };

    // ---- Speed: the two tempos, the readings, the key, the ruler ----
    REQUIRE(editor->currentTab() == Tab::Speed);
    typeInto(partOn(*editor, Tab::Speed, "bpm.right"), "150");
    CHECK(std::abs(stored().speedCents - centsOf(150.0 / 140.0)) < 1e-9);
    CHECK(textOf(&partOn(*editor, Tab::Speed, "bpm.right")) == "150.000");
    CHECK(textOf(&partOn(*editor, Tab::Speed, "bpm.left")) == "140.000");
    typeInto(partOn(*editor, Tab::Speed, "bpm.left"), "125");
    CHECK(stored().sourceBpm == 125.0);
    auto& readings = dynamic_cast<TotalRow&>(partOn(*editor, Tab::Speed, "readings"));
    typeInto(*readings.getChildComponent(2), "5");  // percent
    CHECK(std::abs(stored().speedCents - centsOf(1.05)) < 1e-9);
    CHECK(textOf(readings.getChildComponent(2)) == "+5.000");
    CHECK(textOf(readings.getChildComponent(8)) == "1.050000");
    auto& key = dynamic_cast<KeyView&>(partOn(*editor, Tab::Speed, "key"));
    typeInto(*key.getChildComponent(1), "A min");
    CHECK(stored().key == "A min");
    CHECK(labelAt(key, 4).getText().isNotEmpty());
    CHECK(key.getWidth() == 280);
    CHECK(key.getRight() == 720 - kMargin);
    auto& ruler = dynamic_cast<FaderRow&>(partOn(*editor, Tab::Speed, "fader"));
    CHECK(ruler.getWidth() == 720 - 2 * kMargin);
    CHECK(ruler.getHeight() == ruler.idealHeight());
    CHECK(std::abs(ruler.fader.value() - 5.0) < 1e-6);
    REQUIRE(ruler.fader.onReset != nullptr);
    ruler.fader.onReset();
    CHECK(stored().speedCents == 0.0);
    CHECK(textOf(readings.getChildComponent(2)) == "0.000");

    // STEP: the grid's pills store the snap and light; - and + step on it.
    auto& grid = dynamic_cast<common::ui::ChoiceButtons&>(partOn(*editor, Tab::Speed, "step"));
    CHECK(pillOf(grid, 0).getButtonText() == "1 %");
    CHECK(pillOf(grid, 1).getButtonText() == "semitone");
    CHECK(pillOf(grid, 2).getButtonText() == "key");
    CHECK(grid.selected() == 0);
    pillOf(grid, 1).onClick();
    CHECK(stored().snap == DeckSettings::Snap::Semitone);
    CHECK(grid.selected() == 1);
    buttonOn(*editor, Tab::Speed, "step.up").onClick();
    CHECK(std::abs(stored().speedCents - 100.0) < 1e-9);
    CHECK(textOf(readings.getChildComponent(4)) == "+1.000");
    buttonOn(*editor, Tab::Speed, "step.down").onClick();
    buttonOn(*editor, Tab::Speed, "step.down").onClick();
    CHECK(std::abs(stored().speedCents + 100.0) < 1e-9);
    pillOf(grid, 2).onClick();
    CHECK(stored().snap == DeckSettings::Snap::Key);
    CHECK(grid.selected() == 2);
    pillOf(grid, 0).onClick();
    CHECK(stored().snap == DeckSettings::Snap::Off);
    CHECK(grid.selected() == 0);
    buttonOn(*editor, Tab::Speed, "step.up").onClick();
    CHECK(std::abs(stored().speedCents - centsOf(0.95)) < 1e-9);  // -1 st (-5.613 %) up to the next whole percent
    ruler.fader.onReset();

    // ---- Settings ----
    editor->selectTab(Tab::Settings);
    const auto on = [&](const char* id) -> juce::Component& { return partOn(*editor, Tab::Settings, id); };

    // Source BPM: "= host" lets go of the typed source; "manual" forces the manual tempo.
    buttonOn(*editor, Tab::Settings, "source.equalsHost").onClick();
    CHECK_FALSE(stored().sourceBpm.has_value());
    CHECK(buttonOn(*editor, Tab::Settings, "source.equalsHost").getToggleState());
    buttonOn(*editor, Tab::Settings, "source.manual").onClick();
    CHECK(stored().manualForce);
    CHECK(buttonOn(*editor, Tab::Settings, "source.manual").getToggleState());
    buttonOn(*editor, Tab::Settings, "source.manual").onClick();
    CHECK_FALSE(stored().manualForce);

    // Placement: the three pills, and the text beside them.
    pillOf(on("placement.buttons"), 2).onClick();
    CHECK(stored().placement == PlacementSetting::Track);
    pillOf(on("placement.buttons"), 1).onClick();
    CHECK(stored().placement == PlacementSetting::Master);
    juce::Label& placement = labelOn(*editor, Tab::Settings, "placement.text");
    CHECK(placement.getText() == juce::String(editor->currentView().placement));
    CHECK(showsWhole(placement));
    for (const int where : {static_cast<int>(Placement::Track), static_cast<int>(Placement::Unknown)})
    {
        // The longest texts: "a track or bus (auto)", "not known: say where".
        view::Inputs in = thruAt(140.0);
        in.status.placement = where;
        editor->showInputs(in);
        INFO(placement.getText().toStdString());
        CHECK(placement.getText() == juce::String(editor->currentView().placement));
        CHECK(showsWhole(placement));
    }
    editor->refresh();

    // The glide (the snap is on Speed, as STEP).
    typeInto(on("glide"), "120");
    CHECK(stored().glideMs == 120.0);
    CHECK(textOf(&on("glide")) == "120");

    // Key names, the trim, the ring, "reopen in TAPE", the lookahead's report.
    pillOf(on("notation"), 1).onClick();
    CHECK(editor->inputs().window.notation == keys::Notation::CamelotFirst);
    pillOf(on("notation"), 0).onClick();
    CHECK(editor->inputs().window.notation == keys::Notation::NoteNames);
    CHECK(&on("trim") == &editor->trimButtons());
    pillOf(on("trim"), 2).onClick();
    CHECK(stored().monitorTrimDb == -3.0);
    CHECK(editor->trimButtons().selected() == 2);
    typeInto(on("ring"), "90");
    CHECK(stored().ringSec == 90.0);
    CHECK(&on("restoreTape") == &editor->restoreTapeButton());
    editor->restoreTapeButton().onClick();
    CHECK(stored().restoreTape);
    CHECK(editor->restoreTapeButton().getToggleState());
    buttonOn(*editor, Tab::Settings, "lookahead.report").onClick();
    CHECK(stored().reportLookahead);
    CHECK(buttonOn(*editor, Tab::Settings, "lookahead.report").getToggleState());

    // The tuning: the Hz pair (typing "from" moves only the reference) and the key's tuning.
    auto& hz = dynamic_cast<TotalRow&>(on("tuning.hz"));
    typeInto(*hz.getChildComponent(10), "432");
    CHECK(editor->inputs().window.hzFrom == 432.0);
    CHECK(textOf(hz.getChildComponent(10)) == "432.00");
    CHECK(hz.getWidth() >= hz.idealWidth());
    auto& keyTuning = dynamic_cast<KeyView&>(on("tuning.key"));
    typeInto(*keyTuning.getChildComponent(2), "+7.85");
    CHECK(std::abs(stored().tuningCents - 7.85) < 1e-9);
    CHECK(labelAt(keyTuning, 5).getText() == juce::String(editor->currentView().a4));

    // The range: its pills set the Speed tab's ruler.
    auto& ranges = dynamic_cast<FaderRow&>(on("ranges"));
    pillOf(ranges.ranges, 3).onClick();
    CHECK(editor->currentView().faderHighText == "+16");
    CHECK(ranges.ranges.selected() == 3);
    typeInto(ranges.custom, "20");
    CHECK(editor->currentView().faderHighText == "+20");

    // The output peak and the latency read out, and the version (where the two are: "settings tab: the rows keep to
    // one grid").
    juce::Label& peak = labelOn(*editor, Tab::Settings, "outputPeak");
    CHECK(peak.getText().contains("dBFS"));
    CHECK(showsWhole(peak));
    juce::Label& latency = labelOn(*editor, Tab::Settings, "latency");
    CHECK(latency.getText() == "latency " + juce::String(editor->currentView().latency));
    CHECK(showsWhole(latency));
    CHECK(latency.getHeight() == 16);
    juce::Label& version = labelOn(*editor, Tab::Settings, "version");
    CHECK(version.getText().containsAnyOf("0123456789"));
    CHECK(version.getText().containsChar('.'));
    CHECK(showsWhole(version));
    CHECK(version.getHeight() == 16);

    // Every caption of the tab shows whole; the rows' captions are 84 px wide, in rows of 30 px, in two columns.
    std::vector<const common::ui::Caption*> rowCaptions;
    for (auto* part : editor->controlsOn(Tab::Settings))
        if (auto* caption = dynamic_cast<common::ui::Caption*>(part); caption != nullptr && onShow(*editor, *caption))
        {
            INFO("caption '" << caption->getText().toStdString() << "' at " << caption->getBounds().toString().toStdString());
            CHECK(showsWhole(*caption));
            if (caption->getWidth() == 84)
                rowCaptions.push_back(caption);
        }
    CHECK(rowCaptions.size() >= 12);
    int firstRow = 1000;
    for (const auto* caption : rowCaptions)
        firstRow = std::min(firstRow, caption->getY());
    std::set<int> columns;
    for (const auto* caption : rowCaptions)
    {
        INFO("caption '" << caption->getText().toStdString() << "' at " << caption->getBounds().toString().toStdString());
        CHECK(caption->getHeight() == 30);
        CHECK((caption->getY() - firstRow) % 30 == 0);
        columns.insert(caption->getX());
    }
    CHECK(columns == std::set<int>{kMargin, kMargin + 372 + 24});

    // "FL is at": the question is asked from here; cancelled, nothing changes.
    pillOf(on("tempoRef"), 1).onClick();
    REQUIRE(editor->questionBox().isAsking());
    editor->questionBox().answer(-1);
    CHECK(stored().tempoRef == DeckSettings::TempoRef::Original);
}

//==================================================================================================
// The Print tab: the print panel laid out for the tab; the print's role and its format on Settings.

namespace
{
    constexpr int kTabWidth = 720 - 2 * kMargin;

    // A part of the print panel, by its ID.
    juce::Component& printPart(PrintPanel& panel, const char* id)
    {
        juce::Component* part = panel.findChildWithID(id);
        INFO("the print panel's part '" << id << "'");
        REQUIRE(part != nullptr);
        return *part;
    }

    juce::Label& printLabel(PrintPanel& panel, const char* id)
    {
        auto* label = dynamic_cast<juce::Label*>(&printPart(panel, id));
        INFO("the print panel's label '" << id << "'");
        REQUIRE(label != nullptr);
        return *label;
    }

    // Whether a part shows in its parent: it is set visible and takes room.
    bool shows(const juce::Component& part)
    {
        return part.isVisible() && !part.getBounds().isEmpty();
    }

    // The tiles of the panel's list that show, from the top.
    std::vector<juce::Component*> tilesOf(PrintPanel& panel)
    {
        juce::Component* list = panel.tilesView().getViewedComponent();
        REQUIRE(list != nullptr);
        std::vector<juce::Component*> tiles;
        for (auto* child : list->getChildren())
            if (shows(*child))
                tiles.push_back(child);
        std::sort(tiles.begin(), tiles.end(), [](const juce::Component* a, const juce::Component* b) { return a->getY() < b->getY(); });
        return tiles;
    }

    juce::Component& tilePart(juce::Component& tile, const char* id)
    {
        juce::Component* part = tile.findChildWithID(id);
        INFO("a tile's part '" << id << "'");
        REQUIRE(part != nullptr);
        return *part;
    }

    juce::Label& tileLabel(juce::Component& tile, const char* id)
    {
        auto* label = dynamic_cast<juce::Label*>(&tilePart(tile, id));
        INFO("a tile's label '" << id << "'");
        REQUIRE(label != nullptr);
        return *label;
    }

    juce::Colour colourOf(const juce::Label& label)
    {
        return label.findColour(juce::Label::textColourId);
    }

    // A file loaded into the panel, as the Print service reports it: 2:40.714 of 48 kHz stereo.
    PrintService::SourceInfo loadedFile(const juce::File& file)
    {
        PrintService::SourceInfo source;
        source.state = PrintService::SourceInfo::State::Ready;
        source.file = file;
        source.formatName = "WAV file";
        source.sampleRate = 48000;
        source.channels = 2;
        source.bitsPerSample = 24;
        source.frames = 7714272;
        source.samplePeak = 0.97;
        source.truePeak = 0.98;
        return source;
    }

    // What the loaded file's line says after the name.
    juce::String factsOf(const PrintService::SourceInfo& source)
    {
        return juce::String(view::lengthText(source.seconds())) + "   48 kHz stereo   true peak "
               + juce::String(view::dbfsText(source.truePeak));
    }

    // One job of a PRINT of a 140 BPM file.
    PrintService::PrintResult printJob(PrintService::PrintResult::Status status, double resultBpm, const juce::File& file = {})
    {
        PrintService::PrintResult r;
        r.status = status;
        r.cents = centsOf(resultBpm / 140.0);
        r.ratio = resultBpm / 140.0;
        r.file = file;
        r.sampleRate = 48000;
        r.frames = static_cast<std::int64_t>(7714272.0 * 140.0 / resultBpm);
        r.format = print::SampleFormat::Int24;
        r.peak = 0.69;
        r.untrimmedPeak = 0.69;
        r.sourceTruePeak = 0.98;
        r.sourceSamplePeak = 0.97;
        return r;
    }

    // A job that is not a file yet is named by its speed: "110.000 BPM (-417.51 c)".
    juce::String speedName(double resultBpm)
    {
        return juce::String(units::formatBpm(resultBpm)) + " BPM (" + juce::String(units::formatCents(centsOf(resultBpm / 140.0))) + " c)";
    }

    // TAPE on the Master at 140 -> 150 with the print armed, further speeds typed, and the analysis of the panel's
    // file done: its key (so LOCK shows) and its tempo suggestions.
    view::Inputs printInputs()
    {
        view::Inputs in = tapeAt(140.0, 150.0, EngineState::Locked);
        in.settings.printArmed = true;
        in.status.printArmed = 1;
        in.settings.printSpeeds = {centsOf(145.0 / 140.0), centsOf(110.0 / 140.0)};
        auto& a = in.printAnalysis;
        a.state = AnalysisService::FileResult::State::Done;
        a.key.valid = true;
        a.key.best = {keys::Key{6, keys::Mode::Minor}, 0.86};
        a.key.second = {keys::Key{1, keys::Mode::Major}, 0.796};
        a.key.margin = 0.064;
        a.key.tuning = {-19.44, 0.97, true};
        a.fileNameBpm = 140.0;
        a.loopTempos = {{4, 16, 140.0004}, {3, 12, 105.0003}, {5, 20, 175.0004}};
        return in;
    }

    // The last export's print, complete: 1:05.600.
    void exportDone(view::Inputs& in, const juce::File& file)
    {
        auto& e = in.exportPrint;
        e = {};
        e.status = PrintService::ExportResult::Status::Done;
        e.file = file;
        e.frames = 3148800;
        e.sampleRate = 48000;
        e.peak = 0.69;
    }

    // The room the panel's list has: from its top down to 8 px over the pre-fader line.
    int listRoom(PrintPanel& panel)
    {
        return printPart(panel, "preFader").getY() - 8 - printPart(panel, "tiles").getY();
    }

    // The list's window in its room: the whole room while the tiles fit it; otherwise as high as the tiles that fit
    // the room whole (74 px each, 6 px apart), and not there when not one does.
    void checkListWindow(PrintPanel& panel)
    {
        const int pitch = PrintTile::kHeight + 6;
        const int room = listRoom(panel);
        const int height = printPart(panel, "tiles").getHeight();
        const int content = panel.tileCount() > 0 ? panel.tileCount() * pitch - 6 : 0;
        INFO("the list's window is " << height << " px high in a room of " << room << ", its " << panel.tileCount() << " tiles "
                                     << content);
        if (content <= room)
            CHECK(height == room);
        else
            CHECK(height == std::max(0, (room + 6) / pitch * pitch - 6));
    }

    // The parts of a component that show, each named, inside it, and none over another.
    void checkBesideEachOther(juce::Component& parent)
    {
        std::vector<juce::Component*> parts;
        for (auto* child : parent.getChildren())
            if (shows(*child))
                parts.push_back(child);
        REQUIRE_FALSE(parts.empty());
        for (std::size_t i = 0; i < parts.size(); ++i)
        {
            INFO("'" << parts[i]->getComponentID().toStdString() << "' at " << parts[i]->getBounds().toString().toStdString());
            CHECK(parts[i]->getComponentID().isNotEmpty());
            CHECK(parent.getLocalBounds().contains(parts[i]->getBounds()));
            for (std::size_t j = i + 1; j < parts.size(); ++j)
            {
                INFO("and '" << parts[j]->getComponentID().toStdString() << "' at " << parts[j]->getBounds().toString().toStdString());
                CHECK_FALSE(parts[i]->getBounds().intersects(parts[j]->getBounds()));
            }
        }
    }
}

TEST_CASE("print tab: the rows fit 664 x 240 without overlap", "[deck][editor][tabs]")
{
    const juce::ScopedJuceInitialiser_GUI juce;
    REQUIRE(style::fontsEmbedded());
    const OwnSettings settings;
    const test::deck::LogFolder logs("print-tab-rows-logs");
    Deck deck;
    Head head;
    head.playing = false;
    deck.prepare(head);
    auto editor = deck.openEditor();
    editor->selectTab(Tab::Print);
    PrintPanel& panel = editor->printPanel();

    // In the window the panel is the tab: from the tab's first row to the body's bottom, margin to margin.
    CHECK(PrintPanel::kMinHeight == 240);
    const juce::Rectangle<int> inTab = panel.getBounds();
    CHECK(inTab == juce::Rectangle<int>(kMargin, kTopBar + 8, kTabWidth, editor->bodyArea().getBottom() - (kTopBar + 8)));
    CHECK(inTab.getHeight() >= PrintPanel::kMinHeight);

    // Everything the tab shows at once: armed, with its sentence and a project; a file loaded with its key, LOCK and
    // its tempos; further speeds; a PRINT running, so Cancel and the progress show; the export's tile; and a print a
    // crash left in the folder.
    const juce::File work = test::deck::freshDirectory("print-tab-rows");
    const juce::File folder = work.getChildFile("beat");
    REQUIRE(folder.createDirectory().wasOk());
    const std::vector<float> leftover(static_cast<std::size_t>(2.0 * kRate), 0.0f);
    test::deck::writeWav(folder.getChildFile("beat 2026-12-09 1200 [140-150bpm +119c].partial.wav"), {leftover, leftover}, kRate,
                         testaudio::SampleFormat::Int24);
    const juce::File written = folder.getChildFile("beat 2026-12-13 0900 [140-150bpm +119c Am 8A].wav");
    REQUIRE(written.replaceWithText("a print"));

    PrintPanel::ServiceState printing;
    printing.source = loadedFile(work.getChildFile("beat export.wav"));
    printing.results = {printJob(PrintService::PrintResult::Status::Done, 150.0, written),
                        printJob(PrintService::PrintResult::Status::Running, 145.0),
                        printJob(PrintService::PrintResult::Status::Queued, 110.0)};
    printing.busy = true;
    printing.progress.job = 1;
    printing.progress.done = 40;
    printing.progress.total = 100;
    panel.showService(printing);
    panel.setFolderForDisplay(folder);
    view::Inputs in = printInputs();
    exportDone(in, folder.getChildFile("beat 2026-12-13 0855 [140-150bpm +119c].wav"));
    editor->showInputs(in);
    const view::View v = editor->currentView();
    REQUIRE_FALSE(v.printKeyNote.empty());
    REQUIRE_FALSE(v.printTempos.empty());

    const auto at = [&panel](const char* id) { return printPart(panel, id).getBounds(); };
    // A part shows, in a row that starts at `top` and is `rowHeight` high.
    const auto inRow = [&](const char* id, int top, int rowHeight) {
        INFO("'" << id << "' at " << at(id).toString().toStdString() << " in the row from " << top << ", " << rowHeight << " high");
        CHECK(shows(printPart(panel, id)));
        CHECK(at(id).getY() >= top);
        CHECK(at(id).getBottom() <= top + rowHeight);
    };
    const auto checkRows = [&](int height, bool fileLoaded, bool busy) {
        INFO("the panel at " << kTabWidth << " x " << height << (fileLoaded ? ", a file loaded" : ", no file"));
        panel.setSize(kTabWidth, height);
        checkBesideEachOther(panel);

        // The arm row, 32 px: PRINT ON EXPORT at the left, what an export writes, the project at the right.
        for (const char* id : {"arm", "arm.sentence", "project.caption", "project"})
            inRow(id, 0, 32);
        CHECK(at("arm").getX() == 0);
        CHECK(at("arm.sentence").getX() >= at("arm").getRight());
        CHECK(at("project.caption").getX() >= at("arm.sentence").getRight());
        CHECK(at("project").getX() >= at("project.caption").getRight());
        CHECK(at("project").getRight() == kTabWidth);

        // The drop zone, 44 px, margin to margin: the text or the loaded file's line, Browse, and PRINT at its right.
        const juce::Rectangle<int> zone = panel.dropZone();
        CHECK(zone.getX() == 0);
        CHECK(zone.getWidth() == kTabWidth);
        CHECK(zone.getHeight() == 44);
        CHECK(zone.getY() >= 32);
        CHECK(shows(printPart(panel, "source")) == fileLoaded);
        CHECK(shows(printPart(panel, "drop.text")) != fileLoaded);
        for (const char* id : {fileLoaded ? "source" : "drop.text", "browse", "print"})
        {
            INFO(id);
            CHECK(shows(printPart(panel, id)));
            CHECK(zone.contains(at(id)));
        }
        CHECK(at("browse").getX() >= at(fileLoaded ? "source" : "drop.text").getRight());
        CHECK(at("print").getX() >= at("browse").getRight());
        CHECK(at("print").getRight() >= zone.getRight() - 16);
        int next = zone.getBottom();

        // The key line, 18 px, and the tempos line, 16 px: there with a file that is analysed, and taking no room
        // without one.
        if (fileLoaded)
        {
            const int keyTop = at("key").getY();
            CHECK(keyTop >= next);
            for (const char* id : {"key", "lock", "key.note"})
                inRow(id, keyTop, 18);
            CHECK(at("key").getHeight() == 18);
            CHECK(at("lock").getX() >= at("key").getRight());
            CHECK(at("key.note").getX() >= at("lock").getRight());
            CHECK(at("tempos").getHeight() == 16);
            CHECK(at("tempos").getY() >= keyTop + 18);
            CHECK(at("tempos").getX() == at("key").getX());
            next = at("tempos").getBottom();
        }
        else
        {
            for (const char* id : {"key", "lock", "key.note", "tempos"})
            {
                INFO(id);
                CHECK_FALSE(shows(printPart(panel, id)));
            }
        }

        // The "PRINT at" row, 28 px: the total, the further speeds, then Cancel while a print runs and what it says.
        const int printAtTop = at("printAt").getY();
        CHECK(printAtTop >= next);
        CHECK(printAtTop <= next + 8);
        CHECK(at("printAt").getHeight() == 28);
        for (const char* id : {"printAt", "total", "and", "speeds"})
            inRow(id, printAtTop, 28);
        CHECK(at("printAt").getX() == 0);
        CHECK(at("total").getX() >= at("printAt").getRight());
        CHECK(at("and").getX() >= at("total").getRight());
        CHECK(at("speeds").getX() >= at("and").getRight());
        CHECK(shows(printPart(panel, "cancel")) == busy);
        if (busy)
        {
            inRow("cancel", printAtTop, 28);
            inRow("message", printAtTop, 28);
            CHECK(at("cancel").getX() >= at("speeds").getRight());
            CHECK(at("message").getX() >= at("cancel").getRight());
        }

        // The tiles have what is left, margin to margin, down to 8 px over the last two lines of 16 px at the panel's
        // bottom: the pre-fader line, then the folder with what a crash left in it at its right. That room is 40 px
        // at the least; the list's window in it is as high as the tiles that fit it whole.
        const juce::Rectangle<int> tiles = at("tiles");
        CHECK(tiles.getX() == 0);
        CHECK(tiles.getWidth() == kTabWidth);
        CHECK(tiles.getY() >= printAtTop + 28);
        CHECK(tiles.getY() <= printAtTop + 28 + 8);
        CHECK(listRoom(panel) >= 40);
        checkListWindow(panel);
        // The folder's line is 4 px over the panel's bottom (where the footer's line is).
        CHECK(at("preFader").getY() >= tiles.getBottom() + 8);
        CHECK(at("preFader").getHeight() == 16);
        CHECK(at("preFader").getX() == 0);
        CHECK(at("folder").getHeight() == 16);
        CHECK(at("folder").getX() == 0);
        CHECK(at("folder").getY() >= at("preFader").getBottom());
        CHECK(at("folder").getBottom() <= height);
        CHECK(at("folder").getBottom() >= height - 4);
        CHECK(at("folder").getBottom() == height - 4);
        CHECK(at("partials").getY() == at("folder").getY());
        CHECK(at("partials").getHeight() == 16);
        CHECK(at("partials").getX() >= at("folder").getRight());
        CHECK(at("partials").getRight() == kTabWidth);
        return tiles.getHeight();
    };
    const int tilesHeightAtSmallest = checkRows(PrintPanel::kMinHeight, true, true);
    const int tilesHeightWithFile = checkRows(inTab.getHeight(), true, true);
    CHECK(tilesHeightAtSmallest < tilesHeightWithFile);

    // What the rows say, each whole: the view-model's texts, the file's line, the progress, the leftover in red.
    CHECK(printLabel(panel, "arm.sentence").getText() == juce::String(v.exportShort));
    CHECK(printLabel(panel, "arm.sentence").getText() == "Your export also writes the 150.000 BPM print.");
    CHECK(colourOf(printLabel(panel, "arm.sentence")) == common::ui::tokens::steel);
    CHECK(panel.armButton().getButtonText() == editor->armOnSpeed().getButtonText());
    CHECK(panel.armButton().getToggleState());
    CHECK(&panel.armButton() == &printPart(panel, "arm"));
    CHECK(textOf(&printPart(panel, "project")) == "beat");
    // On macOS FL's window title is not read, so the field's tooltip says to type the name (6.8.5).
   #if JUCE_MAC
    CHECK(boxOf(printPart(panel, "project")).getTooltip()
          == "The project's name, for the prints' names and folder. Type it: on macOS it is not taken from FL's window yet");
   #else
    CHECK(boxOf(printPart(panel, "project")).getTooltip() == "The project's name, for the prints' names and folder");
   #endif
    CHECK(printLabel(panel, "source").getText() == "beat export.wav   " + factsOf(printing.source));
    CHECK(printLabel(panel, "key").getText() == juce::String(v.printKey));
    CHECK(printLabel(panel, "key.note").getText() == juce::String(v.printKeyNote));
    CHECK(printLabel(panel, "tempos").getText() == juce::String(v.printTempos));
    CHECK(printLabel(panel, "total").getText() == juce::String(v.printTotal));
    CHECK(textOf(&printPart(panel, "speeds")) == juce::String(v.printSpeeds));
    CHECK(printLabel(panel, "message").getText().startsWith("printing: 40 %"));
    CHECK(printLabel(panel, "preFader").getText() == juce::String(v.printPreFader));
    CHECK(panel.preFaderText() == juce::String(PrintService::kPreFaderLine));
    CHECK(printLabel(panel, "folder").getText().startsWith("folder "));
    CHECK(printLabel(panel, "folder").getText().endsWith(juce::String(view::bytesText(PrintService::folderBytes(folder)))));
    CHECK(printLabel(panel, "folder").getTooltip() == folder.getFullPathName());
    CHECK(printLabel(panel, "partials").getText().startsWith("incomplete: beat 2026-12-09 1200 [140-150bpm +119c].partial.wav"));
    CHECK(colourOf(printLabel(panel, "partials")) == common::ui::tokens::red);
    for (const char* id : {"arm.sentence", "source", "key", "key.note", "tempos", "printAt", "total", "and", "message", "preFader",
                           "folder", "partials", "project.caption"})
    {
        INFO(id << ": " << printLabel(panel, id).getText().toStdString() << " at " << at(id).toString().toStdString());
        CHECK(printLabel(panel, id).getText().isNotEmpty());
        CHECK(showsWhole(printLabel(panel, id)));
    }
    // PRINT waits while a print runs; Browse does not.
    CHECK_FALSE(printPart(panel, "print").isEnabled());
    CHECK(printPart(panel, "browse").isEnabled());
    // Pictured twice: with what a crash left in the folder, which is the test's own folder; and, as the other
    // pictures of this tab, with the folder the pictures name.
    snapshot(*editor, "09-print-leftover-in-folder-print");
    snapshot(*editor, "09-print-leftover-in-folder-print", 1.5f);
    panel.setFolderForDisplay(pictureFolder());
    editor->showInputs(in);
    CHECK(printLabel(panel, "partials").getText().isEmpty());
    snapshot(*editor, "09-print-file-loaded-printing-print");
    snapshot(*editor, "09-print-file-loaded-printing-print", 1.5f);

    // The longest sentence (not armed, with a speed) shows whole too, beside a project name of the longest kind.
    view::Inputs longest = in;
    longest.settings.printArmed = false;
    longest.status.printArmed = 0;
    longest.settings.projectName = juce::String::repeatedString("project name ", 5).substring(0, 64);
    REQUIRE(longest.settings.projectName.length() == 64);
    editor->showInputs(longest);
    CHECK(printLabel(panel, "arm.sentence").getText() == "FL's export stays at 140.000 BPM. Arm this to also get 150.000.");
    CHECK(showsWhole(printLabel(panel, "arm.sentence")));
    CHECK_FALSE(panel.armButton().getToggleState());
    CHECK(at("project").getWidth() == 150);
    checkRows(inTab.getHeight(), true, true);
    snapshot(*editor, "09-print-longest-sentence-print");
    snapshot(*editor, "09-print-longest-sentence-print", 1.5f);
    checkRows(PrintPanel::kMinHeight, true, true);
    panel.setFolderForDisplay(folder);
    editor->showInputs(in);
    CHECK(printLabel(panel, "partials").getText().isNotEmpty());

    // The project's field is as wide as its name, and at its widest while the name is typed, so a long name can be
    // read as it is typed. The rows fit then too.
    {
        const int aroundItsName = at("project").getWidth();
        CHECK(aroundItsName < 100);
        juce::Label& box = boxOf(printPart(panel, "project"));
        box.showEditor();
        REQUIRE(box.isBeingEdited());
        editor->showInputs(in);
        CHECK(at("project").getWidth() == 150);
        checkRows(inTab.getHeight(), true, true);
        box.hideEditor(true);
        REQUIRE_FALSE(box.isBeingEdited());
        editor->showInputs(in);
        CHECK(at("project").getWidth() == aroundItsName);
    }

    // The first pass of a 24-bit print, which measures its peak, says the most: whole, beside Cancel.
    {
        PrintPanel::ServiceState measuring = printing;
        measuring.progress.dryRun = true;
        panel.showService(measuring);
        editor->showInputs(in);
        CHECK(printLabel(panel, "message").getText() == "measuring the peak for 24-bit: 40 %  (2 of 3)");
        CHECK(showsWhole(printLabel(panel, "message")));
        checkRows(inTab.getHeight(), true, true);
        panel.showService(printing);
        editor->showInputs(in);
    }

    // The print done: Cancel goes, PRINT can be pressed again, and the message says what was written.
    PrintPanel::ServiceState done = printing;
    done.busy = false;
    done.progress = {};
    done.results[1] = printJob(PrintService::PrintResult::Status::Done, 145.0, written);
    done.results[2] = printJob(PrintService::PrintResult::Status::Done, 110.0, written);
    panel.showService(done);
    editor->showInputs(in);
    checkRows(inTab.getHeight(), true, false);
    CHECK(printPart(panel, "print").isEnabled());
    CHECK(printLabel(panel, "message").getText() == "3 prints written");
    CHECK(showsWhole(printLabel(panel, "message")));

    // No file loaded: the drop zone says what it takes, the key and tempos lines take no room, and the tiles have it.
    panel.showService({});
    view::Inputs noFile = in;
    noFile.printAnalysis = {};
    editor->showInputs(noFile);
    const int tilesHeightWithoutFile = checkRows(inTab.getHeight(), false, false);
    CHECK(tilesHeightWithoutFile >= tilesHeightWithFile + 18 + 16);
    checkRows(PrintPanel::kMinHeight, false, false);
    CHECK(printLabel(panel, "drop.text").getText() == "drop a WAV, AIFF, FLAC or MP3 here, or");
    CHECK(showsWhole(printLabel(panel, "drop.text")));
    CHECK_FALSE(printPart(panel, "print").isEnabled());
    CHECK(printPart(panel, "browse").isEnabled());
    CHECK(printLabel(panel, "message").getText().isEmpty());

    // A file dropped on the panel: the Print service reads it on its own thread, and the panel then shows its line
    // in the zone, with the file's path in the tooltip, and lets PRINT be pressed. Its key and tempos lines wait for
    // its analysis (the processor's timer starts it, and no timer runs here): until they say something they take no
    // room, and the list keeps it.
    panel.setBounds(inTab);
    const int tilesTopWithoutFile = at("tiles").getY();
    const juce::File dropped = work.getChildFile("dropped tone.wav");
    const std::vector<float> wave = test::deck::tone(static_cast<std::size_t>(2.0 * kRate), kRate, 220.0, 0.5);
    test::deck::writeWav(dropped, {wave, wave}, kRate, testaudio::SampleFormat::Int24);
    REQUIRE(panel.isInterestedInFileDrag({dropped.getFullPathName()}));
    CHECK_FALSE(panel.isInterestedInFileDrag({work.getChildFile("notes.txt").getFullPathName()}));
    panel.filesDropped({dropped.getFullPathName()}, 20, 60);
    REQUIRE(waitFor([&] { return deck.processor->printService().source().state == PrintService::SourceInfo::State::Ready; },
                    20000));
    editor->refresh();
    CHECK(shows(printPart(panel, "source")));
    CHECK_FALSE(shows(printPart(panel, "drop.text")));
    CHECK(printLabel(panel, "source").getText().startsWith("dropped tone.wav   0:02.000   48 kHz stereo   true peak "));
    CHECK(showsWhole(printLabel(panel, "source")));
    CHECK(printLabel(panel, "source").getTooltip() == dropped.getFullPathName());
    CHECK(panel.dropZone().contains(at("source")));
    CHECK(printPart(panel, "print").isEnabled());
    CHECK_FALSE(shows(printPart(panel, "cancel")));
    REQUIRE(editor->currentView().printKey.empty());
    REQUIRE(editor->currentView().printTempos.empty());
    CHECK_FALSE(shows(printPart(panel, "key")));
    CHECK_FALSE(shows(printPart(panel, "tempos")));
    CHECK(at("tiles").getY() == tilesTopWithoutFile);
    CHECK(panel.tileCount() == 0);
    checkBesideEachOther(panel);

    // The panel in the window is as it was.
    editor->resized();
    CHECK(panel.getBounds() == inTab);
}

TEST_CASE("print tab: six prints scroll and the newest is first", "[deck][editor][tabs]")
{
    using Status = PrintService::PrintResult::Status;
    const juce::ScopedJuceInitialiser_GUI juce;
    REQUIRE(style::fontsEmbedded());
    const OwnSettings settings;
    Deck deck;
    Head head;
    head.playing = false;
    deck.prepare(head);
    auto editor = deck.openEditor();
    editor->selectTab(Tab::Print);
    PrintPanel& panel = editor->printPanel();
    juce::Viewport& view = panel.tilesView();
    CHECK(&view == &printPart(panel, "tiles"));
    juce::Component* list = view.getViewedComponent();
    REQUIRE(list != nullptr);

    // Nothing printed and no export yet: no tile.
    const juce::File folder = test::deck::freshDirectory("print-tab-six").getChildFile("beat");
    REQUIRE(folder.createDirectory().wasOk());
    panel.setFolderForDisplay(pictureFolder());
    view::Inputs in = printInputs();
    editor->showInputs(in);
    CHECK(panel.tileCount() == 0);
    CHECK(tilesOf(panel).empty());
    CHECK_FALSE(view.canScrollVertically());

    // One PRINT at six speeds, each written. The service lists the jobs in the order asked and writes them in that
    // order, so the last is the newest.
    PrintPanel::ServiceState service;
    service.source = loadedFile(folder.getSiblingFile("beat export.wav"));
    for (const double bpm : {150.0, 145.0, 135.0, 130.0, 120.0, 110.0})
    {
        const juce::File file = folder.getChildFile("beat 2026-12-13 0900 [140-" + juce::String(juce::roundToInt(bpm)) + "bpm Am 8A].wav");
        REQUIRE(file.replaceWithText("a print"));
        service.results.push_back(printJob(Status::Done, bpm, file));
    }
    service.results[2].note = "24-bit would clip by 2.3 dB: trimmed by 2.3 dB (in the name)";
    panel.showService(service);
    editor->showInputs(in);
    CHECK(panel.tileCount() == 6);
    CHECK(tilesOf(panel).size() == 6);

    // With the last export's print: its tile first, then the six prints, the newest first.
    const juce::File exported = folder.getChildFile("beat 2026-12-13 0855 [140-150bpm +119c].wav");
    REQUIRE(exported.replaceWithText("an export print"));
    exportDone(in, exported);
    editor->showInputs(in);
    const view::View v = editor->currentView();
    REQUIRE(v.exportPrint.size() == 2);
    REQUIRE(panel.tileCount() == 7);
    auto tiles = tilesOf(panel);
    REQUIRE(tiles.size() == 7);
    CHECK(tiles[0]->getComponentID() == "tile.export");
    CHECK(tileLabel(*tiles[0], "name").getText() == juce::String(v.exportPrint[0].text));
    CHECK(tileLabel(*tiles[0], "detail").getText() == juce::String(v.exportPrint[1].text));
    CHECK(tileLabel(*tiles[0], "detail").getText() == "1:05.600, peak -3.2 dBFS");
    CHECK(panel.exportTileText() == juce::String(v.exportPrint[0].text) + "\n" + juce::String(v.exportPrint[1].text));
    for (std::size_t i = 0; i < 6; ++i)
    {
        const PrintService::PrintResult& job = service.results[5 - i];
        juce::Component& tile = *tiles[i + 1];
        INFO("tile " << i + 1 << ": " << job.file.getFileName().toStdString());
        CHECK(tile.getComponentID() == "tile.print");
        CHECK(tileLabel(tile, "name").getText() == job.file.getFileName());
        CHECK(tileLabel(tile, "name").getTooltip() == job.file.getFullPathName());
        CHECK(colourOf(tileLabel(tile, "name")) == common::ui::tokens::light);
        // Its length and its peak beside the source's own true peak (6.8.5).
        const juce::String detail = tileLabel(tile, "detail").getText();
        CHECK(detail.startsWith(juce::String(view::lengthText(static_cast<double>(job.frames) / job.sampleRate))));
        CHECK(detail.contains("peak " + juce::String(view::dbfsText(job.peak))));
        CHECK(detail.contains("(source -0.2)"));
        CHECK(colourOf(tileLabel(tile, "detail")) == common::ui::tokens::steel);
    }
    // The rule applied to a print is on its own tile, and on no other.
    CHECK(tileLabel(*tiles[4], "note").getText() == service.results[2].note);
    CHECK(tileLabel(*tiles[3], "note").getText().isEmpty());

    // Each tile: its name and its numbers whole, and, as the file is on disk, the drag tile, Show and Copy path in
    // one row with the note after them. The export's print has them as the others do.
    for (auto* tile : tiles)
    {
        INFO("the tile at " << tile->getBounds().toString().toStdString());
        checkBesideEachOther(*tile);
        CHECK(showsWhole(tileLabel(*tile, "name")));
        CHECK(showsWhole(tileLabel(*tile, "detail")));
        for (const char* id : {"drag", "show", "copy"})
        {
            INFO(id);
            CHECK(shows(tilePart(*tile, id)));
        }
        CHECK(tileLabel(*tile, "detail").getY() >= tileLabel(*tile, "name").getBottom());
        CHECK(tilePart(*tile, "drag").getY() >= tileLabel(*tile, "detail").getBottom());
        CHECK(tilePart(*tile, "show").getX() >= tilePart(*tile, "drag").getRight());
        CHECK(tilePart(*tile, "copy").getX() >= tilePart(*tile, "show").getRight());
        CHECK(tilePart(*tile, "show").getY() == tilePart(*tile, "drag").getY());
        CHECK(tilePart(*tile, "copy").getY() == tilePart(*tile, "drag").getY());
        auto* drag = dynamic_cast<DragTile*>(&tilePart(*tile, "drag"));
        REQUIRE(drag != nullptr);
        CHECK(drag->file().existsAsFile());
        // The file browser the tooltips name is the system's own.
       #if JUCE_MAC
        const juce::String fileBrowser = "Finder";
       #else
        const juce::String fileBrowser = "Explorer";
       #endif
        CHECK(drag->getTooltip() == "Drag the print to FL's Playlist, a sampler or " + fileBrowser);
        auto* show = dynamic_cast<juce::Button*>(&tilePart(*tile, "show"));
        REQUIRE(show != nullptr);
        CHECK(show->getTooltip() == "Show in " + fileBrowser);
    }
    CHECK(showsWhole(tileLabel(*tiles[4], "note")));
    CHECK(tileLabel(*tiles[4], "note").getX() >= tilePart(*tiles[4], "copy").getRight());
    CHECK(dynamic_cast<DragTile&>(tilePart(*tiles[0], "drag")).file() == exported);
    CHECK(dynamic_cast<DragTile&>(tilePart(*tiles[1], "drag")).file() == service.results[5].file);
    CHECK(dynamic_cast<DragTile&>(tilePart(*tiles[6], "drag")).file() == service.results[0].file);

    // The tiles are stacked from the top of the list, one under the other, all of one size.
    CHECK(tiles[0]->getY() == 0);
    for (std::size_t i = 0; i < tiles.size(); ++i)
    {
        INFO("tile " << i << " at " << tiles[i]->getBounds().toString().toStdString());
        CHECK(tiles[i]->getX() == 0);
        CHECK(tiles[i]->getWidth() == list->getWidth());
        CHECK(tiles[i]->getHeight() == tiles[0]->getHeight());
        CHECK(list->getLocalBounds().contains(tiles[i]->getBounds()));
        if (i > 0)
        {
            CHECK(tiles[i]->getY() >= tiles[i - 1]->getBottom());
            CHECK(tiles[i]->getY() <= tiles[i - 1]->getBottom() + 8);
        }
    }
    CHECK(tiles.back()->getBottom() == list->getHeight());

    // Seven tiles are more than the list's window holds: it scrolls, from the newest, and the tiles keep clear of
    // the scroll bar.
    CHECK(list->getHeight() > view.getViewHeight());
    CHECK(view.canScrollVertically());
    CHECK(view.getVerticalScrollBar().isVisible());
    CHECK_FALSE(view.getHorizontalScrollBar().isVisible());
    CHECK(view.getViewPositionY() == 0);
    CHECK(list->getWidth() <= view.getViewWidth());
    CHECK(list->getWidth() >= kTabWidth - 16);
    // The wheel moves it; at its end the oldest print shows whole.
    juce::MouseWheelDetails wheel;
    wheel.deltaX = 0.0f;
    wheel.deltaY = -0.25f;
    wheel.isReversed = false;
    wheel.isSmooth = false;
    wheel.isInertial = false;
    view.mouseWheelMove(pressAt(view, view.getLocalBounds().getCentre()), wheel);
    CHECK(view.getViewPositionY() > 0);
    view.setViewPosition(0, list->getHeight());
    CHECK(view.getViewPositionY() == list->getHeight() - view.getViewHeight());
    CHECK(tiles[6]->getBottom() <= view.getViewPositionY() + view.getViewHeight());
    CHECK(tiles[6]->getY() >= view.getViewPositionY());
    snapshot(*editor, "10-print-six-prints-scrolled-print");
    snapshot(*editor, "10-print-six-prints-scrolled-print", 1.5f);
    view.setViewPosition(0, 0);
    snapshot(*editor, "10-print-six-prints-print");
    snapshot(*editor, "10-print-six-prints-print", 1.5f);
    // The print the 24-bit rule was applied to (8.8: "24-bit would clip by 2.3 dB"), brought into the window.
    view.setViewPosition(0, tiles[4]->getY());
    CHECK(view.getViewArea().contains(tiles[4]->getBounds()));
    snapshot(*editor, "10-print-six-prints-clip-note-print");
    snapshot(*editor, "10-print-six-prints-clip-note-print", 1.5f);
    view.setViewPosition(0, 0);

    // The same list while nothing else changes: where the user scrolled it stays.
    view.setViewPosition(0, 30);
    editor->showInputs(in);
    CHECK(view.getViewPositionY() == 30);

    // A new PRINT: its jobs are the list, which is back at its top. A job that is not a file says what it is and has
    // nothing to drag: queued, running, refused (red), failed (red), cancelled.
    PrintPanel::ServiceState next = service;
    next.results = {printJob(Status::Done, 150.0, service.results[0].file), printJob(Status::Refused, 140.0),
                    printJob(Status::Failed, 135.0), printJob(Status::Cancelled, 130.0), printJob(Status::Running, 120.0),
                    printJob(Status::Queued, 110.0)};
    next.results[1].message = "nothing to print at 1.00x";
    next.results[2].message = "the disk is full";
    next.busy = true;
    next.progress.job = 4;
    next.progress.done = 1;
    next.progress.total = 4;
    panel.showService(next);
    editor->showInputs(in);
    CHECK(view.getViewPositionY() == 0);
    REQUIRE(panel.tileCount() == 7);
    tiles = tilesOf(panel);
    REQUIRE(tiles.size() == 7);
    struct Expected
    {
        double bpm;
        const char* detail;
        juce::Colour name;
    };
    const Expected expected[] = {{110.0, "queued", common::ui::tokens::steel},
                                 {120.0, "printing ...", common::ui::tokens::silver},
                                 {130.0, "cancelled", common::ui::tokens::steel},
                                 {135.0, "failed: the disk is full", common::ui::tokens::red},
                                 {140.0, "nothing to print at 1.00x", common::ui::tokens::red}};
    for (std::size_t i = 0; i < 5; ++i)
    {
        juce::Component& tile = *tiles[i + 1];
        INFO("tile " << i + 1 << ": " << expected[i].detail);
        CHECK(tileLabel(tile, "name").getText() == speedName(expected[i].bpm));
        CHECK(colourOf(tileLabel(tile, "name")) == expected[i].name);
        CHECK(tileLabel(tile, "detail").getText() == expected[i].detail);
        CHECK(showsWhole(tileLabel(tile, "name")));
        CHECK(showsWhole(tileLabel(tile, "detail")));
        for (const char* id : {"drag", "show", "copy"})
            CHECK_FALSE(shows(tilePart(tile, id)));
        CHECK(tile.getHeight() == tiles[0]->getHeight());
    }
    CHECK(tileLabel(*tiles[6], "name").getText() == service.results[0].file.getFileName());
    CHECK(shows(tilePart(*tiles[6], "drag")));
    CHECK(printLabel(panel, "message").getText().startsWith("printing: 25 %"));

    // The print going on is the same list: a job is written and the next starts, and the list stays where the
    // user scrolled it.
    view.setViewPosition(0, 40);
    REQUIRE(view.getViewPositionY() == 40);
    next.results[4] = printJob(Status::Done, 120.0, service.results[4].file);
    next.results[5].status = Status::Running;
    next.progress.job = 5;
    panel.showService(next);
    editor->showInputs(in);
    CHECK(view.getViewPositionY() == 40);
    tiles = tilesOf(panel);
    REQUIRE(tiles.size() == 7);
    CHECK(tileLabel(*tiles[1], "detail").getText() == "printing ...");
    CHECK(tileLabel(*tiles[2], "name").getText() == service.results[4].file.getFileName());
    CHECK(shows(tilePart(*tiles[2], "drag")));
    CHECK(printLabel(panel, "message").getText().startsWith("printing: 25 %  (6 of 6)"));
    view.setViewPosition(0, 0);

    // PRINT INCOMPLETE (8.8) on the export's tile: red, its file and size under it, its notes after them, and
    // nothing to drag while the file is not there. Every line is in the tile's text.
    view::Inputs incomplete = in;
    {
        auto& e = incomplete.exportPrint;
        e = {};
        e.status = PrintService::ExportResult::Status::Incomplete;
        e.file = folder.getChildFile("beat 2026-12-12 1412 [140-150bpm +119c].wav");
        e.message = "PRINT INCOMPLETE: 1.71 s missing at bar 9 (a jump in the PPQ)";
        e.frames = static_cast<std::int64_t>(160.0 * kRate);
        e.sampleRate = 48000;
        e.peak = 0.93;
        e.notes.add("Speed moved during the export at bar 17; this print is at +119.44 c");
        e.notes.add("head not trimmed");
    }
    editor->showInputs(incomplete);
    const view::View broken = editor->currentView();
    REQUIRE(broken.exportPrint.size() == 4);
    REQUIRE(broken.exportPrint[0].tone == Tone::Warning);
    tiles = tilesOf(panel);
    REQUIRE(tiles.size() == 7);
    juce::Component& exportTile = *tiles[0];
    CHECK(exportTile.getComponentID() == "tile.export");
    CHECK(tileLabel(exportTile, "name").getText() == "PRINT INCOMPLETE: 1.71 s missing at bar 9 (a jump in the PPQ)");
    CHECK(colourOf(tileLabel(exportTile, "name")) == common::ui::tokens::red);
    CHECK(showsWhole(tileLabel(exportTile, "name")));
    CHECK(tileLabel(exportTile, "detail").getText() == juce::String(broken.exportPrint[1].text));
    CHECK(tileLabel(exportTile, "detail").getText().startsWith("beat 2026-12-12 1412 [140-150bpm +119c].wav"));
    CHECK(showsWhole(tileLabel(exportTile, "detail")));
    CHECK(tileLabel(exportTile, "note").getText().contains(juce::String(broken.exportPrint[2].text)));
    CHECK(tileLabel(exportTile, "note").getText().contains("head not trimmed"));
    CHECK(tileLabel(exportTile, "note").getTooltip().contains(juce::String(broken.exportPrint[2].text)));
    CHECK(tileLabel(exportTile, "note").getTooltip().contains("head not trimmed"));
    CHECK(showsWhole(tileLabel(exportTile, "note")));
    for (const char* id : {"drag", "show", "copy"})
        CHECK_FALSE(shows(tilePart(exportTile, id)));
    juce::StringArray all;
    for (const auto& line : broken.exportPrint)
        all.add(line.text);
    CHECK(panel.exportTileText() == all.joinIntoString("\n"));
    CHECK(panel.exportTileText().contains("PRINT INCOMPLETE: 1.71 s missing at bar 9"));
    snapshot(*editor, "11-print-incomplete-and-jobs-print");
    snapshot(*editor, "11-print-incomplete-and-jobs-print", 1.5f);

    // The incomplete print is a file all the same once the folder is read again: marked as it was, and there to
    // drag, show and copy, with its notes after the buttons, on two lines where one is too short for them.
    REQUIRE(incomplete.exportPrint.file.replaceWithText("an incomplete print"));
    panel.setFolderForDisplay(pictureFolder());  // the panel looks at its prints again
    editor->showInputs(incomplete);
    tiles = tilesOf(panel);
    REQUIRE(tiles.size() == 7);
    {
        juce::Component& marked = *tiles[0];
        CHECK(marked.getComponentID() == "tile.export");
        CHECK(colourOf(tileLabel(marked, "name")) == common::ui::tokens::red);
        for (const char* id : {"drag", "show", "copy"})
        {
            INFO(id);
            CHECK(shows(tilePart(marked, id)));
        }
        CHECK(dynamic_cast<DragTile&>(tilePart(marked, "drag")).file() == incomplete.exportPrint.file);
        checkBesideEachOther(marked);
        CHECK(tileLabel(marked, "note").getX() >= tilePart(marked, "copy").getRight());
        CHECK(tileLabel(marked, "note").getText().contains("head not trimmed"));
        CHECK(showsWhole(tileLabel(marked, "note")));
        CHECK(marked.getHeight() == tiles[1]->getHeight());
    }
    snapshot(*editor, "11-print-incomplete-on-disk-print");
    snapshot(*editor, "11-print-incomplete-on-disk-print", 1.5f);

    // While an export is being captured there is nothing to drag yet, even with its provisional file on disk: that
    // file is written again if the export goes on.
    view::Inputs capturing = in;
    {
        auto& e = capturing.exportPrint;
        e = {};
        e.status = PrintService::ExportResult::Status::Capturing;
        e.provisional = true;
        e.file = exported;
        e.frames = 3148800;
        e.sampleRate = 48000;
        e.peak = 0.69;
    }
    REQUIRE(exported.existsAsFile());
    editor->showInputs(capturing);
    tiles = tilesOf(panel);
    REQUIRE(tiles.size() == 7);
    CHECK(tiles[0]->getComponentID() == "tile.export");
    CHECK(tileLabel(*tiles[0], "name").getText() == "export print, provisional: " + exported.getFileName());
    for (const char* id : {"drag", "show", "copy"})
        CHECK_FALSE(shows(tilePart(*tiles[0], id)));

    // The export's tile alone, as the drawing has it; then nothing at all.
    panel.showService({});
    view::Inputs drawing = tapeLoop();
    drawing.printAnalysis = {};
    exportDone(drawing, exported);
    editor->showInputs(drawing);
    CHECK(panel.tileCount() == 1);
    tiles = tilesOf(panel);
    REQUIRE(tiles.size() == 1);
    CHECK(tiles[0]->getComponentID() == "tile.export");
    CHECK(tiles[0]->getWidth() == kTabWidth);
    CHECK_FALSE(view.canScrollVertically());
    snapshot(*editor, "12-print-export-tile-print");
    snapshot(*editor, "12-print-export-tile-print", 1.5f);
    drawing.exportPrint = {};
    editor->showInputs(drawing);
    CHECK(panel.tileCount() == 0);
    CHECK(tilesOf(panel).empty());
    CHECK(panel.exportTileText().isEmpty());
}

TEST_CASE("print tab: a 120-character name is elided and whole in the tooltip", "[deck][editor][tabs]")
{
    using Status = PrintService::PrintResult::Status;
    const juce::ScopedJuceInitialiser_GUI juce;
    REQUIRE(style::fontsEmbedded());
    const OwnSettings settings;
    Deck deck;
    Head head;
    head.playing = false;
    deck.prepare(head);
    auto editor = deck.openEditor();
    editor->selectTab(Tab::Print);
    PrintPanel& panel = editor->printPanel();

    // Names of 120 characters, as a session's name with its take, tempos and key makes them. Nothing is on disk: the
    // panel reads no file.
    const juce::String sourceName = "summer tape session, every stem bounced twice, the take with the good vocal, "
                                    "the final master v7 at 140 BPM, A minor.wav";
    const juce::String printName = "summer tape session 2026-12-13 0900, every stem bounced twice, the take with the "
                                   "good vocal [140-150bpm +119c Am 8A].wav";
    const juce::String exportName = "summer tape session 2026-12-13 0855, every stem bounced twice, the export of the "
                                    "whole song [140-150bpm +119c Am 8A].wav";
    REQUIRE(sourceName.length() == 120);
    REQUIRE(printName.length() == 120);
    REQUIRE(exportName.length() == 120);
    const juce::File folder(spool::test::deck::platformPath("C:\\Prints\\summer tape session"));
    PrintPanel::ServiceState service;
    service.source = loadedFile(folder.getChildFile(sourceName));
    service.results = {printJob(Status::Done, 150.0, folder.getChildFile(printName))};
    panel.showService(service);
    panel.setFolderForDisplay(juce::File(spool::test::deck::platformPath(
        "C:\\Users\\someone with a long name\\Documents\\Music projects of the year\\Spool\\"
        "Prints\\summer tape session, every stem bounced twice, and their alternates")));
    view::Inputs in = printInputs();
    exportDone(in, folder.getChildFile(exportName));
    editor->showInputs(in);

    // A name cut in its middle: shorter, "..." where the middle was, its start and its end kept.
    const auto cutInTheMiddle = [](const juce::String& shown, const juce::String& whole) {
        INFO("shown: " << shown.toStdString());
        CHECK(shown.length() < whole.length());
        const int dots = shown.indexOf("...");
        REQUIRE(dots > 0);
        const juce::String start = shown.substring(0, dots);
        const juce::String end = shown.substring(dots + 3);
        CHECK(start.length() >= 8);
        CHECK(end.length() >= 8);
        CHECK(whole.startsWith(start));
        CHECK(whole.endsWith(end));
    };
    // What is cut is only what does not fit: the text left fills its label.
    const auto fillsItsLabel = [](const juce::Label& label) {
        const float width = juce::GlyphArrangement::getStringWidth(label.getFont(), label.getText());
        INFO(label.getText().toStdString() << ": " << width << " px in " << label.getWidth());
        CHECK(width <= static_cast<float>(label.getWidth()));
        CHECK(width >= static_cast<float>(label.getWidth()) - 24.0f);
    };

    // The loaded file's line in the drop zone: the name cut, what follows it kept, the whole name in the tooltip.
    juce::Label& line = printLabel(panel, "source");
    const juce::String facts = "   " + factsOf(service.source);
    REQUIRE(line.getText().endsWith(facts));
    cutInTheMiddle(line.getText().dropLastCharacters(facts.length()), sourceName);
    CHECK(showsWhole(line));
    fillsItsLabel(line);
    CHECK(line.getTooltip() == sourceName);
    CHECK(panel.dropZone().contains(line.getBounds()));
    CHECK(line.getRight() <= printPart(panel, "browse").getX());

    // The print's tile, and the export's: the name cut, whole in the tooltip.
    auto tiles = tilesOf(panel);
    REQUIRE(tiles.size() == 2);
    {
        juce::Label& name = tileLabel(*tiles[1], "name");
        cutInTheMiddle(name.getText(), printName);
        CHECK(name.getText().endsWith("8A].wav"));
        CHECK(showsWhole(name));
        fillsItsLabel(name);
        CHECK(name.getTooltip() == printName);
        CHECK(tiles[1]->getLocalBounds().contains(name.getBounds()));
        const juce::String exportLine = "export print: " + exportName;
        REQUIRE(juce::String(editor->currentView().exportPrint[0].text) == exportLine);
        juce::Label& exported = tileLabel(*tiles[0], "name");
        cutInTheMiddle(exported.getText(), exportLine);
        CHECK(exported.getText().startsWith("export print: summer"));
        CHECK(showsWhole(exported));
        fillsItsLabel(exported);
        CHECK(exported.getTooltip() == exportLine);
        CHECK(panel.exportTileText().contains(exportName));
        // Neither print is on disk here: nothing to drag, show or copy.
        for (auto* tile : tiles)
            for (const char* id : {"drag", "show", "copy"})
                CHECK_FALSE(shows(tilePart(*tile, id)));
    }

    // The export's print left incomplete: the tile's second line is the file with its length and its peak. The name
    // is cut in its middle there too, what follows it stays whole, and the tooltip has the whole line.
    {
        view::Inputs broken = in;
        broken.exportPrint.status = PrintService::ExportResult::Status::Incomplete;
        broken.exportPrint.message = "PRINT INCOMPLETE: 0.42 s missing at bar 17";
        editor->showInputs(broken);
        REQUIRE(editor->currentView().exportPrint.size() >= 2);
        const juce::String whole = editor->currentView().exportPrint[1].text;
        const juce::String size = " (1:05.600, peak -3.2 dBFS)";
        REQUIRE(whole == exportName + size);
        tiles = tilesOf(panel);
        REQUIRE(tiles.size() == 2);
        juce::Label& detail = tileLabel(*tiles[0], "detail");
        INFO("the detail: " << detail.getText().toStdString());
        REQUIRE(detail.getText().endsWith(size));
        cutInTheMiddle(detail.getText().dropLastCharacters(size.length()), exportName);
        CHECK(detail.getText().startsWith("summer tape session"));
        CHECK(showsWhole(detail));
        fillsItsLabel(detail);
        CHECK(detail.getTooltip() == whole);
        CHECK(tiles[0]->getLocalBounds().contains(detail.getBounds()));
        CHECK(tileLabel(*tiles[0], "name").getText() == "PRINT INCOMPLETE: 0.42 s missing at bar 17");
        CHECK(panel.exportTileText().contains(whole));
        snapshot(*editor, "13-print-long-name-incomplete-print");
        snapshot(*editor, "13-print-long-name-incomplete-print", 1.5f);
        editor->showInputs(in);
        tiles = tilesOf(panel);
        REQUIRE(tiles.size() == 2);
    }

    // The folder's line: the path cut, its size kept, the whole path in the tooltip.
    {
        juce::Label& folderLine = printLabel(panel, "folder");
        CHECK(folderLine.getText().startsWith("folder " + spool::test::deck::platformPath("C:\\Users")));
        CHECK(folderLine.getText().contains("..."));
        CHECK(folderLine.getText().endsWith("   0 B"));
        CHECK(showsWhole(folderLine));
        CHECK(folderLine.getTooltip().startsWith(spool::test::deck::platformPath("C:\\Users\\someone with a long name\\Documents")));
        CHECK(folderLine.getTooltip().endsWith("every stem bounced twice, and their alternates"));
    }
    checkBesideEachOther(panel);
    snapshot(*editor, "13-print-long-names-print");
    snapshot(*editor, "13-print-long-names-print", 1.5f);

    // Names that fit are left as they are, each with its file's path in the tooltip.
    const juce::File shortPrint = folder.getChildFile("beat 2026-12-13 0900 [140-150bpm +119c Am 8A].wav");
    service.source = loadedFile(folder.getChildFile("beat export.wav"));
    service.results = {printJob(Status::Done, 150.0, shortPrint)};
    panel.showService(service);
    panel.setFolderForDisplay(juce::File(spool::test::deck::platformPath("C:\\Prints\\beat")));
    editor->showInputs(in);
    CHECK(line.getText() == "beat export.wav" + facts);
    CHECK(line.getTooltip() == folder.getChildFile("beat export.wav").getFullPathName());
    tiles = tilesOf(panel);
    REQUIRE(tiles.size() == 2);
    CHECK(tileLabel(*tiles[1], "name").getText() == shortPrint.getFileName());
    CHECK(tileLabel(*tiles[1], "name").getTooltip() == shortPrint.getFullPathName());
    CHECK(printLabel(panel, "folder").getText() == "folder " + spool::test::deck::platformPath("C:\\Prints\\beat") + "   0 B");
    CHECK(printLabel(panel, "folder").getTooltip() == spool::test::deck::platformPath("C:\\Prints\\beat"));
}

TEST_CASE("print tab: the role and the format live on Settings and still work", "[deck][editor][tabs]")
{
    const juce::ScopedJuceInitialiser_GUI juce;
    REQUIRE(style::fontsEmbedded());
    const OwnSettings settings;
    Deck deck;
    Head head;
    head.playing = false;
    deck.prepare(head);
    auto editor = deck.openEditor();
    processOneBlock(*deck.processor);
    editor->refresh();
    PrintPanel& panel = editor->printPanel();

    // The panel's own controls, but parts of the window now, with their home on Settings.
    common::ui::ChoiceButtons& role = panel.roleControl();
    juce::TextButton& format = panel.formatControl();
    CHECK(role.getParentComponent() == editor.get());
    CHECK(format.getParentComponent() == editor.get());
    CHECK(&partOn(*editor, Tab::Settings, "print.role") == &role);
    CHECK(&partOn(*editor, Tab::Settings, "print.format") == &format);
    CHECK(withId(editor->controlsOn(Tab::Print), "print.role") == nullptr);
    CHECK(withId(editor->controlsOn(Tab::Print), "print.format") == nullptr);
    for (auto* child : panel.getChildren())
    {
        CHECK(child != &role);
        CHECK(child != &format);
        CHECK(dynamic_cast<common::ui::ChoiceButtons*>(child) == nullptr);
    }

    // They show on Settings and not on Print: one row over both columns, under the range, the tab's last, the role
    // where the row's controls start and the format after it, each button as wide as its words.
    editor->selectTab(Tab::Print);
    CHECK_FALSE(onShow(*editor, role));
    CHECK_FALSE(onShow(*editor, format));
    editor->selectTab(Tab::Settings);
    CHECK(onShow(*editor, role));
    CHECK(onShow(*editor, format));
    const int rowTop = kTopBar + 8 + 7 * 30;
    const auto checkRow = [&] {
        INFO("the role at " << role.getBounds().toString().toStdString() << ", the format at "
                            << format.getBounds().toString().toStdString());
        for (const juce::Component* part : {static_cast<const juce::Component*>(&role), static_cast<const juce::Component*>(&format)})
        {
            CHECK(part->getY() >= rowTop);
            CHECK(part->getBottom() <= rowTop + 30);
            CHECK(editor->bodyArea().contains(part->getBounds()));
        }
        CHECK(role.getX() == kMargin + 84);
        CHECK(role.getWidth() >= role.idealWidth());
        CHECK(format.getX() > role.getRight());
        CHECK(format.getRight() <= 720 - kMargin);
        const float words = juce::GlyphArrangement::getStringWidth(common::ui::font(12.5f, true), format.getButtonText());
        CHECK(static_cast<float>(format.getWidth()) >= words + 20.0f);
        CHECK(static_cast<float>(format.getWidth()) <= words + 36.0f);
        CHECK(partOn(*editor, Tab::Settings, "ranges").getBottom() <= role.getY());
        // Nothing of the tab is under the row (a footer with more to say than its status row would hide it): the
        // latency is in the range's row over it, and the version ends this one, after the format.
        for (const juce::Component* part : shownOn(*editor, Tab::Settings))
        {
            INFO(describe(*editor, *part));
            CHECK(part->getBottom() <= rowTop + 30);
        }
        CHECK(partOn(*editor, Tab::Settings, "latency").getBottom() <= role.getY());
        const juce::Component& version = partOn(*editor, Tab::Settings, "version");
        CHECK(version.getY() >= rowTop);
        CHECK(version.getX() >= format.getRight());
    };
    checkRow();
    // The row's heading, "PRINT", is one of the tab's 84 px headings at the left margin; "PRINTS FOR", a heading
    // too, says what the format button is.
    int headings = 0;
    int captions = 0;
    for (auto* part : editor->controlsOn(Tab::Settings))
        if (auto* caption = dynamic_cast<common::ui::Caption*>(part); caption != nullptr && caption->getY() == rowTop)
        {
            INFO("caption '" << caption->getText().toStdString() << "' at " << caption->getBounds().toString().toStdString());
            CHECK(onShow(*editor, *caption));
            CHECK(showsWhole(*caption));
            if (caption->getText() == "PRINT")
            {
                ++headings;
                CHECK(caption->getBounds() == juce::Rectangle<int>(kMargin, rowTop, 84, 30));
            }
            if (caption->getText() == "PRINTS FOR")
            {
                ++captions;
                CHECK(caption->getX() >= role.getRight());
                CHECK(caption->getRight() <= format.getX());
            }
        }
    CHECK(headings == 1);
    CHECK(captions == 1);

    // The role drives the processor, and the view says it back.
    const auto stored = [&] { return deck.processor->settings(); };
    REQUIRE(stored().exportRole == ExportRole::Master);
    CHECK(role.selected() == 0);
    pillOf(role, 1).onClick();
    CHECK(stored().exportRole == ExportRole::Effect);
    CHECK(role.selected() == 1);
    CHECK(editor->currentView().exportRole == ExportRole::Effect);
    pillOf(role, 0).onClick();
    CHECK(stored().exportRole == ExportRole::Master);
    CHECK(role.selected() == 0);
    // A state the window is shown: the role is lit from it.
    view::Inputs effect = tapeLoop();
    effect.settings.exportRole = ExportRole::Effect;
    editor->showInputs(effect);
    CHECK(role.selected() == 1);
    editor->refresh();
    CHECK(role.selected() == 0);

    // The format's button says the format and asks the question again when pressed.
    CHECK(format.getButtonText() == panel.formatText());
    CHECK(format.getButtonText().isNotEmpty());
    REQUIRE(format.onClick != nullptr);
    format.onClick();
    REQUIRE(editor->questionBox().isAsking());
    CHECK(editor->questionBox().question() == PrintService::kFormatQuestion);
#if SPOOL_TEST_FEATURES
    // The test's own settings file (development builds) starts at 24-bit with overs trimmed. Answered "mixing": the
    // button says so, as wide as its new words, still in its row.
    const auto choice = [&] { return deck.processor->printService().formatChoice(); };
    REQUIRE(choice().has_value());
    CHECK(choice()->format == print::SampleFormat::Int24);
    editor->questionBox().answer(1);
    CHECK_FALSE(editor->questionBox().isAsking());
    REQUIRE(choice().has_value());
    CHECK(choice()->format == print::SampleFormat::Float32);
    editor->refresh();
    CHECK(format.getButtonText() == PrintService::kFormatFloatAnswer);
    checkRow();
    // 24-bit asks its overs rule next; the button then says both, the longest it gets.
    format.onClick();
    REQUIRE(editor->questionBox().isAsking());
    editor->questionBox().answer(0);
    REQUIRE(editor->questionBox().isAsking());
    CHECK(editor->questionBox().question() == PrintService::kOversQuestion);
    editor->questionBox().answer(1);
    CHECK_FALSE(editor->questionBox().isAsking());
    REQUIRE(choice().has_value());
    CHECK(choice()->format == print::SampleFormat::Int24);
    CHECK(choice()->overs == print::OversRule::Float);
    editor->refresh();
    CHECK(format.getButtonText() == juce::String(PrintService::kFormatInt24Answer) + ", overs as float");
    checkRow();
    // The question asked from Settings and cancelled changes nothing.
    format.onClick();
    REQUIRE(editor->questionBox().isAsking());
#endif
    editor->questionBox().answer(-1);
    CHECK_FALSE(editor->questionBox().isAsking());
    CHECK(format.getButtonText() == panel.formatText());
    snapshot(*editor, "14-settings-print-row-settings");
    snapshot(*editor, "14-settings-print-row-settings", 1.5f);

    // The window closed and opened again: the two are on Settings again, once each.
    editor.reset();
    editor = deck.openEditor();
    editor->selectTab(Tab::Settings);
    CHECK(onShow(*editor, editor->printPanel().roleControl()));
    CHECK(onShow(*editor, editor->printPanel().formatControl()));
    CHECK(editor->printPanel().roleControl().getParentComponent() == editor.get());
}

//==================================================================================================
// A footer with more to say than its status row, and the tabs under it; the Settings tab's grid.

namespace
{
    // The parts under `part` that draw something: every one that holds no other, and a list that scrolls as one part
    // (it clips its own rows). Hidden and empty ones are left out.
    void drawnParts(juce::Component& part, std::vector<juce::Component*>& out)
    {
        if (!part.isVisible() || part.getBounds().isEmpty())
            return;
        bool holds = false;
        if (dynamic_cast<juce::Viewport*>(&part) == nullptr)
            for (auto* child : part.getChildren())
                holds = holds || (child->isVisible() && !child->getBounds().isEmpty());
        if (!holds)
        {
            out.push_back(&part);
            return;
        }
        for (auto* child : part.getChildren())
            drawnParts(*child, out);
    }

    // What a tab draws, down to its leaves. A label that says nothing draws nothing.
    std::vector<juce::Component*> drawnOn(Editor& editor, Tab tab)
    {
        std::vector<juce::Component*> all;
        for (auto* part : editor.controlsOn(tab))
            if (onShow(editor, *part))
                drawnParts(*part, all);
        std::vector<juce::Component*> drawn;
        for (auto* part : all)
            if (auto* label = dynamic_cast<juce::Label*>(part); label == nullptr || label->getText().isNotEmpty())
                drawn.push_back(part);
        return drawn;
    }

    std::string placeOf(const Editor& editor, const juce::Component& part)
    {
        std::string what = part.getComponentID().toStdString();
        if (auto* label = dynamic_cast<const juce::Label*>(&part))
            what += " \"" + label->getText().toStdString() + "\"";
        else if (auto* button = dynamic_cast<const juce::Button*>(&part))
            what += " [" + button->getButtonText().toStdString() + "]";
        return what + " at " + inWindow(editor, part).toString().toStdString();
    }

    // A text at its own width in its label: not squeezed, not cut.
    bool atItsWidth(const juce::Label& label)
    {
        const float width = juce::GlyphArrangement::getStringWidth(label.getFont(), label.getText());
        return width <= static_cast<float>(label.getBorderSize().subtractedFrom(label.getLocalBounds()).getWidth());
    }
}

TEST_CASE("footer: in everyday states nothing a tab shows is under it", "[deck][editor][tabs]")
{
    // The footer is as tall as it needs (docs/design/deck-layout.md), and in everyday states that is more than its
    // status row: stopped or starved TAPE and FL at the new tempo put the guide under the badge, a reopened TAPE save
    // has its own guide there, the standing export warning and PRINT INCOMPLETE add a line each. None of that may
    // hide what a tab shows. The Print tab fills its tab, so its list of tiles gives the footer the room and the
    // pre-fader line and the folder stay in view; the other tabs end above the footer.
    using Status = PrintService::PrintResult::Status;
    const juce::ScopedJuceInitialiser_GUI juce;
    REQUIRE(style::fontsEmbedded());
    const OwnSettings settings;
    const test::deck::LogFolder logs("footer-everyday-logs");
    Deck deck;
    Head head;
    head.playing = false;
    deck.prepare(head);
    auto editor = deck.openEditor();
    PrintPanel& panel = editor->printPanel();
    StatusFooter& footer = editor->footer();

    // The Print tab with all its last lines can say: a folder with a print a crash left in it.
    const juce::File work = test::deck::freshDirectory("footer-everyday");
    const juce::File folder = work.getChildFile("beat");
    REQUIRE(folder.createDirectory().wasOk());
    const std::vector<float> leftover(static_cast<std::size_t>(2.0 * kRate), 0.0f);
    test::deck::writeWav(folder.getChildFile("beat 2026-12-09 1200 [140-150bpm +119c].partial.wav"), {leftover, leftover}, kRate,
                         testaudio::SampleFormat::Int24);
    panel.setFolderForDisplay(folder);
    // Without a file, and with one loaded and printed twice (its key and tempos take two more lines).
    const PrintPanel::ServiceState noFile{};
    PrintPanel::ServiceState withFile;
    withFile.source = loadedFile(work.getChildFile("beat export.wav"));
    withFile.results = {printJob(Status::Done, 150.0, folder.getChildFile("beat 2026-12-13 0900 [140-150bpm +119c Am 8A].wav")),
                        printJob(Status::Done, 145.0, folder.getChildFile("beat 2026-12-13 0900 [140-145bpm +61c Am 8A].wav"))};
    const auto withAnalysis = [](view::Inputs in) {
        in.printAnalysis = printInputs().printAnalysis;
        return in;
    };

    struct State
    {
        const char* name;
        view::Inputs in;
    };
    std::vector<State> states;
    states.push_back({"TAPE stopped", tapeAt(140.0, 150.0, EngineState::Stopped)});
    {
        view::Inputs starved = tapeAt(140.0, 150.0, EngineState::Starved);
        starved.status.block.playedRate = 1.0;
        states.push_back({"TAPE starved", starved});
    }
    states.push_back({"reopened from a TAPE save", reopened()});
    states.push_back({"THRU with FL at the new tempo", newTempoThru()});
    {
        view::Inputs warned = tapeLoop();
        standingWarning(warned);
        states.push_back({"TAPE playing with the standing export warning", warned});
    }
    {
        view::Inputs warned = tapeAt(140.0, 150.0, EngineState::Stopped);
        standingWarning(warned);
        states.push_back({"TAPE stopped with the standing export warning", warned});
    }
    {
        view::Inputs incomplete = tapeLoop();
        exportIncomplete(incomplete);
        states.push_back({"TAPE playing with PRINT INCOMPLETE", incomplete});
    }
    {
        view::Inputs incomplete = tapeAt(140.0, 150.0, EngineState::Stopped);
        exportIncomplete(incomplete);
        states.push_back({"TAPE stopped with PRINT INCOMPLETE", incomplete});
    }

    // At rest: the footer is its status row, and the panel is its tab.
    editor->selectTab(Tab::Print);
    panel.showService(noFile);
    editor->showInputs(tapeLoop());
    REQUIRE(footer.getHeight() == StatusFooter::kNormalHeight);
    const int roomAtRestNoFile = listRoom(panel);
    panel.showService(withFile);
    editor->showInputs(withAnalysis(tapeLoop()));
    REQUIRE(footer.getHeight() == StatusFooter::kNormalHeight);
    const juce::Rectangle<int> panelAtRest = panel.getBounds();
    const int roomAtRest = listRoom(panel);
    const int listAtRest = printPart(panel, "tiles").getHeight();
    CHECK(roomAtRest < roomAtRestNoFile);
    CHECK(listAtRest >= PrintTile::kHeight);
    checkListWindow(panel);
    CHECK(inWindow(*editor, printPart(panel, "folder")).getBottom() == footer.getY() - 4);

    int tallest = 0;
    for (const State& state : states)
        for (const Tab tab : kTabs)
            for (const bool fileLoaded : {false, true})
            {
                if (fileLoaded && tab != Tab::Print)
                    continue;
                INFO(state.name << ", on " << nameOf(tab) << (tab == Tab::Print ? (fileLoaded ? ", a file loaded" : ", no file") : ""));
                editor->selectTab(tab);
                panel.showService(fileLoaded ? withFile : noFile);
                editor->showInputs(fileLoaded ? withAnalysis(state.in) : state.in);

                // The footer is taller than its status row here, as tall as it needs, at the window's bottom.
                const int top = footer.getY();
                REQUIRE(footer.getHeight() > StatusFooter::kNormalHeight);
                CHECK(footer.getHeight() == footer.heightNeeded(720));
                CHECK(footer.getBottom() == 430);
                tallest = std::max(tallest, footer.getHeight());

                // Everything the tab draws ends above it.
                const auto drawn = drawnOn(*editor, tab);
                REQUIRE(drawn.size() >= 8);
                for (const auto* part : drawn)
                {
                    INFO(placeOf(*editor, *part) << "; the footer from " << top);
                    CHECK(inWindow(*editor, *part).getBottom() <= top);
                }

                if (tab != Tab::Print)
                    continue;
                // Print: the last two lines are in view, whole, 4 px over the footer's line; the list keeps a room
                // over them, with the tiles that fit it whole; the panel itself has not moved.
                const auto at = [&](const char* id) { return inWindow(*editor, printPart(panel, id)); };
                for (const char* id : {"preFader", "folder", "partials"})
                {
                    INFO(id << " at " << at(id).toString().toStdString() << ", the footer from " << top);
                    CHECK(shows(printPart(panel, id)));
                    CHECK(printLabel(panel, id).getText().isNotEmpty());
                    CHECK(showsWhole(printLabel(panel, id)));
                    CHECK(at(id).getBottom() <= top);
                }
                CHECK(printLabel(panel, "preFader").getText() == juce::String(PrintService::kPreFaderLine));
                CHECK(printLabel(panel, "folder").getText().startsWith("folder "));
                CHECK(printLabel(panel, "partials").getText().startsWith("incomplete: "));
                CHECK(at("folder").getBottom() == top - 4);
                CHECK(at("partials").getBottom() == top - 4);
                CHECK(at("folder").getY() == at("preFader").getBottom());
                CHECK(listRoom(panel) >= 40);
                CHECK(listRoom(panel) < (fileLoaded ? roomAtRest : roomAtRestNoFile));
                checkListWindow(panel);
                CHECK(at("preFader").getY() >= at("tiles").getBottom() + 8);
                CHECK(shows(printPart(panel, "key")) == fileLoaded);
                CHECK(panel.getBounds() == panelAtRest);
                checkBesideEachOther(panel);
            }
    // The states reach the footers a session really has: over 110 px with stopped TAPE and the standing warning.
    CHECK(tallest >= 110);

    // The tallest of them, drawn, on Print with a file and on Settings.
    editor->selectTab(Tab::Print);
    panel.showService(withFile);
    panel.setFolderForDisplay(pictureFolder());
    editor->showInputs(withAnalysis(states[5].in));
    snapshot(*editor, "17-tape-stopped-standing-warning-print");
    snapshot(*editor, "17-tape-stopped-standing-warning-print", 1.5f);
    editor->selectTab(Tab::Settings);
    snapshot(*editor, "17-tape-stopped-standing-warning-settings");
    snapshot(*editor, "17-tape-stopped-standing-warning-settings", 1.5f);
    editor->selectTab(Tab::Speed);
    snapshot(*editor, "17-tape-stopped-standing-warning-speed");
    snapshot(*editor, "17-tape-stopped-standing-warning-speed", 1.5f);
    panel.setFolderForDisplay(folder);

    // The footer back to its status row: the list has its room again.
    editor->selectTab(Tab::Print);
    editor->showInputs(withAnalysis(tapeLoop()));
    REQUIRE(footer.getHeight() == StatusFooter::kNormalHeight);
    CHECK(printPart(panel, "tiles").getHeight() == listAtRest);
    CHECK(inWindow(*editor, printPart(panel, "folder")).getBottom() == footer.getY() - 4);
    CHECK(panel.getBounds() == panelAtRest);
}

TEST_CASE("settings tab: the rows keep to one grid and no text is squeezed", "[deck][editor][tabs]")
{
    namespace tokens = common::ui::tokens;
    using common::ui::Caption;
    const juce::ScopedJuceInitialiser_GUI juce;
    REQUIRE(style::fontsEmbedded());
    const OwnSettings settings;
    Deck deck;
    Head head;
    head.playing = false;
    deck.prepare(head);
    auto editor = deck.openEditor();
    processOneBlock(*deck.processor);
    editor->selectTab(Tab::Settings);
    editor->refresh();
    const auto on = [&](const char* id) -> juce::Component& { return partOn(*editor, Tab::Settings, id); };
    const auto rowTop = [](int row) { return kTopBar + 8 + row * 30; };
    const int controls = kMargin + 84;
    const int leftColumnEnd = kMargin + 372;

    // A heading of the tab: upper case, in the heading face and slate, as "RANGE" is.
    const Caption* range = nullptr;
    for (auto* part : editor->controlsOn(Tab::Settings))
        if (auto* caption = dynamic_cast<Caption*>(part); caption != nullptr && caption->getText() == "RANGE")
            range = caption;
    REQUIRE(range != nullptr);
    const auto isHeading = [range](const juce::Label& label) {
        return label.getFont() == range->getFont() && label.getText() == label.getText().toUpperCase()
               && label.findColour(juce::Label::textColourId) == tokens::slate;
    };
    REQUIRE(isHeading(*range));

    // Row 3 of the left column is the glide (the snap is on Speed, as STEP): its heading in the heading column, its
    // field where every row's controls start and as high as the ring's, then "ms". No pills.
    const juce::Label* glideHeading = nullptr;
    for (auto* part : editor->controlsOn(Tab::Settings))
        if (auto* caption = dynamic_cast<Caption*>(part); caption != nullptr && caption->getText() == "GLIDE")
            glideHeading = caption;
    REQUIRE(glideHeading != nullptr);
    CHECK(isHeading(*glideHeading));
    CHECK(glideHeading->getBounds() == juce::Rectangle<int>(kMargin, rowTop(3), 84, 30));
    juce::Component& glide = on("glide");
    CHECK(dynamic_cast<ValueField*>(&glide) != nullptr);
    CHECK(glide.getX() == controls);
    CHECK(glide.getX() == on("notation").getX());
    CHECK(glide.getY() == on("ring").getY() + 30);
    CHECK(glide.getHeight() == on("ring").getHeight());
    CHECK(glide.getWidth() == on("ring").getWidth());
    std::set<juce::String> said;
    for (auto* part : drawnOn(*editor, Tab::Settings))
    {
        const auto at = inWindow(*editor, *part);
        if (at.getY() < rowTop(3) || at.getBottom() > rowTop(4) || at.getRight() > leftColumnEnd)
            continue;
        INFO(placeOf(*editor, *part));
        CHECK(dynamic_cast<juce::Button*>(part) == nullptr);
        if (auto* label = dynamic_cast<juce::Label*>(part); label != nullptr && label->getParentComponent() == editor.get())
            said.insert(label->getText());
    }
    CHECK(said == std::set<juce::String>{"GLIDE", "ms"});
    CHECK(textOf(&glide) == "80");

    // "PRINTS FOR", before the format's button, is a heading as well.
    const Caption* printsFor = nullptr;
    for (auto* part : editor->controlsOn(Tab::Settings))
        if (auto* caption = dynamic_cast<Caption*>(part); caption != nullptr && caption->getText().equalsIgnoreCase("prints for"))
            printsFor = caption;
    REQUIRE(printsFor != nullptr);
    CHECK(printsFor->getText() == "PRINTS FOR");
    CHECK(isHeading(*printsFor));
    CHECK(atItsWidth(*printsFor));

    // Every text of the tab that is not a heading, a field or a button is a unit or a reading: nothing is a
    // lower-case label beside a control.
    const std::set<juce::String> units = {"dB", "s", "%", "ms", "Hz", "->"};
    std::vector<juce::Component*> drawn = drawnOn(*editor, Tab::Settings);
    int headings = 0;
    for (auto* part : drawn)
        if (auto* caption = dynamic_cast<Caption*>(part))
        {
            INFO(placeOf(*editor, *caption));
            if (isHeading(*caption))
                ++headings;
            else
                CHECK(units.count(caption->getText()) == 1);
            CHECK(showsWhole(*caption));
        }
    CHECK(headings == 15);  // fourteen rows' headings, GLIDE among them, and PRINTS FOR

    // The latency is a reading, in steel, at the right of the range's row; the version, in slate, ends the print's
    // row. Each at its own width, clear of the row's controls. Nothing is under the print's row.
    juce::Label& latency = labelOn(*editor, Tab::Settings, "latency");
    juce::Label& version = labelOn(*editor, Tab::Settings, "version");
    const auto checkReadouts = [&] {
        INFO("the latency " << placeOf(*editor, latency) << ", the version " << placeOf(*editor, version) << ", the ranges at "
                            << on("ranges").getBounds().toString().toStdString() << ", the format at "
                            << on("print.format").getBounds().toString().toStdString());
        CHECK(latency.getText().startsWith("latency "));
        CHECK(version.getText().startsWith("version "));
        CHECK(atItsWidth(latency));
        CHECK(atItsWidth(version));
        CHECK(latency.getHeight() == 16);
        CHECK(version.getHeight() == 16);
        CHECK(latency.getRight() == 720 - kMargin);
        CHECK(version.getRight() == 720 - kMargin);
        CHECK(latency.getY() >= rowTop(6));
        CHECK(latency.getBottom() <= rowTop(6) + 30);
        CHECK(latency.getBounds().getCentreY() == rowTop(6) + 15);
        CHECK(version.getY() >= rowTop(7));
        CHECK(version.getBottom() <= rowTop(7) + 30);
        CHECK(version.getBounds().getCentreY() == rowTop(7) + 15);
        CHECK(latency.getX() >= on("ranges").getRight() + 8);
        CHECK(version.getX() >= on("print.format").getRight() + 8);
        CHECK(latency.findColour(juce::Label::textColourId) == tokens::steel);
        CHECK(version.findColour(juce::Label::textColourId) == tokens::slate);
        for (const auto* part : drawnOn(*editor, Tab::Settings))
        {
            INFO(placeOf(*editor, *part));
            CHECK(inWindow(*editor, *part).getBottom() <= rowTop(7) + 30);
        }
    };
    checkReadouts();
    // The longest latency: a lookahead of 0.50 s reported to the host.
    view::Inputs reported = tapeLoop();
    reported.status.latencySamples = 24066;
    editor->showInputs(reported);
    REQUIRE(latency.getText() == "latency 24066 smp 501.38 ms");
    checkReadouts();
    snapshot(*editor, "18-settings-grid-settings");
    snapshot(*editor, "18-settings-grid-settings", 1.5f);
    editor->refresh();

    // Every button of every tab has room for its words: they are drawn in the pill less a third of its height at
    // each side (at least 4 px), and a text wider than that is squeezed.
    for (const Tab tab : kTabs)
    {
        editor->selectTab(tab);
        editor->showInputs(tab == Tab::Settings ? newTempoThru() : tapeLoop());
        int buttons = 0;
        for (auto* part : drawnOn(*editor, tab))
            if (auto* button = dynamic_cast<juce::TextButton*>(part); button != nullptr && button->getButtonText().isNotEmpty())
            {
                const juce::Font font = editor->getLookAndFeel().getTextButtonFont(*button, button->getHeight());
                const float words = juce::GlyphArrangement::getStringWidth(font, button->getButtonText());
                const int room = button->getWidth() - 2 * std::max(4, button->getHeight() / 3);
                INFO(nameOf(tab) << ": " << placeOf(*editor, *button) << ": " << words << " px of words in " << room);
                CHECK(words <= static_cast<float>(room));
                ++buttons;
            }
        CHECK(buttons >= 1);
    }
}

//==================================================================================================
// One left edge and one right edge on every tab; whole tiles in the Print tab's list; rows a tall footer cannot
// leave whole.

namespace
{
    // Where a label's text starts, in the window.
    int textLeft(const Editor& editor, const juce::Label& label)
    {
        return inWindow(editor, label).getX() + label.getBorderSize().getLeft();
    }

    // The part of the window that is in front at a point, and so takes a press there: the last of its children that
    // shows there. (A test's window is never made visible, so Component::getComponentAt finds nothing in it.)
    juce::Component* inFrontAt(Editor& editor, juce::Point<int> at)
    {
        for (int i = editor.getNumChildComponents(); --i >= 0;)
        {
            juce::Component* child = editor.getChildComponent(i);
            if (child->isVisible() && child->getBounds().contains(at) && child->hitTest(at.x - child->getX(), at.y - child->getY()))
                return child;
        }
        return nullptr;
    }

    // A heading: a caption in upper case and slate ("LOOP", "FL IS AT"). A unit ("s", "%") is not one.
    bool isHeading(const juce::Component& part)
    {
        const auto* caption = dynamic_cast<const common::ui::Caption*>(&part);
        return caption != nullptr && caption->getText().isNotEmpty() && caption->getText() == caption->getText().toUpperCase()
               && caption->findColour(juce::Label::textColourId) == common::ui::tokens::slate;
    }
}

TEST_CASE("tabs: every tab keeps to one left edge and one right edge", "[deck][editor][tabs]")
{
    // "Simply organized": whatever a tab writes, heads or outlines starts on the window's left margin, where the
    // wordmark and the footer start, and what reaches the right ends on the right margin, where the mode pills and
    // the footer's line end. The controls after the headings of Live and Settings are a column of their own, at one
    // place on both tabs. A ruler's line is inset by half its thumb and no more, so the thumb's square stops on the
    // margin, and the ruler's heading and end labels stand on the margins. What is written inside the drop zone and
    // inside a tile starts 14 px in.
    using Status = PrintService::PrintResult::Status;
    const juce::ScopedJuceInitialiser_GUI juce;
    REQUIRE(style::fontsEmbedded());
    const OwnSettings settings;
    const test::deck::LogFolder logs("tabs-edges-logs");
    Deck deck;
    Head head;
    head.playing = false;
    deck.prepare(head);
    auto editor = deck.openEditor();
    PrintPanel& panel = editor->printPanel();
    StatusFooter& footer = editor->footer();
    const int left = kMargin;
    const int right = 720 - kMargin;
    const int controls = kMargin + 84;
    const int inside = 14;
    const auto leftOf = [&](const juce::Component& part) { return inWindow(*editor, part).getX(); };
    const auto rightOf = [&](const juce::Component& part) { return inWindow(*editor, part).getRight(); };
    // Where a text starts; it is set from its left.
    const auto text = [&](const juce::Label& label) {
        INFO("'" << label.getText().toStdString() << "' at " << inWindow(*editor, label).toString().toStdString());
        CHECK(label.getJustificationType().testFlags(juce::Justification::left));
        return textLeft(*editor, label);
    };

    const juce::File folder = test::deck::freshDirectory("tabs-edges").getChildFile("beat");
    REQUIRE(folder.createDirectory().wasOk());
    const juce::File printed = folder.getChildFile("beat 2026-12-13 0900 [140-150bpm +119c Am 8A].wav");
    REQUIRE(printed.replaceWithText("a print"));
    panel.setFolderForDisplay(folder);
    PrintPanel::ServiceState withFile;
    withFile.source = loadedFile(folder.getSiblingFile("beat export.wav"));
    withFile.results = {printJob(Status::Done, 150.0, printed)};

    struct State
    {
        const char* name;
        view::Inputs in;
    };
    for (const State& state : {State{"THRU as a new instance", thruAt(140.0)}, State{"TAPE LOOP", tapeLoop()}})
    {
        INFO(state.name);
        panel.showService({});
        editor->showInputs(state.in);

        // ---- the top bar and the footer ----
        juce::Component* mode = withId(editor->controlsAlways(), "mode");
        REQUIRE(mode != nullptr);
        CHECK(rightOf(*mode) == right);
        const juce::Label& firstWords = footer.badgeLabel().getText().isNotEmpty() ? footer.badgeLabel() : footer.detailLabel();
        CHECK(text(firstWords) == left);
        {
            // The footer's line: its top row, lighter than the ground, from margin to margin.
            const juce::Image image = footer.createComponentSnapshot(footer.getLocalBounds(), true, 1.0f, juce::SoftwareImageType{});
            const auto lit = [&image](int column) {
                return image.getPixelAt(column, 0).getGreen() > image.getPixelAt(column, 3).getGreen() + 20;
            };
            CHECK(lit(left));
            CHECK_FALSE(lit(left - 1));
            CHECK(lit(right - 1));
            CHECK_FALSE(lit(right));
        }

        // ---- Speed ----
        {
            INFO("Speed");
            editor->selectTab(Tab::Speed);
            CHECK(text(labelOn(*editor, Tab::Speed, "bpm.leftLabel")) == left);
            CHECK(text(boxOf(partOn(*editor, Tab::Speed, "bpm.left"))) == left);
            auto& readings = dynamic_cast<TotalRow&>(partOn(*editor, Tab::Speed, "readings"));
            CHECK(text(boxOf(*readings.getChildComponent(2))) == left);
            // STEP is a heading on the left margin; the key's advice after the step buttons ends on the right one.
            juce::Label& stepHeading = labelOn(*editor, Tab::Speed, "step.caption");
            CHECK(isHeading(stepHeading));
            CHECK(stepHeading.getText() == "STEP");
            CHECK(text(stepHeading) == left);
            auto& ruler = dynamic_cast<FaderRow&>(partOn(*editor, Tab::Speed, "fader"));
            CHECK(leftOf(ruler.fader) == left);
            CHECK(rightOf(ruler.fader) == right);
            CHECK(ruler.fader.trackArea().getX() == 6.0f);
            CHECK(ruler.fader.trackArea().getRight() == static_cast<float>(ruler.fader.getWidth()) - 6.0f);
            const int labelsTop = juce::roundToInt(ruler.fader.lineY()) + 12;
            const juce::Range<int> endLabels = inkColumns(ruler.fader, labelsTop, labelsTop + 14);
            INFO("the ruler's labels from " << endLabels.getStart() << " to " << endLabels.getEnd());
            CHECK(endLabels.getStart() <= 2);
            CHECK(endLabels.getEnd() >= ruler.fader.getWidth() - 2);
            if (ruler.side.getText().isNotEmpty())
                CHECK(text(ruler.side) == left);
            CHECK(leftOf(editor->armOnSpeed()) == left);
            CHECK(rightOf(partOn(*editor, Tab::Speed, "key")) == right);
            CHECK(rightOf(partOn(*editor, Tab::Speed, "key.advice")) == right);
            CHECK(rightOf(partOn(*editor, Tab::Speed, "arm.sentence")) == right);
            CHECK(rightOf(editor->hintLabel()) == right);
        }

        // ---- Live ----
        {
            INFO("Live");
            editor->selectTab(Tab::Live);
            CorridorMeter& meter = editor->corridorMeter();
            CHECK(leftOf(meter) == left);
            CHECK(rightOf(meter) == right);
            CHECK(meter.barArea().getX() == 6.0f);
            CHECK(meter.barArea().getRight() == static_cast<float>(meter.getWidth()) - 6.0f);
            if (meter.content().tape)
            {
                // NEWEST INPUT over the ruler, and the ruler's first and last labels under it.
                const juce::Range<int> heading = inkColumns(meter, 0, 12);
                const int labelsTop = juce::roundToInt(CorridorMeter::kLineY) + 13;
                const juce::Range<int> endLabels = inkColumns(meter, labelsTop, labelsTop + 13);
                INFO("the meter's heading from " << heading.getStart() << ", its labels from " << endLabels.getStart() << " to "
                                                 << endLabels.getEnd());
                CHECK_FALSE(heading.isEmpty());
                CHECK(heading.getStart() <= 2);
                CHECK(endLabels.getStart() <= 2);
                CHECK(endLabels.getEnd() >= meter.getWidth() - 2);
            }
            else
            {
                // THRU's one line.
                const juce::Range<int> line = inkColumns(meter, 0, meter.getHeight());
                CHECK_FALSE(line.isEmpty());
                CHECK(line.getStart() <= 2);
            }
            int headings = 0;
            for (auto* part : editor->controlsOn(Tab::Live))
                if (isHeading(*part))
                {
                    CHECK(text(dynamic_cast<juce::Label&>(*part)) == left);
                    ++headings;
                }
            CHECK(headings == 4);
            for (const char* id : {"lookahead", "loop", "reprime", "gesture.stop", "live.note"})
            {
                INFO(id);
                CHECK(leftOf(partOn(*editor, Tab::Live, id)) == controls);
            }
            CHECK(rightOf(partOn(*editor, Tab::Live, "gesture.return")) == right);
            CHECK(rightOf(partOn(*editor, Tab::Live, "lookahead.note")) == right);
        }

        // ---- Print, without a file and with one: its key, its tempos and a print ----
        {
            INFO("Print");
            editor->selectTab(Tab::Print);
            const auto in = [&panel](const char* id) -> juce::Component& { return printPart(panel, id); };
            CHECK(leftOf(in("arm")) == left);
            CHECK(leftOf(panel) + panel.dropZone().getX() == left);
            CHECK(leftOf(panel) + panel.dropZone().getRight() == right);
            CHECK(text(printLabel(panel, "drop.text")) == left + inside);
            CHECK(text(printLabel(panel, "printAt")) == left);
            CHECK(leftOf(in("tiles")) == left);
            CHECK(rightOf(in("tiles")) == right);
            CHECK(text(printLabel(panel, "preFader")) == left);
            CHECK(text(printLabel(panel, "folder")) == left);
            CHECK(rightOf(in("project")) == right);

            panel.showService(withFile);
            view::Inputs analysed = state.in;
            analysed.printAnalysis = printInputs().printAnalysis;
            editor->showInputs(analysed);
            REQUIRE(shows(in("key")));
            REQUIRE(shows(in("tempos")));
            CHECK(text(printLabel(panel, "key")) == left);
            CHECK(text(printLabel(panel, "tempos")) == left);
            CHECK(text(printLabel(panel, "source")) == left + inside);
            const auto tiles = tilesOf(panel);
            REQUIRE(tiles.size() == 1);
            CHECK(leftOf(*tiles[0]) == left);
            CHECK(rightOf(*tiles[0]) == right);
            CHECK(text(tileLabel(*tiles[0], "name")) == left + inside);
            CHECK(text(tileLabel(*tiles[0], "detail")) == left + inside);
            CHECK(leftOf(tilePart(*tiles[0], "drag")) == left + inside);
            panel.showService({});
            editor->showInputs(state.in);
        }

        // ---- Settings: two columns of headings, each with its column of controls ----
        {
            INFO("Settings");
            editor->selectTab(Tab::Settings);
            const int rightColumn = kMargin + 372 + 24;
            const auto on = [&](const char* id) -> juce::Component& { return partOn(*editor, Tab::Settings, id); };
            int inLeft = 0;
            int inRight = 0;
            for (auto* part : editor->controlsOn(Tab::Settings))
                if (isHeading(*part) && part->getWidth() == 84)
                {
                    const int at = text(dynamic_cast<juce::Label&>(*part));
                    CHECK((at == left || at == rightColumn));
                    (at == left ? inLeft : inRight) += 1;
                }
            CHECK(inLeft == 8);
            CHECK(inRight == 6);
            for (const char* id : {"tempoRef", "source.equalsHost", "placement.buttons", "notation", "trim", "ranges", "print.role"})
            {
                INFO(id);
                CHECK(leftOf(on(id)) == controls);
            }
            CHECK(leftOf(on("glide")) == controls);
            for (const char* id : {"tuning.hz", "tuning.key", "ring", "restoreTape", "lookahead.report"})
            {
                INFO(id);
                CHECK(leftOf(on(id)) == rightColumn + 84);
            }
            CHECK(text(labelOn(*editor, Tab::Settings, "outputPeak")) == rightColumn + 84);
            CHECK(rightOf(*dynamic_cast<TotalRow&>(on("tuning.hz")).getChildComponent(13)) == right);  // "pairs"
            CHECK(rightOf(on("latency")) == right);
            CHECK(rightOf(on("version")) == right);
        }
    }

    // The warnings and the sticky notes start on the left margin; a note's button and the resume button end on the
    // right margin.
    editor->showInputs(crowdedTape());
    LinesView& notes = footer.notesView();
    REQUIRE(notes.placedAreas().size() == 7);
    REQUIRE(notes.dismissAreas().size() == 4);
    for (const auto& area : notes.placedAreas())
        CHECK(leftOf(notes) + area.getX() == left);
    for (const auto& area : notes.dismissAreas())
        CHECK(leftOf(notes) + area.getRight() == right);
    editor->showInputs(reopened());
    juce::Component* resume = withId(editor->controlsAlways(), "resume");
    REQUIRE(resume != nullptr);
    REQUIRE(onShow(*editor, *resume));
    CHECK(rightOf(*resume) == right);
}

TEST_CASE("print tab: the list ends on a whole tile and the file's lines take room only while they say something",
          "[deck][editor][tabs]")
{
    // A tile is shown whole or not at all: the list's window is as high as the tiles that fit it, and a window with
    // no room for one tile is not there. The key's and the tempos' lines are the loaded file's analysis: without it
    // they take no room, and the list has it.
    using Status = PrintService::PrintResult::Status;
    using Analysis = AnalysisService::FileResult::State;
    const juce::ScopedJuceInitialiser_GUI juce;
    REQUIRE(style::fontsEmbedded());
    const OwnSettings settings;
    const test::deck::LogFolder logs("print-tab-whole-logs");
    Deck deck;
    Head head;
    head.playing = false;
    deck.prepare(head);
    auto editor = deck.openEditor();
    editor->selectTab(Tab::Print);
    PrintPanel& panel = editor->printPanel();
    StatusFooter& footer = editor->footer();
    juce::Viewport& view = panel.tilesView();
    juce::Component* list = view.getViewedComponent();
    REQUIRE(list != nullptr);

    const juce::File folder = test::deck::freshDirectory("print-tab-whole").getChildFile("beat");
    REQUIRE(folder.createDirectory().wasOk());
    panel.setFolderForDisplay(folder);
    PrintPanel::ServiceState six;
    six.source = loadedFile(folder.getSiblingFile("beat export.wav"));
    for (const double bpm : {150.0, 145.0, 135.0, 130.0, 120.0, 110.0})
    {
        const juce::File file = folder.getChildFile("beat 2026-12-13 0900 [140-" + juce::String(juce::roundToInt(bpm)) + "bpm Am 8A].wav");
        REQUIRE(file.replaceWithText("a print"));
        six.results.push_back(printJob(Status::Done, bpm, file));
    }
    const auto at = [&panel](const char* id) { return printPart(panel, id).getBounds(); };
    const int pitch = PrintTile::kHeight + 6;  // a tile and the gap under it
    // Every tile is whole in the list's window or not in it at all; the number that are in it.
    const auto wholeTiles = [&] {
        const juce::Rectangle<int> window = view.getViewArea();
        int whole = 0;
        for (auto* tile : tilesOf(panel))
        {
            INFO("the tile at " << tile->getBounds().toString().toStdString() << " in the window " << window.toString().toStdString());
            const bool inWindowWhole = shows(view) && window.contains(tile->getBounds());
            CHECK((inWindowWhole || !shows(view) || !window.intersects(tile->getBounds())));
            whole += inWindowWhole ? 1 : 0;
        }
        return whole;
    };

    // A file with its key and its tempos, six prints, the footer at its status row.
    panel.showService(six);
    const view::Inputs analysed = printInputs();
    editor->showInputs(analysed);
    REQUIRE(footer.getHeight() == StatusFooter::kNormalHeight);
    REQUIRE(panel.tileCount() == 6);
    REQUIRE(shows(printPart(panel, "key")));
    REQUIRE(shows(printPart(panel, "tempos")));
    CHECK(shows(view));
    CHECK(view.getHeight() >= PrintTile::kHeight);
    CHECK((view.getHeight() + 6) % pitch == 0);
    const int wholeWithLines = wholeTiles();
    CHECK(wholeWithLines == (view.getHeight() + 6) / pitch);
    CHECK(wholeWithLines >= 1);
    CHECK(view.canScrollVertically());
    CHECK(at("tiles").getY() == at("printAt").getBottom() + 6);
    CHECK(at("preFader").getY() >= at("tiles").getBottom() + 8);
    const int topWithLines = at("tiles").getY();
    // Scrolled to its end, the oldest print is whole at the window's bottom.
    view.setViewPosition(0, list->getHeight());
    CHECK(tilesOf(panel).back()->getBottom() == view.getViewArea().getBottom());
    CHECK(wholeTiles() == wholeWithLines);
    view.setViewPosition(0, 0);
    // A notch of the wheel moves the list by one tile, so the tiles in its window stay whole; from a place between
    // two tiles (the scroll bar was dragged there) it goes to the next tile's top that way. At an end it stays.
    {
        const auto notch = [&view](float deltaY) {
            juce::MouseWheelDetails wheel;
            wheel.deltaX = 0.0f;
            wheel.deltaY = deltaY;
            wheel.isReversed = false;
            wheel.isSmooth = false;
            wheel.isInertial = false;
            view.mouseWheelMove(pressAt(view, view.getLocalBounds().getCentre()), wheel);
            return view.getViewPositionY();
        };
        CHECK(notch(-0.25f) == pitch);
        CHECK(wholeTiles() == wholeWithLines);
        CHECK(notch(-0.25f) == 2 * pitch);
        CHECK(notch(0.25f) == pitch);
        view.setViewPosition(0, pitch + 30);
        CHECK(notch(-0.25f) == 2 * pitch);
        view.setViewPosition(0, pitch + 30);
        CHECK(notch(0.25f) == pitch);
        CHECK(notch(0.25f) == 0);
        CHECK(notch(0.25f) == 0);
        view.setViewPosition(0, list->getHeight());
        const int end = view.getViewPositionY();
        CHECK(end % pitch == 0);
        CHECK(notch(-0.25f) == end);
        // A touchpad's fine scrolling moves it freely, as any list.
        juce::MouseWheelDetails fine;
        fine.deltaX = 0.0f;
        fine.deltaY = 0.02f;
        fine.isReversed = false;
        fine.isSmooth = true;
        fine.isInertial = false;
        view.mouseWheelMove(pressAt(view, view.getLocalBounds().getCentre()), fine);
        CHECK(view.getViewPositionY() < end);
        CHECK(view.getViewPositionY() > end - pitch);
        view.setViewPosition(0, 0);
    }

    // Analysing: the key's line says so, and the tempos' line keeps its room, so nothing moves when the analysis ends.
    view::Inputs running = analysed;
    running.printAnalysis = {};
    running.printAnalysis.state = Analysis::Running;
    editor->showInputs(running);
    CHECK(printLabel(panel, "key").getText() == "key: analysing ...");
    CHECK(shows(printPart(panel, "key")));
    CHECK(at("tiles").getY() == topWithLines);
    CHECK(wholeTiles() == wholeWithLines);

    // An analysis that failed says why on the key's line, and has no tempos: that line takes no room.
    view::Inputs failed = analysed;
    failed.printAnalysis = {};
    failed.printAnalysis.state = Analysis::Failed;
    failed.printAnalysis.message = "the file could not be read";
    editor->showInputs(failed);
    CHECK(shows(printPart(panel, "key")));
    CHECK(printLabel(panel, "key").getText() == "key: the file could not be read");
    CHECK_FALSE(shows(printPart(panel, "tempos")));
    CHECK(at("printAt").getY() == at("key").getBottom() + 4);
    CHECK(at("tiles").getY() == topWithLines - 16);
    wholeTiles();

    // No analysis: neither line says anything, neither takes room, and the list shows a tile more.
    view::Inputs silent = analysed;
    silent.printAnalysis = {};
    editor->showInputs(silent);
    for (const char* id : {"key", "lock", "key.note", "tempos"})
    {
        INFO(id);
        CHECK_FALSE(shows(printPart(panel, id)));
    }
    CHECK(at("printAt").getY() == panel.dropZone().getBottom() + 4);
    CHECK(at("tiles").getY() == topWithLines - (18 + 16 + 4));
    CHECK((view.getHeight() + 6) % pitch == 0);
    CHECK(wholeTiles() == wholeWithLines + 1);
    checkBesideEachOther(panel);

    // A taller footer takes its room from the list, a whole tile at a time. With TAPE stopped and the standing
    // export warning the list has room for less than one tile: it is not there, and the last two lines still are.
    view::Inputs stopped = analysed;
    stopped.status.block.engineState = static_cast<int>(EngineState::Stopped);
    stopped.status.block.playing = 0;
    view::Inputs warned = stopped;
    standingWarning(warned);
    view::Inputs crowded = crowdedTape();
    crowded.printAnalysis = analysed.printAnalysis;
    for (const view::Inputs* in : std::vector<const view::Inputs*>{&stopped, &warned, &crowded, &analysed})
    {
        editor->showInputs(*in);
        INFO("the footer from " << footer.getY() << ", the list at " << at("tiles").toString().toStdString());
        if (shows(view))
        {
            CHECK((view.getHeight() + 6) % pitch == 0);
            CHECK(wholeTiles() == (view.getHeight() + 6) / pitch);
            CHECK(inWindow(*editor, view).getBottom() <= footer.getY());
        }
        else
        {
            CHECK(wholeTiles() == 0);
        }
    }
    editor->showInputs(warned);
    REQUIRE(footer.getHeight() > 100);
    CHECK_FALSE(shows(view));
    CHECK(inWindow(*editor, printPart(panel, "folder")).getBottom() == footer.getY() - 4);
    CHECK(inWindow(*editor, printPart(panel, "preFader")).getBottom() <= footer.getY());
    editor->showInputs(analysed);
    CHECK(wholeTiles() == wholeWithLines);

    // A list that fits its window is all there, and does not scroll.
    PrintPanel::ServiceState one = six;
    one.results.resize(1);
    panel.showService(one);
    editor->showInputs(analysed);
    REQUIRE(panel.tileCount() == 1);
    CHECK(wholeTiles() == 1);
    CHECK_FALSE(view.canScrollVertically());
}

TEST_CASE("footer: a row it cannot leave whole is covered whole", "[deck][editor][tabs]")
{
    // The footer grows over the tab when it has much to say (8.8), and the tab's controls never move. A row its top
    // edge would cut through is covered whole instead, so nothing is ever drawn cut in half: every part a tab draws
    // ends above the cover, or is under it.
    using Status = PrintService::PrintResult::Status;
    const juce::ScopedJuceInitialiser_GUI juce;
    REQUIRE(style::fontsEmbedded());
    const OwnSettings settings;
    const test::deck::LogFolder logs("footer-cover-logs");
    Deck deck;
    Head head;
    head.playing = false;
    deck.prepare(head);
    auto editor = deck.openEditor();
    PrintPanel& panel = editor->printPanel();
    StatusFooter& footer = editor->footer();

    const juce::File folder = test::deck::freshDirectory("footer-cover").getChildFile("beat");
    REQUIRE(folder.createDirectory().wasOk());
    panel.setFolderForDisplay(folder);
    PrintPanel::ServiceState withFile;
    withFile.source = loadedFile(folder.getSiblingFile("beat export.wav"));
    for (const double bpm : {150.0, 145.0})
    {
        const juce::File file = folder.getChildFile("beat 2026-12-13 0900 [140-" + juce::String(juce::roundToInt(bpm)) + "bpm Am 8A].wav");
        REQUIRE(file.replaceWithText("a print"));
        withFile.results.push_back(printJob(Status::Done, bpm, file));
    }

    // Footers of every height a session can make: each mix of the standing warning, the automated-speed line, a
    // print left incomplete and the four sticky notes, over a short status and over the longest guide.
    std::vector<view::Inputs> states;
    for (const bool longGuide : {false, true})
        for (int mix = 0; mix < 8; ++mix)
            for (std::uint32_t notes = 0; notes < 16; ++notes)
            {
                view::Inputs in = longGuide ? crowdedTape() : tapeLoop();
                in.status.notificationSeen = 1;
                in.status.standingWarning = 0;
                in.status.speedAutomated = 0;
                in.status.notes = 0;
                in.exportPrint = {};
                if ((mix & 1) != 0)
                    standingWarning(in);
                if ((mix & 2) != 0)
                    in.status.speedAutomated = 1;
                if ((mix & 4) != 0)
                    exportIncomplete(in);
                const std::uint32_t bits[] = {kNoteSpeedNotRendered, kNoteLateRenderDetection, kNoteEffectBacklogCut, kNoteEffectStarved};
                for (int bit = 0; bit < 4; ++bit)
                    if ((notes & (1u << bit)) != 0)
                        in.status.notes |= bits[bit];
                in.status.effectCutSeconds = 0.6;
                in.status.effectStarvedBar = 9.0;
                states.push_back(in);
            }

    int covered = 0;
    int tallest = 0;
    for (const view::Inputs& state : states)
        for (const Tab tab : kTabs)
            for (const bool fileLoaded : {false, true})
            {
                if (fileLoaded && tab != Tab::Print)
                    continue;
                editor->selectTab(tab);
                panel.showService(fileLoaded ? withFile : PrintPanel::ServiceState{});
                view::Inputs in = state;
                if (fileLoaded)
                    in.printAnalysis = printInputs().printAnalysis;
                editor->showInputs(in);
                const int top = footer.getY();
                tallest = std::max(tallest, footer.getHeight());

                // The cover, when it is there: over the window's whole width, from a row's top down to the footer,
                // opaque, in front of the tab and behind nothing of it.
                juce::Component* cover = withId(editor->controlsAlways(), "cover");
                const bool coverShown = cover != nullptr && onShow(*editor, *cover);
                const int line = coverShown ? cover->getY() : top;
                INFO(nameOf(tab) << (fileLoaded ? ", a file loaded" : "") << ": the footer from " << top << ", covered from " << line);
                if (coverShown)
                {
                    ++covered;
                    CHECK(cover->getBounds() == juce::Rectangle<int>(0, line, 720, top - line));
                    CHECK(cover->isOpaque());
                    CHECK(line >= kTopBar);
                    for (auto* part : editor->controlsOn(tab))
                        CHECK(editor->getIndexOfChildComponent(part) < editor->getIndexOfChildComponent(cover));
                }

                // Nothing the tab draws is cut by the line: each part ends above it, or starts at it or under it.
                bool startsAtLine = false;
                std::vector<juce::Rectangle<int>> drawn;
                for (auto* part : drawnOn(*editor, tab))
                    drawn.push_back(inWindow(*editor, *part));
                if (tab == Tab::Print)
                    drawn.push_back(panel.dropZone() + panel.getPosition());
                for (const auto& part : drawn)
                {
                    INFO("a part at " << part.toString().toStdString());
                    CHECK((part.getBottom() <= line || part.getY() >= line));
                    startsAtLine = startsAtLine || part.getY() == line;
                }
                // The cover starts at the top of the row it covers, not higher.
                if (coverShown)
                    CHECK(startsAtLine);

                // What is covered cannot be pressed: the cover or the footer is what is there.
                for (auto* part : drawnOn(*editor, tab))
                {
                    const juce::Rectangle<int> at = inWindow(*editor, *part);
                    if (at.getY() < line || at.isEmpty())
                        continue;
                    juce::Component* pressed = inFrontAt(*editor, at.getCentre());
                    INFO("under the cover: " << placeOf(*editor, *part));
                    CHECK((pressed == &footer || (coverShown && pressed == cover)));
                }
            }
    // The states reach footers that cover rows, on every tab.
    CHECK(tallest > 200);
    CHECK(covered > 40);

    // In everyday states there is nothing to cover.
    for (const view::Inputs& in : {thruAt(140.0), tapeLoop(), tapeAt(140.0, 150.0, EngineState::Stopped), reopened(), newTempoThru()})
        for (const Tab tab : kTabs)
        {
            editor->selectTab(tab);
            panel.showService({});
            editor->showInputs(in);
            juce::Component* cover = withId(editor->controlsAlways(), "cover");
            CHECK((cover == nullptr || !onShow(*editor, *cover)));
        }
}

//==================================================================================================
// Snapshots: every state DESIGN 8.7 and 8.8 name, on the tab where it shows.

namespace
{
    void hearing(view::Inputs& in, double heardBar, double hostBar)
    {
        auto& b = in.status.block;
        b.heardKnown = 1;
        b.heardHasPpq = 1;
        b.heardPpq = 4.0 * (heardBar - 1.0);
        b.ppq = 4.0 * (hostBar - 1.0);
    }

    // What holds on a tab in every state: every part that shows lies inside the window; the tab's own parts lie in
    // the body, beside each other, and no part of another tab shows; the footer ends at the window's bottom, as tall
    // as it needs, with its status, its warnings and its notes whole; every text the tab draws is whole, or cut by
    // design with the whole text in its tooltip; and nothing the tab draws is under the footer, unless the state is
    // one of those whose footer may cover the tab (several sticky notes at once).
    void checkTab(Editor& editor, Tab tab, bool footerMayCover)
    {
        StatusFooter& footer = editor.footer();
        for (auto* child : editor.getChildren())
        {
            if (!child->isVisible() || child == &editor.questionBox() || dynamic_cast<juce::TooltipWindow*>(child) != nullptr)
                continue;
            INFO("a part of the window: " << describe(editor, *child));
            CHECK(editor.getLocalBounds().contains(child->getBounds()));
        }

        const auto shown = shownOn(editor, tab);
        REQUIRE_FALSE(shown.empty());
        for (std::size_t i = 0; i < shown.size(); ++i)
        {
            INFO(describe(editor, *shown[i]));
            CHECK(inBody(editor, *shown[i]));
            for (std::size_t j = i + 1; j < shown.size(); ++j)
            {
                INFO("and " << describe(editor, *shown[j]));
                CHECK_FALSE(inWindow(editor, *shown[i]).intersects(inWindow(editor, *shown[j])));
            }
        }
        for (const Tab other : kTabs)
            if (other != tab)
                for (auto* part : editor.controlsOn(other))
                {
                    INFO("a part of " << nameOf(other) << ": " << describe(editor, *part));
                    CHECK_FALSE(onShow(editor, *part));
                }

        INFO("the footer at " << footer.getBounds().toString().toStdString() << ": '"
                              << footer.badgeLabel().getText().toStdString() << "' '"
                              << footer.detailLabel().getText().toStdString() << "'");
        CHECK(footer.getBottom() == 430);
        CHECK(footer.getHeight() == footer.heightNeeded(720));
        CHECK(footer.getY() >= kTopBar);
        CHECK(footer.detailShowsWhole());
        CHECK(footer.notesView().showsWhole());
        if (footer.badgeLabel().getText().isNotEmpty())
            CHECK(showsWhole(footer.badgeLabel()));
        // What the state says after its badge, when the guidance has the detail.
        CHECK(footer.asideLabel().getText() == juce::String(editor.currentView().statusAside));
        if (footer.asideLabel().getText().isNotEmpty())
        {
            CHECK(showsWhole(footer.asideLabel()));
            CHECK(footer.asideLabel().getX() > footer.badgeLabel().getRight());
            CHECK_FALSE(footer.asideLabel().getBounds().intersects(footer.detailLabel().getBounds()));
        }
        if (footer.detailLabel().getText().isNotEmpty())
            CHECK(showsWhole(footer.detailLabel()));

        for (auto* part : drawnOn(editor, tab))
        {
            INFO(placeOf(editor, *part) << "; the footer from " << footer.getY());
            if (!footerMayCover)
                CHECK(inWindow(editor, *part).getBottom() <= footer.getY());
            if (auto* label = dynamic_cast<juce::Label*>(part))
                CHECK((showsWhole(*label) || label->getTooltip().isNotEmpty()));
        }
    }
}

TEST_CASE("tabs: snapshots of every state 8.7 and 8.8 name on its tab at 100 and 150 percent", "[deck][editor][tabs][snapshot]")
{
    const juce::ScopedJuceInitialiser_GUI juce;
    REQUIRE(style::fontsEmbedded());
    const OwnSettings settings;
    const test::deck::LogFolder logs("tabs-snapshots-logs");
    Deck deck;
    Head head;
    head.playing = false;
    deck.prepare(head);
    auto editor = deck.openEditor();
    PrintPanel& panel = editor->printPanel();
    panel.setFolderForDisplay(pictureFolder());

    // A state on each tab where it shows: what holds in every state, then the pictures at 100 % and 150 %.
    const std::vector<Tab> everyTab(std::begin(kTabs), std::end(kTabs));
    int pictures = 0;
    const auto show = [&](const view::Inputs& in, const char* name, const std::vector<Tab>& tabs, bool footerMayCover = false) {
        for (const Tab tab : tabs)
        {
            INFO(name << " on " << nameOf(tab));
            editor->selectTab(tab);
            editor->showInputs(in);
            checkTab(*editor, tab, footerMayCover);
            for (const float scale : {1.0f, 1.5f})
            {
                snapshot(*editor, juce::String(name) + "-" + nameOf(tab), scale);
                ++pictures;
            }
        }
    };

    // ---- on all four tabs: THRU as a new instance has it, and TAPE looping ----

    show(thruAt(140.0), "20-thru-default", everyTab);
    CHECK(editor->currentView().badge.empty());
    CHECK(editor->footer().getHeight() == StatusFooter::kNormalHeight);

    // 8.7: TAPE on the Master, the project at 125, the result 140, looping four bars, the print armed.
    const view::Inputs loop = tapeLoop();
    show(loop, "21-tape-loop", everyTab);
    CHECK(editor->currentView().badge == "TRUE VARISPEED");
    CHECK(editor->currentView().state == "LOOP 4 bars - audio 2.3 s old (max 7.7 s) - next splice in 0:19");
    CHECK(editor->footer().detailLabel().getText() == "LOOP 4 bars - audio 2.3 s old (max 7.7 s) - next splice in 0:19");
    CHECK(editor->corridorMeter().headLabel() == "^ audio 2.30 s old   hearing bar 37.2, FL at 38.4");
    CHECK(editor->footer().getHeight() == StatusFooter::kNormalHeight);
    // Twice the size: nothing is cut at 200 % either.
    for (const Tab tab : {Tab::Speed, Tab::Live})
    {
        editor->selectTab(tab);
        snapshot(*editor, juce::String("21-tape-loop-") + nameOf(tab), 2.0f);
    }

    // The state of the layout's drawing (docs/design/deck-layout/layout-B-all-tabs.png): 140 -> 150, a loop of four
    // bars, the audio 4.05 s old, and the last export's print in the Print tab's list.
    {
        const juce::File folder = test::deck::freshDirectory("tabs-snapshots").getChildFile("beat");
        REQUIRE(folder.createDirectory().wasOk());
        const juce::File exported = folder.getChildFile("beat 2026-12-12 1551 [140-150bpm +119c Am 8A].wav");
        REQUIRE(exported.replaceWithText("a print"));
        view::Inputs drawn = tapeAt(140.0, 150.0, EngineState::Loop);
        loopOf(drawn, 4.0, 140.0);
        hearing(drawn, 33.8, 36.1);
        drawn.status.block.lag = 4.05 * kRate - 66.0;
        drawn.status.block.nextSpliceIn = static_cast<std::int64_t>(56.0 * kRate);
        drawn.status.block.slipReady = 1;
        drawn.status.block.reachMaxRate = 2.0;
        drawn.status.block.reachUnlimited = 1;
        drawn.settings.printArmed = true;
        drawn.status.printArmed = 1;
        exportDone(drawn, exported);
        show(drawn, "22-tape-loop-as-drawn", everyTab);
        CHECK(panel.tileCount() == 1);
        CHECK(editor->currentView().exportShort == "Your export also writes the 150.000 BPM print.");
    }

    // Hold to hear live, held: the pill is lit for as long as it is held.
    view::Inputs live = loop;
    live.status.block.hearLive = 1;
    editor->hearLiveButton().setToggleState(true, juce::dontSendNotification);
    show(live, "23-tape-loop-hear-live", {Tab::Live});
    CHECK(editor->currentView().hearLive);
    editor->hearLiveButton().setToggleState(false, juce::dontSendNotification);

    // ---- THRU: the calculator at the original tempo, and the Inspector at the new tempo (8.7) ----

    view::Inputs thru = tapeAt(125.0, 140.0, EngineState::Idle);
    thru.settings.mode = DeckMode::Thru;
    thru.status.mode = 0;
    thru.status.tapeEffective = 0;
    thru.status.block.tapeEngaged = 0;
    show(thru, "24-thru-calculator", {Tab::Speed});
    CHECK(editor->currentView().badge.empty());
    view::Inputs inspector = thru;
    inspector.settings.tempoRef = DeckSettings::TempoRef::New;
    inspector.settings.originalBpm = 125.0;
    inspector.settings.speedCents = 0.0;
    inspector.status.speedCents = 0.0;
    inspector.status.block.hostBpm = 140.0;
    inspector.status.effectiveBpm = 140.0;
    show(inspector, "25-thru-inspector", {Tab::Speed, Tab::Settings});
    CHECK(editor->currentView().newTempo);
    CHECK(onShow(*editor, partOn(*editor, Tab::Settings, "source.half")));

    // ---- 8.8: how the limits look ----

    // Cannot keep up, with the routes and their figures; the ruler shaded where the engine cannot go.
    view::Inputs starved = tapeAt(125.0, 140.0, EngineState::Starved);
    starved.status.block.playedRate = 1.0;
    starved.settings.lookaheadSec = 2.0;
    show(starved, "26-tape-starved", {Tab::Speed, Tab::Live});
    CHECK(editor->currentView().badge == "1.00x (STARVED)");
    CHECK(editor->currentView().shadeTo > editor->currentView().shadeFrom);
    CHECK(editor->footer().detailLabel().getText() == juce::String(editor->currentView().guide));

    // BANK counting down; BEHIND with the bar being heard; HOLDING with Return.
    view::Inputs bank = tapeAt(125.0, 140.0, EngineState::Bank);
    bank.status.block.bank = 0.62 * kRate;
    bank.status.block.reachMaxRate = 2.0;
    show(bank, "27-tape-bank", {Tab::Speed, Tab::Live});
    CHECK(editor->currentView().state.starts_with("BANK 0.62 s"));
    view::Inputs behind = tapeAt(150.0, 140.0, EngineState::Behind);
    behind.status.block.lag = 4.0 * kRate;
    hearing(behind, 37.2, 39.7);
    behind.status.block.ringFullIn = static_cast<std::int64_t>(14.0 * 60.0 * kRate);
    show(behind, "28-tape-behind", {Tab::Live});
    CHECK(editor->currentView().state == "BEHIND 4.00 s - hearing bar 37.2, FL at 39.7 - ring full in 14:00");
    CHECK(editor->footer().detailLabel().getText() == "BEHIND 4.00 s - hearing bar 37.2, FL at 39.7 - ring full in 14:00");
    view::Inputs holding = tapeAt(150.0, 150.0, EngineState::Holding);
    holding.status.block.lag = 4.0 * kRate;
    show(holding, "29-tape-holding", {Tab::Live});
    CHECK(editor->currentView().returnEnabled);
    CHECK(buttonOn(*editor, Tab::Live, "return").isEnabled());

    // PRE-ROLL (the loop's, and the lookahead's), PRIMING with its cause, LOOP NOT REPEATING.
    view::Inputs preRoll = tapeAt(140.0, 150.0, EngineState::PreRoll);
    loopOf(preRoll, 4.0, 140.0);
    preRoll.status.block.preRoll = 24275;
    preRoll.status.block.preRollLeft = 24275 - 4000;
    preRoll.status.block.preRollLoop = 1;
    preRoll.status.block.playedRate = 1.0;
    show(preRoll, "30-tape-pre-roll", {Tab::Live});
    view::Inputs lookahead = tapeAt(140.0, 150.0, EngineState::PreRoll);
    lookahead.settings.lookaheadSec = 2.0;
    lookahead.status.block.preRoll = static_cast<std::int64_t>(2.0 * kRate);
    lookahead.status.block.preRollLeft = static_cast<std::int64_t>(1.4 * kRate);
    lookahead.status.block.lookaheadPending = 1;
    show(lookahead, "31-tape-lookahead-pending", {Tab::Live});
    view::Inputs priming = tapeAt(140.0, 150.0, EngineState::Priming);
    loopOf(priming, 4.0, 140.0);
    priming.status.block.loopStatus = static_cast<int>(LoopStatus::Provisional);
    priming.status.block.primingLeft = static_cast<std::int64_t>(3.2 * kRate);
    priming.status.block.loopCause = static_cast<int>(LoopCause::HostLoopChanged);
    priming.status.block.playedRate = 1.0;
    show(priming, "32-tape-priming-pattern-changed", {Tab::Live});
    CHECK(editor->currentView().badge == "1.00x (PRIMING)");
    view::Inputs notRepeating = tapeAt(140.0, 150.0, EngineState::Starved);
    loopOf(notRepeating, 4.0, 140.0);
    notRepeating.status.block.notRepeating = 1;
    notRepeating.status.block.playedRate = 1.0;
    show(notRepeating, "33-tape-loop-not-repeating", {Tab::Speed, Tab::Live});
    CHECK(editor->footer().badgeLabel().getText() == "1.00x (STARVED)");
    CHECK(editor->footer().asideLabel().getText() == "LOOP NOT REPEATING");

    // The gestures: STOP held, a DIP, RETURN on its way.
    view::Inputs stopped = tapeAt(140.0, 140.0, EngineState::Gesture);
    stopped.status.block.gesture = static_cast<int>(GestureKind::Stopped);
    stopped.status.block.playedRate = 0.0;
    stopped.settings.stop = true;
    show(stopped, "34-gesture-stopped", {Tab::Live});
    CHECK(buttonOn(*editor, Tab::Live, "gesture.stop").getToggleState());
    view::Inputs dip = tapeAt(140.0, 140.0, EngineState::Gesture);
    dip.status.block.gesture = static_cast<int>(GestureKind::Dip);
    dip.status.block.gestureLeft = static_cast<std::int64_t>(1.2 * kRate);
    dip.status.block.playedRate = 0.5;
    show(dip, "35-gesture-dip", {Tab::Live});
    view::Inputs returning = tapeAt(140.0, 140.0, EngineState::Returning);
    returning.status.block.returnPending = 1;
    returning.status.block.returnBeatsLeft = 1.6;
    returning.status.block.lag = 0.8 * kRate;
    returning.status.block.playedRate = 1.0;
    show(returning, "36-returning", {Tab::Live});

    // STOPPED, with the one instruction that matters as the status; LOCKED; a MASTER export being captured.
    show(tapeAt(140.0, 150.0, EngineState::Stopped), "37-tape-stopped", {Tab::Speed, Tab::Live});
    CHECK(editor->currentView().badge == "STOPPED: 1.00x");
    CHECK(editor->footer().detailLabel().getText() == juce::String(editor->currentView().guide));
    // A speed past what TAPE plays (70 -> 150 is 2.14x): CLAMPED at 2.00x beside the badge (8.7's footer), and the
    // ruler's thumb at its end.
    view::Inputs clamped = tapeAt(70.0, 150.0, EngineState::Stopped);
    clamped.status.block.speedClamped = 1;
    show(clamped, "45-tape-stopped-clamped", {Tab::Speed});
    CHECK(editor->footer().asideLabel().getText() == "CLAMPED at 2.00x");
    show(tapeAt(140.0, 140.0, EngineState::Locked), "38-tape-locked", {Tab::Speed, Tab::Live});
    view::Inputs exporting = tapeAt(140.0, 150.0, EngineState::Idle);
    exporting.status.block.rendering = 1;
    exporting.status.block.tapeEngaged = 0;
    exporting.settings.printArmed = true;
    exporting.status.printArmed = 1;
    exporting.exportPrint.status = PrintService::ExportResult::Status::Capturing;
    show(exporting, "39-export-master-capturing", {Tab::Speed, Tab::Print});

    // 8.8, impossible to miss: PRINT INCOMPLETE on the tile and in the footer, the standing line, the automated-speed
    // line and the four sticky notes. This footer is taller than a tab can make room for: it covers the tab's last
    // rows, and is whole itself.
    view::Inputs incomplete = tapeAt(140.0, 150.0, EngineState::Locked);
    standingWarning(incomplete);
    incomplete.status.speedAutomated = 1;
    incomplete.status.notes = kNoteSpeedNotRendered | kNoteLateRenderDetection | kNoteEffectBacklogCut | kNoteEffectStarved;
    incomplete.status.effectCutSeconds = 0.6;
    incomplete.status.effectStarvedBar = 9.0;
    incomplete.settings.printArmed = true;
    incomplete.status.printArmed = 1;
    {
        auto& e = incomplete.exportPrint;
        e.status = PrintService::ExportResult::Status::Incomplete;
        e.file = juce::File(spool::test::deck::platformPath("C:\\Prints\\beat\\beat 2026-12-12 1412 [140-150bpm +119c].wav"));
        e.message = "PRINT INCOMPLETE: 1.71 s missing at bar 9 (a jump in the PPQ)";
        e.frames = static_cast<std::int64_t>(160.0 * kRate);
        e.sampleRate = 48000;
        e.peak = 0.93;
        e.notes.add("Speed moved during the export at bar 17; this print is at +119.44 c");
    }
    show(incomplete, "40-print-incomplete-notes", {Tab::Speed, Tab::Print}, true);
    CHECK(panel.exportTileText().contains("PRINT INCOMPLETE: 1.71 s missing at bar 9"));
    {
        LinesView& notes = editor->linesView();
        REQUIRE(editor->currentView().warnings.size() == 3);
        CHECK(editor->currentView().notes.size() == 4);
        CHECK(notes.placedAreas().size() == editor->currentView().warnings.size() + 4);
        CHECK(notes.dismissAreas().size() == 4);
        for (const auto& area : notes.placedAreas())
        {
            INFO("placed at " << area.toString().toStdString());
            CHECK(notes.getLocalBounds().contains(area));
            CHECK(editor->getLocalBounds().contains(editor->getLocalArea(&notes, area)));
        }
    }

    // No host tempo (8.8): HOST 120.000 MANUAL, and the note beside the tempos.
    view::Inputs noTempo = thru;
    noTempo.status.block.hostTempoValid = 0;
    noTempo.status.bpmManual = 1;
    show(noTempo, "41-no-host-tempo", {Tab::Speed});
    CHECK(editor->currentView().leftTag == "MANUAL");
    CHECK(editor->tempoNoteLabel().getText() == "the host sends no tempo");

    // Reopened from a TAPE save without "reopen in TAPE": THRU with the resume button; and "reopen in TAPE" on, with
    // the monitor trim at -3 dB.
    view::Inputs resumed = thru;
    resumed.status.resumePending = 1;
    resumed.status.resumeCents = centsOf(140.0 / 125.0);
    resumed.status.resumeArmed = 1;
    show(resumed, "42-reopened-resume", {Tab::Speed});
    CHECK(onShow(*editor, *withId(editor->controlsAlways(), "resume")));
    view::Inputs restore = loop;
    restore.settings.restoreTape = true;
    restore.settings.monitorTrimDb = -3.0;
    show(restore, "43-reopen-in-tape-trim", {Tab::Settings});
    CHECK(buttonOn(*editor, Tab::Settings, "restoreTape").getToggleState());

    // ---- STEP (8.5 "Steps"): the grid and the step buttons, on the Speed tab where the speed is changed ----

    // THRU, RESULT 150 at 140, the semitone grid: - and + go to +1 st and +2 st.
    show(result150(DeckSettings::Snap::Semitone), "46-step-semitone", {Tab::Speed});
    CHECK(buttonOn(*editor, Tab::Speed, "step.up").getTooltip() == "Up to +2 st: RESULT 157.145");
    // The key grid with the source's tuning (A4 = 442), on a landing: B min exactly.
    view::Inputs tuned = result150(DeckSettings::Snap::Key);
    tuned.settings.tuningCents = 7.85;
    tuned.settings.speedCents = 192.15;
    tuned.status.speedCents = 192.15;
    show(tuned, "47-step-key-tuned", {Tab::Speed});
    CHECK(editor->currentView().reading == "B min (10A) exactly");
    CHECK(buttonOn(*editor, Tab::Speed, "step.up").getTooltip() == "Up to C min (5A) exactly: RESULT 165.736");
    // TAPE at 2x: + greyed.
    view::Inputs twice = tapeAt(140.0, 280.0, EngineState::Locked);
    twice.settings.snap = DeckSettings::Snap::Semitone;
    show(twice, "48-step-tape-at-2x", {Tab::Speed});
    CHECK_FALSE(buttonOn(*editor, Tab::Speed, "step.up").isEnabled());
    CHECK(buttonOn(*editor, Tab::Speed, "step.down").isEnabled());
    // FL at the new tempo: both greyed, and the line beside them names FL's tempo.
    view::Inputs flippedSnap = newTempoThru();
    flippedSnap.settings.snap = DeckSettings::Snap::Semitone;
    show(flippedSnap, "49-step-new-tempo", {Tab::Speed});
    CHECK_FALSE(buttonOn(*editor, Tab::Speed, "step.up").isEnabled());
    CHECK_FALSE(buttonOn(*editor, Tab::Speed, "step.down").isEnabled());
    CHECK(labelOn(*editor, Tab::Speed, "key.advice").getText() == "set FL to 140.308 for exactly +2 st");
    // The key grid with no source key: it steps all the same, and names the landings in semitones.
    view::Inputs noKey = result150(DeckSettings::Snap::Key);
    noKey.settings.key = "";
    show(noKey, "52-step-key-no-source-key", {Tab::Speed});
    CHECK(buttonOn(*editor, Tab::Speed, "step.up").isEnabled());
    CHECK(buttonOn(*editor, Tab::Speed, "step.up").getTooltip() == "Up to +2 st exactly: RESULT 157.145");

    // A question over the window: the print format, asked from Settings.
    editor->selectTab(Tab::Settings);
    editor->showInputs(thru);
    panel.askFormat(false);
    REQUIRE(editor->questionBox().isAsking());
    CHECK(editor->questionBox().getBounds() == editor->getLocalBounds());
    for (const float scale : {1.0f, 1.5f})
        snapshot(*editor, "44-format-question-settings", scale);
    editor->questionBox().answer(-1);
    CHECK_FALSE(editor->questionBox().isAsking());

    // Three states on all four tabs, twenty-seven on the one or two tabs where they show, each at two sizes.
    CHECK(pictures == 2 * (3 * 4 + 35));
}

// ---- the README's moving picture ----

// docs/img/deck-demo.gif and the site's clip are these frames: the window drawn offscreen, as the snapshots above
// are, through a short scripted session on the Speed tab. THRU with FL at 140, then TAPE: the speed glides to 150, then
// STEP walks it up and down a semitone at a time (the audio looping when faster, falling behind when slower), and it
// glides back to THRU. Hidden from the normal runs. Make the frames with
//     spool_deck_tests "[.demo]"
// (<build>/snapshots/demo/frame-NNNN.png, 25 a second, at twice the window's size), then the media with
//     python tools/demo-media.py <build>/snapshots/demo
TEST_CASE("demo: the README's moving picture, frame by frame", "[.][demo]")
{
    const juce::ScopedJuceInitialiser_GUI juce;
    REQUIRE(style::fontsEmbedded());
    const OwnSettings settings;
    const test::deck::LogFolder logs("demo-frames-logs");
    Deck deck;
    Head head;
    head.playing = false;
    deck.prepare(head);
    auto editor = deck.openEditor();
    editor->selectTab(Tab::Speed);

    const juce::File folder = snapshotFolder().getChildFile("demo");
    REQUIRE(folder.deleteRecursively());
    REQUIRE(folder.createDirectory().wasOk());

    constexpr double kFps = 25.0;
    constexpr float kScale = 2.0f;
    int frame = 0;
    double t = 0.0;  // seconds into the session: the bars and the ages move with it

    const auto draw = [&](const view::Inputs& in) {
        editor->showInputs(in);
        const juce::Image image = editor->createComponentSnapshot(editor->getLocalBounds(), true, kScale, juce::SoftwareImageType{});
        const juce::File file = folder.getChildFile(juce::String::formatted("frame-%04d.png", frame++));
        juce::FileOutputStream out(file);
        REQUIRE(out.openedOk());
        juce::PNGImageFormat png;
        REQUIRE(png.writeImageToStream(image, out));
        t += 1.0 / kFps;
    };
    const auto hold = [&](const std::function<view::Inputs()>& state, double seconds) {
        for (int i = 0; i < juce::roundToInt(seconds * kFps); ++i)
            draw(state());
    };
    const auto ease = [](double x) { return x * x * (3.0 - 2.0 * x); };

    // THRU with FL at 140, the key A min, the semitone grid, the ruler at +/-16 %, the print armed: nothing is processed.
    const auto thru = [&] {
        view::Inputs in = thruAt(140.0);
        in.settings.key = "A min";
        in.settings.snap = DeckSettings::Snap::Semitone;
        in.settings.faderRange = "16";
        in.settings.projectName = "beat";
        in.settings.printArmed = true;
        in.status.printArmed = 1;
        return in;
    };
    // TAPE at `cents` from 140: looping four bars when faster, falling behind when slower, at rest when level.
    const auto tape = [&](double cents) {
        const EngineState state = cents > 0.5 ? EngineState::Loop : cents < -0.5 ? EngineState::Behind : EngineState::Locked;
        view::Inputs in = tapeAt(140.0, 140.0 * std::exp2(cents / 1200.0), state);
        in.settings.speedCents = cents;
        in.status.speedCents = cents;
        in.settings.snap = DeckSettings::Snap::Semitone;
        in.settings.faderRange = "16";
        in.settings.printArmed = true;
        in.status.printArmed = 1;
        auto& b = in.status.block;
        const double hostBar = 33.0 + t * 140.0 / 240.0;
        if (state == EngineState::Loop)
        {
            loopOf(in, 4.0, 140.0);
            const double old = 1.2 + 0.2 * t;
            hearing(in, hostBar - old * 140.0 / 240.0, hostBar);
            b.lag = old * kRate - 66.0;
            b.nextSpliceIn = static_cast<std::int64_t>(std::max(1.0, 41.0 - t) * kRate);
            b.slipReady = 1;
            b.reachMaxRate = 2.0;
            b.reachUnlimited = 1;
        }
        else if (state == EngineState::Behind)
        {
            const double behind = 0.6 + 0.35 * (t - 7.0);
            hearing(in, hostBar - behind * 140.0 / 240.0, hostBar);
            b.lag = behind * kRate - 66.0;
        }
        else
        {
            hearing(in, hostBar, hostBar);
            b.lag = 0.0;
        }
        return in;
    };

    hold(thru, 1.2);
    hold([&] { return tape(0.0); }, 0.6);
    const double to150 = centsOf(150.0 / 140.0);
    for (int i = 1; i <= 30; ++i)
        draw(tape(ease(i / 30.0) * to150));
    hold([&] { return tape(to150); }, 0.92);
    for (const double cents : {200.0, 300.0, 200.0, 100.0, 0.0, -100.0, -200.0})
        hold([&] { return tape(cents); }, 0.6);
    for (int i = 1; i <= 25; ++i)
        draw(tape(-200.0 * (1.0 - ease(i / 25.0))));
    hold(thru, 0.8);

    CHECK(frame == 30 + 15 + 30 + 23 + 7 * 15 + 25 + 20);
}
