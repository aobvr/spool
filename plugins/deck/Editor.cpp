#include "Editor.h"

#include "Processor.h"

#include "spool_core/Units.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <functional>

namespace spool::deck
{
    namespace ui = common::ui;
    namespace cs = common::strip;
    namespace tokens = common::ui::tokens;
    using Tone = cs::Tone;

    namespace
    {
        std::atomic<int> editorCount{0};

        // The key notation is the user's, like the print format: kept in the settings file (11.3).
        constexpr const char* kNotationKey = "keyNotation";

        juce::String fromStd(const std::string& text)
        {
            return juce::String::fromUTF8(text.data(), static_cast<int>(text.size()));
        }

        void setText(juce::Label& label, const juce::String& text)
        {
            if (label.getText() != text)
                label.setText(text, juce::dontSendNotification);
        }

        // A line of text in the window: no border, so it starts at its left edge.
        void styleLabel(juce::Label& label, const juce::Font& font, juce::Colour colour,
                        juce::Justification justification = juce::Justification::centredLeft)
        {
            label.setFont(font);
            label.setColour(juce::Label::textColourId, colour);
            label.setJustificationType(justification);
            label.setMinimumHorizontalScale(0.8f);
            label.setBorderSize(juce::BorderSize<int>(0));
            label.setInterceptsMouseClicks(false, false);
        }

        void styleButton(juce::Button& button, float height, const juce::String& tooltip = {})
        {
            button.getProperties().set("fontHeight", height);
            button.setTooltip(tooltip);
        }

        // A switch drawn silver while on (deck-style.md: "the armed or special state").
        void armedSwitch(juce::TextButton& button, float height, const juce::String& tooltip)
        {
            styleButton(button, height, tooltip);
            button.getProperties().set("armed", true);
            button.setClickingTogglesState(false);
        }

        int textWidth(const juce::Font& font, const juce::String& text)
        {
            return static_cast<int>(std::ceil(juce::GlyphArrangement::getStringWidth(font, text)));
        }

        // Every text being typed under a component is taken, as when its field loses the focus.
        void finishEdits(juce::Component& root)
        {
            std::vector<juce::Component::SafePointer<juce::Label>> editing;
            const std::function<void(juce::Component&)> collect = [&](juce::Component& c) {
                if (auto* label = dynamic_cast<juce::Label*>(&c); label != nullptr && label->isBeingEdited())
                    editing.emplace_back(label);
                for (auto* child : c.getChildren())
                    collect(*child);
            };
            collect(root);
            for (auto& label : editing)
                if (label != nullptr)
                    label->hideEditor(false);
        }

        // ---- the window at 100 % (docs/design/deck-layout.md) ----
        constexpr int kLeft = Editor::kMargin;
        constexpr int kRight = Editor::kWidth - Editor::kMargin;
        constexpr int kFullWidth = kRight - kLeft;
        constexpr int kTabTop = Editor::kTopBar + 8;  // a tab's first row
        constexpr float kWordmarkHeight = 28.0f;
        constexpr float kWordmarkBaseline = 43.0f;    // the top bar's parts are centred on y 34
        constexpr int kTabsLeft = 150;
        constexpr int kCaptionWidth = 84;             // a row's heading, on Live and Settings

        // Speed: the labels over the two tempos, the tempos, the readings and the key, the ruler, PRINT ON EXPORT.
        constexpr int kLabelsRow = 14;
        constexpr int kBpmRow = 70;
        constexpr float kLeftNumber = 18.0f;
        constexpr float kRightNumber = 60.0f;
        constexpr int kLeftNumberHeight = 26;
        constexpr int kNumberInset = 7;               // from the large number's box to its first digit
        constexpr int kTagGap = 5;                    // between a label and its tag
        constexpr int kArrowWidth = 34;
        constexpr int kBpmCaptionWidth = 36;
        constexpr int kBpmCaptionHeight = 16;
        constexpr int kHintRow = 17;
        constexpr int kHintRows = 3;
        constexpr int kReadingsTop = kTabTop + kLabelsRow + kBpmRow;
        constexpr int kReadingsHeight = 28;           // the readings, and the key beside them
        constexpr int kKeyWidth = 280;
        // STEP (8.5 "Steps"), under the readings: its heading, the grid's pills, - and +, and the key's advice at the
        // right. It stands over the ruler, so the ruler and PRINT ON EXPORT keep the places they had before it.
        constexpr int kStepTop = kReadingsTop + kReadingsHeight;
        constexpr int kStepRow = 26;
        constexpr int kStepPill = 24;
        constexpr int kStepHeadingGap = 10;           // from STEP to the grid's pills
        constexpr int kStepButtonsGap = 12;           // from the pills to -
        constexpr int kStepButtonWidth = 30;
        constexpr int kAdviceLeft = kRight - kKeyWidth + 30;  // under the key's field, while the advice is short
        constexpr int kAdviceGap = 16;                // at least this far after +
        constexpr int kAdviceLift = 2;                // its middle over the row's, clear of the value over the thumb
        constexpr int kFaderTop = kStepTop + kStepRow + 2;
        constexpr int kArmRow = 32;
        constexpr float kArmFont = 12.5f;

        // Live: the meter, then its rows.
        constexpr int kMeterHeight = 78;
        constexpr int kLiveRow = 26;
        constexpr int kGesturesRow = 30;

        // Settings: rows of 30 px in two columns, then two rows over both. Each of those two ends in a quiet readout.
        constexpr int kSettingsRow = 30;
        constexpr int kLeftColumn = 372;
        constexpr int kColumnGap = 24;
        constexpr int kRangeRow = 6;                  // the ranges; the latency
        constexpr int kPrintRow = 7;                  // the print's role and format; the version
        constexpr int kReadout = 16;
    }

    int Editor::liveEditors() noexcept
    {
        return editorCount.load();
    }

    Editor::Editor(Processor& processorIn)
        : AudioProcessorEditor(processorIn),
          processor(processorIn),
          print(processorIn, question)
    {
        ++editorCount;
        setLookAndFeel(&lookAndFeel);
        setOpaque(true);

        const juce::String storedNotation = processor.printService().settings().get(kNotationKey).toString();
        window.notation = storedNotation == "camelot" ? keys::Notation::CamelotFirst : keys::Notation::NoteNames;
        // The tab this instance last showed; a number that is no tab opens on Speed.
        const int storedTab = processor.editorTab();
        tab = storedTab >= 0 && storedTab <= static_cast<int>(Tab::Settings) ? static_cast<Tab>(storedTab) : Tab::Speed;

        // ---- the top bar: the wordmark is painted; the identity, the tabs and the mode are parts ----
        styleLabel(identity, ui::headingFont(10.0f), tokens::slate);
        identity.setText(SPOOL_IDENTITY_DEV ? "DEV" : "", juce::dontSendNotification);
        tabs.setSelected(static_cast<int>(tab));
        tabs.onSelect = [this](int index) { selectTab(static_cast<Tab>(index)); };
        mode.setTooltipAt(0, "THRU: audio passes untouched, 66 samples late; the strip is a calculator");
        mode.setTooltipAt(1, "TAPE: true varispeed of the live input (FL stays at the original tempo)");
        mode.onChoose = [this](int index) { pressMode(index == 1 ? DeckMode::Tape : DeckMode::Thru); };

        // ---- Speed: the two tempos ----
        for (ui::Caption* label : {&leftLabel, &rightLabel})
        {
            // Section headings, starting where their number's first digit does (the left one: layoutBpmRow).
            label->setFont(ui::headingFont(11.0f));
            label->setColour(juce::Label::textColourId, tokens::slate);
            label->setBorderSize(juce::BorderSize<int>(0, kNumberInset, 0, 0));
        }
        styleLabel(leftTag, ui::styleFont(ui::Face::SemiBold, 10.5f, 0.06f), tokens::steel);
        styleLabel(rightTag, ui::styleFont(ui::Face::SemiBold, 10.5f, 0.06f), tokens::steel);
        left.setFontHeight(kLeftNumber);
        left.setTextFromLeft(kNumberHang);
        right.setDisplayStyle(kRightNumber);
        left.onCommit = [this](const juce::String& text) { applyEdit(view::typeLeft(inputs(), text.toStdString())); };
        right.onCommit = [this](const juce::String& text) {
            const view::Inputs in = inputs();
            applyEdit(view::atNewTempo(in) ? view::typeHostBpm(in, text.toStdString()) : view::typeResult(in, text.toStdString()));
        };
        left.setTooltip("SOURCE: the material's own tempo (typing it changes RESULT only). ORIGINAL at the new tempo");
        right.setTooltip("RESULT: type a tempo to solve for the speed");
        arrow.setJustificationType(juce::Justification::centred);
        styleLabel(tempoNote, ui::font(12.5f), tokens::red);
        styleLabel(hint, ui::font(12.5f), tokens::silver, juce::Justification::topLeft);

        // ---- Speed: the readings, the key, the ruler (their tuning parts and the ranges are on Settings) ----
        const auto totalTyped = [this](cs::Field field, const juce::String& text) {
            applyEdit(view::typeTotal(inputs(), field, text.toStdString()));
        };
        const auto hzFromTyped = [this](const juce::String& text) { applyEdit(view::typeHzFrom(inputs(), text.toStdString())); };
        const auto hzToTyped = [this](const juce::String& text) { applyEdit(view::typeHzTo(inputs(), text.toStdString())); };
        const auto hzPreset = [this](int preset) {
            const view::Inputs in = inputs();
            applyEdit(preset < 0 ? view::resetHzFrom(in) : view::chooseHzPreset(in, static_cast<std::size_t>(preset)));
        };
        for (ui::TotalRow* row : {&total, &tuningHz})
        {
            row->onTotalTyped = totalTyped;
            row->onHzFromTyped = hzFromTyped;
            row->onHzToTyped = hzToTyped;
            row->onHzPreset = hzPreset;
        }
        for (common::KeyView* keyView : {&key, &tuningKey})
        {
            keyView->onKeyTyped = [this](const juce::String& text) { applyEdit(view::typeKey(inputs(), text.toStdString())); };
            keyView->onTuningTyped = [this](const juce::String& text) { applyEdit(view::typeTuning(inputs(), text.toStdString())); };
        }
        // The key's advice, as the key's own part draws it: its text starts 5 px in, under the key field's.
        styleLabel(keyAdvice, ui::font(13.0f), tokens::steel);
        keyAdvice.setBorderSize(juce::BorderSize<int>(0, 5, 0, 0));

        fader.fader.onDragStart = [this] {
            dragging = true;
            processor.beginSpeedGesture();
        };
        fader.fader.onMove = [this](double percent, bool fine) {
            const view::Edit e = view::faderTo(inputs(), percent, fine);
            if (e.speedCents)
            {
                processor.dragSpeedCents(*e.speedCents);
                fader.fader.setValue(cs::percentForCents(*e.speedCents));
            }
            refresh();
        };
        fader.fader.onDragEnd = [this] {
            dragging = false;
            processor.endSpeedGesture();
            refresh();
        };
        fader.fader.onReset = [this] { applyEdit(view::faderReset(inputs())); };
        // A notch of the wheel: one step, or with Shift one fine step, each one edit (8.5 "Steps").
        fader.fader.onStep = [this](int direction, bool fine) {
            if (!dragging)
                applyEdit(view::wheelStep(inputs(), direction, fine));
        };

        // ---- Speed: STEP, the snap's grid and the two step buttons (8.5 "Steps") ----
        step.setTooltipAt(0, "Step by 1 %. The ruler moves freely");
        step.setTooltipAt(1, "Step by a semitone. The ruler keeps to whole semitones");
        step.setTooltipAt(2, "Step from key to key, in tune for the source's tuning (KEY TUNING on Settings). The ruler keeps "
                             "to them");
        step.onChoose = [this](int index) {
            const auto setting = index == 1 ? DeckSettings::Snap::Semitone : index == 2 ? DeckSettings::Snap::Key : DeckSettings::Snap::Off;
            applyEdit(view::chooseSnap(inputs(), setting));
        };
        for (StepButton* button : {&stepDown, &stepUp})
        {
            const int direction = button == &stepUp ? 1 : -1;
            styleButton(*button, 13.0f);
            button->onClick = [this, direction] { applyEdit(view::stepSpeed(inputs(), direction)); };
            // After a click the button has the keyboard: Up and Down step, with Shift one fine step; not mid-drag.
            button->onKey = [this](int keyDirection, bool fine) {
                if (!dragging)
                    applyEdit(view::wheelStep(inputs(), keyDirection, fine));
            };
        }
        ranges.ranges.onChoose = [this](int index) { applyEdit(view::chooseRange(inputs(), static_cast<std::size_t>(index))); };
        ranges.onCustomTyped = [this](const juce::String& text) { applyEdit(view::typeCustomRange(inputs(), text.toStdString())); };

        // ---- Speed: PRINT ON EXPORT, the Print tab's switch ----
        armedSwitch(armSpeed, kArmFont, print.armButton().getTooltip());
        armSpeed.onClick = [this] { print.pressArm(); };
        styleLabel(armSentence, ui::font(13.0f), tokens::steel);

        // ---- Live: the corridor's controls ----
        lookahead.setValueWidth(60);
        lookahead.setFontHeight(13.5f);
        lookahead.setTooltip("Lookahead: silence after each start or seek while a bank fills, which a speed-up then spends (6.6.2)");
        lookahead.onCommit = [this](const juce::String& text) { applyEdit(view::typeLookahead(inputs(), text.toStdString())); };
        styleLabel(lookaheadNote, ui::font(12.5f), tokens::steel);
        loop.setTooltipAt(0, "Loop slip from FL's loop points, confirmed by a wrap or the audio");
        loop.setTooltipAt(1, "No loop slip");
        loop.setTooltipAt(2, "A loop length typed in bars (Live's Session view)");
        loop.onChoose = [this](int index) {
            applyEdit(view::chooseLoop(inputs(), index == 1 ? DeckSettings::LoopSlip::Off
                                                 : index == 2 ? DeckSettings::LoopSlip::Typed
                                                              : DeckSettings::LoopSlip::Auto));
        };
        loopBars.setValueWidth(40);
        loopBars.setFontHeight(13.5f);
        loopBars.setTooltip("The loop's length in bars, 1 .. 64");
        loopBars.onCommit = [this](const juce::String& text) { applyEdit(view::typeLoopBars(inputs(), text.toStdString())); };
        styleButton(reprime, 12.5f, "Re-prime: forget the loop and start detecting it again (6.6.4)");
        reprime.onClick = [this] {
            processor.requestReprime();
            refresh();
        };
        styleButton(hearLive, 12.5f, "Hold to hear the live signal (THRU) while TAPE carries on underneath (6.6.6)");
        hearLive.onHold = [this](bool held) { holdHearLive(held); };
        styleButton(returnButton, 12.5f, "Return to rest: back in sync with FL now, behind a crossfade");
        returnButton.onClick = [this] {
            processor.requestReturn();
            refresh();
        };

        // ---- Live: the gestures (6.7), each also a host parameter ----
        armedSwitch(stopGesture, 12.5f, "Tape stop: on stops the tape over the stop time, off starts it again (the Tape stop parameter)");
        stopGesture.onClick = [this] {
            processor.setGestureSwitch(Processor::GestureButton::Stop, !processor.gestureSwitch(Processor::GestureButton::Stop));
            refresh();
        };
        styleButton(dipGesture, 12.5f, "Dip: the speed drops for the dip's length, then catches up exactly (the Dip parameter)");
        dipGesture.onClick = [this] {
            processor.pressGesture(Processor::GestureButton::Dip);
            refresh();
        };
        bendGesture.onBend = [this](double amount) { processor.beginBend(amount); };
        bendGesture.onRelease = [this] { processor.endBend(); };
        styleButton(returnGesture, 12.5f, "Return on the next bar or beat as heard (the Return parameter)");
        returnGesture.onClick = [this] {
            processor.pressGesture(Processor::GestureButton::Return);
            refresh();
        };
        styleLabel(liveNote, ui::font(12.5f), tokens::steel);

        // ---- Settings: the left column ----
        tempoRef.setTooltipAt(0, "FL plays at the material's own tempo; the Deck's speed is the varispeed (TAPE, Print)");
        tempoRef.setTooltipAt(1, "FL is already at the new tempo (Resample clips): the Deck reads what happened");
        tempoRef.onChoose = [this](int index) { pressTempoRef(index == 1); };
        styleButton(equalsHost, 12.5f, "SOURCE follows FL's tempo");
        equalsHost.onClick = [this] {
            const view::Inputs in = inputs();
            applyEdit(view::atNewTempo(in) ? view::originalEqualsHost(in) : view::sourceEqualsHost(in));
        };
        styleButton(manual, 12.5f, "Use the manual tempo even when the host sends one");
        manual.onClick = [this] {
            const view::Inputs in = inputs();
            applyEdit(view::setManualForce(in, !in.settings.manualForce));
        };
        styleButton(half, 12.5f, "Halve ORIGINAL");
        half.onClick = [this] { applyEdit(view::originalHalf(inputs())); };
        styleButton(twice, 12.5f, "Double ORIGINAL");
        twice.onClick = [this] { applyEdit(view::originalDouble(inputs())); };
        placementButtons.setTooltipAt(0, "From the track name the host sends");
        placementButtons.onChoose = [this](int index) {
            const PlacementSetting setting = index == 1 ? PlacementSetting::Master : index == 2 ? PlacementSetting::Track
                                                                                               : PlacementSetting::Auto;
            applyEdit(view::choosePlacement(inputs(), setting));
        };
        styleLabel(placement, ui::styleFont(ui::Face::Medium, 12.0f), tokens::light);
        glide.setValueWidth(52);
        glide.setFontHeight(13.5f);
        glide.setTooltip("Glide: how fast a speed change is followed, 5 .. 2000 ms");
        glide.onCommit = [this](const juce::String& text) { applyEdit(view::typeGlide(inputs(), text.toStdString())); };
        notation.setTooltipAt(0, "Keys as note names first: \"Bb min (3A)\"");
        notation.setTooltipAt(1, "Keys as Camelot codes first, as in rekordbox: \"3A (Bb min)\"");
        notation.onChoose = [this](int index) { setNotation(index == 1 ? keys::Notation::CamelotFirst : keys::Notation::NoteNames); };
        for (int i = 0; i < 4; ++i)
            trim.setTooltipAt(i, "Monitor trim: TAPE's live output only, never a print or FL's export (6.6.6)");
        trim.onChoose = [this](int index) {
            applyEdit(view::chooseTrim(inputs(), view::kTrimSteps[static_cast<std::size_t>(std::clamp(index, 0, 3))]));
        };

        // ---- Settings: the right column ----
        ring.setValueWidth(52);
        ring.setFontHeight(13.5f);
        ring.setTooltip("The ring's length, 10 .. 300 s: how far behind a slow-down can fall, and the longest loop slip can "
                        "use (used from the next stop)");
        ring.onCommit = [this](const juce::String& text) { applyEdit(view::typeRing(inputs(), text.toStdString())); };
        armedSwitch(restoreTape, 12.0f, "Reopen in TAPE: a project saved in TAPE opens in TAPE, armed as saved. Off: it opens in "
                                        "THRU with a resume button (11.2)");
        restoreTape.onClick = [this] { applyEdit(view::setRestoreTape(inputs(), !current.restoreTape)); };
        armedSwitch(reportLookahead, 12.0f, "Report the lookahead to the host as latency (at most 0.50 s), so a bus stays "
                                            "aligned with the other tracks");
        reportLookahead.onClick = [this] { applyEdit(view::setReportLookahead(inputs(), !current.reportLookahead)); };
        styleLabel(outputPeak, ui::valueFont(13.0f), tokens::steel);
        outputPeak.setTooltip("The Deck's output peak, held for 1.5 s: resampling a limited master can go over 0 dBFS");

        // ---- Settings: the readouts at the right of the last two rows. The latency is a reading (steel); the version
        // is the quietest text of the window (slate) ----
        styleLabel(latency, ui::styleFont(ui::Face::Medium, 11.5f, 0.02f, true), tokens::steel, juce::Justification::centredRight);
        latency.setTooltip("The latency the Deck reports to the host, at the current sample rate");
        styleLabel(version, ui::styleFont(ui::Face::Medium, 11.5f, 0.02f, true), tokens::slate, juce::Justification::centredRight);
        version.setText(juce::String("version ") + JucePlugin_VersionString, juce::dontSendNotification);

        // A row's heading starts at the margin.
        for (ui::Caption* caption : {&stepCaption, &lookaheadCaption, &loopCaption, &tapeCaption, &gesturesCaption, &flIsAt,
                                     &sourceCaption, &placementCaption, &glideCaption, &notationCaption, &trimCaption, &tuningHzCaption,
                                     &tuningKeyCaption, &ringCaption, &reopenCaption, &reportCaption, &peakCaption,
                                     &rangeCaption, &printCaption})
            caption->setBorderSize(juce::BorderSize<int>(0, 0, 0, 2));

        // ---- the footer, the resume button over its status row, the print panel, questions ----
        statusFooter.onDismiss = [this](std::uint32_t bit) {
            processor.clearNotes(bit);
            refresh();
        };
        armedSwitch(resume, 12.5f, "Reopened in THRU from a TAPE save (11.2): press to play TAPE again");
        resume.setToggleState(true, juce::dontSendNotification);
        resume.onClick = [this] {
            processor.resumeTape();
            refresh();
        };
        print.onEdit = [this](const view::Edit& e) { applyEdit(e); };

        // The names the window's tests find the parts by.
        const auto name = [](juce::Component& part, const char* id) { part.setComponentID(id); };
        name(identity, "identity");
        name(tabs, "tabs");
        name(mode, "mode");
        name(statusFooter, "footer");
        name(cover, "cover");
        name(resume, "resume");
        name(leftLabel, "bpm.leftLabel");
        name(leftTag, "bpm.leftTag");
        name(rightLabel, "bpm.rightLabel");
        name(rightTag, "bpm.rightTag");
        name(left, "bpm.left");
        name(right, "bpm.right");
        name(tempoNote, "bpm.tempoNote");
        name(hint, "bpm.hint");
        name(total, "readings");
        name(key, "key");
        name(keyAdvice, "key.advice");
        name(stepCaption, "step.caption");
        name(step, "step");
        name(stepDown, "step.down");
        name(stepUp, "step.up");
        name(fader, "fader");
        name(armSpeed, "arm.speed");
        name(armSentence, "arm.sentence");
        name(corridor, "corridor");
        name(lookahead, "lookahead");
        name(lookaheadNote, "lookahead.note");
        name(loop, "loop");
        name(loopBars, "loop.bars");
        name(reprime, "reprime");
        name(hearLive, "hearLive");
        name(returnButton, "return");
        name(stopGesture, "gesture.stop");
        name(dipGesture, "gesture.dip");
        name(bendGesture, "gesture.bend");
        name(returnGesture, "gesture.return");
        name(liveNote, "live.note");
        name(print, "print");
        name(tempoRef, "tempoRef");
        name(equalsHost, "source.equalsHost");
        name(manual, "source.manual");
        name(half, "source.half");
        name(twice, "source.twice");
        name(placementButtons, "placement.buttons");
        name(placement, "placement.text");
        name(glide, "glide");
        name(notation, "notation");
        name(trim, "trim");
        name(tuningHz, "tuning.hz");
        name(tuningKey, "tuning.key");
        name(ring, "ring");
        name(restoreTape, "restoreTape");
        name(reportLookahead, "lookahead.report");
        name(outputPeak, "outputPeak");
        name(ranges, "ranges");
        name(print.roleControl(), "print.role");
        name(print.formatControl(), "print.format");
        name(latency, "latency");
        name(version, "version");

        // The tabs' parts first, then the top bar and the footer, which is in front of every tab; the resume button
        // is over the footer, and a question over everything.
        for (const Tab each : {Tab::Speed, Tab::Live, Tab::Print, Tab::Settings})
            for (juce::Component* part : controlsOn(each))
                addChildComponent(part);
        addChildComponent(cover);
        for (juce::Component* part : {static_cast<juce::Component*>(&identity), static_cast<juce::Component*>(&tabs),
                                      static_cast<juce::Component*>(&mode), static_cast<juce::Component*>(&statusFooter)})
            addAndMakeVisible(part);
        addChildComponent(resume);
        addChildComponent(question);

        measureSpeed();
        setSize(kWidth, kHeight);
        showTab();
        refresh();
        startTimerHz(30);
    }

    Editor::~Editor()
    {
        stopTimer();
        if (dragging)
            processor.endSpeedGesture();
        // A held button lets go with the window.
        processor.setHearLive(false);
        processor.endBend();
        question.dismiss();
        setLookAndFeel(nullptr);
        --editorCount;
    }

    // ---- the tabs ----

    juce::Rectangle<int> Editor::bodyArea() const noexcept
    {
        return {kLeft, kTopBar, kFullWidth, kHeight - kTopBar - StatusFooter::kNormalHeight};
    }

    std::vector<juce::Component*> Editor::controlsOn(Tab which)
    {
        switch (which)
        {
        case Tab::Speed:
            return {&leftLabel, &leftTag, &rightLabel, &rightTag, &left, &arrow, &right, &bpmCaption, &tempoNote, &hint,
                    &total, &key, &stepCaption, &step, &stepDown, &stepUp, &keyAdvice, &fader, &armSpeed, &armSentence};
        case Tab::Live:
            return {&corridor, &lookaheadCaption, &lookahead, &lookaheadUnit, &lookaheadNote, &loopCaption, &loop, &loopBars,
                    &loopBarsUnit, &tapeCaption, &reprime, &hearLive, &returnButton, &gesturesCaption, &stopGesture,
                    &dipGesture, &bendGesture, &returnGesture, &liveNote};
        case Tab::Print:
            return {&print};
        case Tab::Settings:
            return {&flIsAt, &tempoRef, &sourceCaption, &equalsHost, &manual, &half, &twice, &placementCaption,
                    &placementButtons, &placement, &glideCaption, &glide, &glideUnit, &notationCaption, &notation, &trimCaption,
                    &trim, &trimUnit,
                    &tuningHzCaption, &tuningHz, &tuningKeyCaption, &tuningKey, &ringCaption, &ring, &ringUnit,
                    &reopenCaption, &restoreTape, &reportCaption, &reportLookahead, &peakCaption, &outputPeak,
                    &rangeCaption, &ranges, &printCaption, &print.roleControl(), &printsFor, &print.formatControl(),
                    &latency, &version};
        }
        return {};
    }

    std::vector<juce::Component*> Editor::controlsAlways()
    {
        return {&identity, &tabs, &mode, &cover, &statusFooter, &resume};
    }

    void Editor::selectTab(Tab next)
    {
        if (next == tab)
            return;

        // What the tab being left was in the middle of is finished first: a text being typed is taken, and what is
        // held on Live lets go.
        finishEdits(*this);
        if (tab == Tab::Live)
        {
            hearLive.setState(juce::Button::buttonNormal);
            processor.setHearLive(false);
            bendGesture.release();
        }

        tab = next;
        processor.setEditorTab(static_cast<int>(tab));
        tabs.setSelected(static_cast<int>(tab));
        showTab();
        repaint();
    }

    void Editor::showTab()
    {
        for (const Tab each : {Tab::Speed, Tab::Live, Tab::Print, Tab::Settings})
            for (juce::Component* part : controlsOn(each))
                part->setVisible(each == tab);
        // /2 and x2 are ORIGINAL's: there only with FL at the new tempo.
        half.setVisible(tab == Tab::Settings && current.newTempo);
        twice.setVisible(tab == Tab::Settings && current.newTempo);
        hintToFooter();
    }

    // ---- reading the processor ----

    view::Inputs Editor::inputs() const
    {
        view::Inputs in;
        in.settings = processor.settings();
        in.status = processor.status();
        in.window = window;
        in.printAnalysis = processor.printAnalysis();
        in.exportPrint = processor.printService().exportResult();
        in.exportAnalysis = processor.analysisService().captureResult();
        return in;
    }

    void Editor::timerCallback()
    {
        refresh();
    }

    void Editor::refresh()
    {
        const view::Inputs in = inputs();
        const double bh = view::hostBpm(in);
        const juce::uint32 now = juce::Time::getMillisecondCounter();

        // 6.2: a host tempo step with a speed says that RESULT follows FL's tempo (SOURCE on "= host") and, in TAPE, that
        // FL's tempo and the Deck's speed both apply. A flip's own hint stays.
        if (lastHostBpm > 0.0 && !hintClearsAtBpm.has_value())
            if (const std::string follow = view::tempoFollowHint(in, lastHostBpm); !follow.empty())
                showHint(follow, Tone::Hint, std::nullopt, 8000);
        lastHostBpm = bh;
        if (hintClearsAtBpm.has_value() && std::abs(bh - *hintClearsAtBpm) < 0.0005)
            showHint({}, Tone::Hint, std::nullopt, 0);
        if (hintUntil != 0 && now >= hintUntil)
            showHint({}, Tone::Hint, std::nullopt, 0);

        current = view::makeView(in);
        window.keyBoth = current.readingBoth;
        update(current);
        print.refresh(current, in);
        mirrorArm();
        layoutPrintRow();
        layoutCover();

        // The live output peak, held for 1.5 s (6.6.6).
        const float peak = processor.takeOutputPeak();
        if (peak >= heldPeak || now >= peakHoldUntil)
        {
            heldPeak = peak;
            peakHoldUntil = now + 1500;
        }
        setText(outputPeak, fromStd(view::dbfsText(heldPeak)));
        outputPeak.setColour(juce::Label::textColourId, heldPeak > 1.0f ? tokens::red : tokens::steel);
    }

    void Editor::showInputs(const view::Inputs& in)
    {
        current = view::makeView(in);
        update(current);
        print.refresh(current, in);
        mirrorArm();
        layoutPrintRow();
        layoutCover();
    }

    void Editor::update(const view::View& v)
    {
        // The top bar.
        mode.setSelected(v.tape ? 1 : 0);

        // ---- Speed: the two tempos with their labels, each tag after its label unless it only repeats it ----
        setText(leftLabel, fromStd(v.leftLabel));
        setText(leftTag, fromStd(v.leftTag == v.leftLabel ? std::string() : v.leftTag));
        leftTag.setColour(juce::Label::textColourId, ui::toneColour(v.leftTagTone));
        left.setText(fromStd(v.leftValue));
        left.setPlaceholder(v.newTempo ? "type it" : "");
        left.setQuiet(!v.leftValue.empty());  // an ORIGINAL not typed yet shows its box
        setText(rightLabel, fromStd(v.rightLabel));
        setText(rightTag, fromStd(v.rightTag == v.rightLabel ? std::string() : v.rightTag));
        rightTag.setColour(juce::Label::textColourId, ui::toneColour(v.rightTagTone));
        right.setText(fromStd(v.rightValue));
        right.setEditable(v.rightEditable);
        setText(tempoNote, fromStd(v.tempoNote));
        layoutBpmRow();

        // ---- the readings and the key (Speed), their tuning (Settings) ----
        const ui::TotalRow::Content totals{fromStd(v.totals.percent), fromStd(v.totals.semitones), fromStd(v.totals.semitonesAndCents),
                                           fromStd(v.totals.cents), fromStd(v.totals.ratio), fromStd(v.hzFrom), fromStd(v.hzTo)};
        total.setContent(totals);
        tuningHz.setContent(totals);
        // The key's advice (9.1) has lines of its own, each long enough for it: the nearest landing under the key, at
        // the right of STEP's line, and how to keep the project's tempo under the ruler (below). At the new tempo with
        // a snap, the snap's advice says what the landing says, phrased for the snap (8.5).
        const common::KeyView::Content keyContent{fromStd(v.typedKey), fromStd(v.tuning), fromStd(v.reading), fromStd(v.a4), {},
                                                  Tone::Normal};
        key.setContent(keyContent);
        tuningKey.setContent(keyContent);
        setText(keyAdvice, fromStd(v.snapAdvice.empty() ? v.landing : v.snapAdvice));
        layoutAdvice();

        // ---- STEP (Speed): the grid, which is the snap, and each button with where it goes or why it cannot ----
        step.setSelected(static_cast<int>(v.snap));
        const auto stepButton = [](juce::Button& button, bool enabled, const std::string& tip) {
            button.setEnabled(enabled);
            if (const juce::String text = fromStd(tip); button.getTooltip() != text)
                button.setTooltip(text);
        };
        // A button that greys out while it has the keyboard (Up held to TAPE's 2x) hands it to the other one, if that
        // one can step: greying out alone would give the keyboard away, and the host would take Up and Down.
        if (v.stepDownEnabled)
            stepDown.setEnabled(true);
        if (v.stepUpEnabled)
            stepUp.setEnabled(true);
        if (!v.stepUpEnabled && v.stepDownEnabled && stepUp.hasKeyboardFocus(false))
            stepDown.grabKeyboardFocus();
        if (!v.stepDownEnabled && v.stepUpEnabled && stepDown.hasKeyboardFocus(false))
            stepUp.grabKeyboardFocus();
        stepButton(stepDown, v.stepDownEnabled, v.stepDownTip);
        stepButton(stepUp, v.stepUpEnabled, v.stepUpTip);

        // ---- the ruler (Speed) and its ranges (Settings) ----
        fader.fader.setRange(v.faderLow, v.faderHigh, v.faderStep);
        fader.fader.setValue(v.faderPercent);
        fader.fader.setValueText(fromStd(v.faderText));
        fader.fader.setEndTexts(fromStd(v.faderLowText), fromStd(v.faderHighText));
        fader.fader.setShading(v.shadeFrom, v.shadeTo);
        fader.fader.setUnreachableBelow(v.unreachableBelow);
        // Under the ruler: TAPE's bank, or with FL at the new tempo how to keep the project's tempo. TAPE needs FL at
        // the original tempo, so one of them at most is there.
        juce::String underRuler = fromStd(v.bankText);
        if (!v.keepTempo.empty())
            underRuler << (underRuler.isEmpty() ? "" : "     ") << fromStd(v.keepTempo);
        setText(fader.side, underRuler);
        ranges.ranges.setSelected(static_cast<int>(v.rangeIndex));
        ranges.custom.setText(fromStd(v.customPercent));

        // ---- Live: the meter and the corridor's controls. In THRU they stay where they are, disabled ----
        const bool tape = v.corridorVisible;
        CorridorMeter::Content meter;
        meter.tape = tape;
        meter.ringSeconds = v.ringSeconds;
        meter.headSeconds = v.headSeconds;
        meter.restSeconds = v.restSeconds;
        meter.loopSeconds = v.loopSeconds;
        meter.text = fromStd(v.corridorText);
        meter.loopText = fromStd(v.loopText);
        meter.hearing = fromStd(v.hearing);
        meter.note = fromStd(v.meterNote);
        meter.thruText = "THRU: the input passes through, 66 samples late.";
        meter.tone = v.corridorTone;
        corridor.setContent(meter);
        lookahead.setText(fromStd(v.lookahead));
        {
            juce::String note = fromStd(v.lookaheadBuys);
            if (!v.lookaheadTag.empty())
                note = fromStd(v.lookaheadTag) + "    " + note;
            setText(lookaheadNote, note);
            lookaheadNote.setColour(juce::Label::textColourId, v.lookaheadTag.empty() ? tokens::steel : ui::toneColour(v.lookaheadTagTone));
        }
        loop.setSelected(static_cast<int>(v.loopSetting));
        loopBars.setText(fromStd(v.loopBars));
        lookahead.setEnabled(tape);
        loop.setEnabled(tape);
        loopBars.setEnabled(tape);
        reprime.setEnabled(tape && v.reprimeEnabled);
        hearLive.setEnabled(tape);
        returnButton.setEnabled(tape && v.returnEnabled);

        // The gestures.
        stopGesture.setButtonText(fromStd(v.stopLabel));
        stopGesture.setToggleState(v.stopOn, juce::dontSendNotification);
        dipGesture.setButtonText(fromStd(v.dipLabel));
        bendGesture.setLabel(fromStd(v.bendLabel));
        returnGesture.setButtonText(fromStd(v.returnLabel));
        for (juce::Component* c : std::initializer_list<juce::Component*>{&stopGesture, &dipGesture, &bendGesture, &returnGesture})
            c->setEnabled(tape && (v.gesturesEnabled || (c == &stopGesture && v.stopOn)));
        setText(liveNote, !tape ? juce::String("Live controls work in TAPE.")
                          : v.gesturesEnabled ? juce::String()
                                              : juce::String("the gestures act while TAPE plays"));

        // ---- Settings ----
        tempoRef.setSelected(v.newTempo ? 1 : 0);
        tempoRef.setEnabledAt(1, v.newTempoAllowed || v.newTempo);
        tempoRef.setTooltipAt(1, v.newTempoAllowed ? "FL is already at the new tempo (Resample clips): the Deck reads what happened"
                                                   : "TAPE needs FL at the original tempo");
        equalsHost.setToggleState(!v.newTempo && v.sourceIsHost, juce::dontSendNotification);
        manual.setToggleState(v.manualForce, juce::dontSendNotification);
        half.setVisible(tab == Tab::Settings && v.newTempo);
        twice.setVisible(tab == Tab::Settings && v.newTempo);
        placementButtons.setSelected(static_cast<int>(v.placementSetting));
        setText(placement, fromStd(v.placement));
        glide.setText(fromStd(v.glide));
        notation.setSelected(window.notation == keys::Notation::CamelotFirst ? 1 : 0);
        trim.setSelected(static_cast<int>(v.trimIndex));
        ring.setText(fromStd(v.ring));
        restoreTape.setToggleState(v.restoreTape, juce::dontSendNotification);
        reportLookahead.setToggleState(v.reportLookahead, juce::dontSendNotification);
        setText(latency, "latency " + fromStd(v.latency));
        layoutReadouts();

        // ---- the footer: the badge and the status, the resume button, the warnings and the sticky notes ----
        const bool resumeShown = !v.resume.empty();
        if (resumeShown)
            resume.setButtonText(fromStd(v.resume));
        resume.setVisible(resumeShown);
        statusFooter.setContent(v);
        layoutFooter();
    }

    void Editor::mirrorArm()
    {
        // One switch in two places: the Print tab's button says what this one says.
        const juce::TextButton& onPrint = print.armButton();
        if (armSpeed.getButtonText() != onPrint.getButtonText())
            armSpeed.setButtonText(onPrint.getButtonText());
        armSpeed.setToggleState(onPrint.getToggleState(), juce::dontSendNotification);
        setText(armSentence, fromStd(current.exportShort));
        layoutArmRow();
    }

    // ---- actions ----

    void Editor::applyEdit(const view::Edit& e)
    {
        if (!e.problem.empty())
        {
            showHint(e.problem, Tone::Warning, std::nullopt, 6000);
            refresh();
            return;
        }
        if (e.settings.isObject())
            processor.applySettings(e.settings);
        if (e.speedCents)
            processor.setSpeedCents(*e.speedCents);
        if (e.mode)
            processor.setMode(*e.mode);
        if (e.hzFrom)
            window.hzFrom = *e.hzFrom;
        if (!e.hint.empty())
            showHint(e.hint, Tone::Hint, e.hintClearsAtBpm, e.hintClearsAtBpm ? 0 : 10000);
        else if (!e.empty())
            showHint({}, Tone::Hint, std::nullopt, 0);
        refresh();
    }

    void Editor::pressMode(DeckMode modeToSet)
    {
        applyEdit(view::pressMode(inputs(), modeToSet));
    }

    void Editor::pressTempoRef(bool newTempo)
    {
        const view::Inputs in = inputs();
        if (newTempo == view::atNewTempo(in))
            return;
        if (!newTempo)
        {
            applyEdit(view::flipToOriginal(in));
            return;
        }
        if (view::tapeSelected(in))
        {
            showHint("TAPE needs FL at the original tempo: switch to THRU first", Tone::Warning, std::nullopt, 6000);
            return;
        }
        askFlip();
    }

    void Editor::askFlip()
    {
        // 6.2: flipping never guesses which way the user is going.
        juce::Component::SafePointer<Editor> safe(this);
        question.ask("FL is at", view::kFlipQuestion, {view::kFlipYes, view::kFlipNo}, [safe](int answer) {
            if (safe == nullptr || answer < 0)
                return;
            safe->applyEdit(view::flipToNew(safe->inputs(), answer == 0 ? view::FlipAnswer::AlreadyThere : view::FlipAnswer::AboutToChange));
        });
    }

    void Editor::setNotation(keys::Notation notationToUse)
    {
        if (window.notation == notationToUse)
            return;
        window.notation = notationToUse;
        processor.printService().settings().set(kNotationKey, notationToUse == keys::Notation::CamelotFirst ? "camelot" : "names");
        refresh();
    }

    void Editor::holdHearLive(bool held)
    {
        processor.setHearLive(held);
        refresh();
    }

    void Editor::showHint(const std::string& text, Tone tone, std::optional<double> clearsAtBpm, int milliseconds)
    {
        setText(hint, fromStd(text));
        hint.setColour(juce::Label::textColourId, ui::toneColour(tone));
        hintTone = tone;
        hintClearsAtBpm = text.empty() ? std::nullopt : clearsAtBpm;
        hintUntil = milliseconds > 0 ? juce::Time::getMillisecondCounter() + static_cast<juce::uint32>(milliseconds) : 0;
        hintToFooter();
    }

    void Editor::hintToFooter()
    {
        // Speed has the hint's own place beside the tempos; on the other tabs the footer says it.
        statusFooter.setHint(tab == Tab::Speed ? juce::String() : hint.getText(), hintTone);
        layoutFooter();
    }

    // ---- painting and layout ----

    void Editor::paint(juce::Graphics& g)
    {
        // deck-style.md: the night ground with its soft lights, and the wordmark. No boxes: space and headings.
        ui::drawGround(g, getLocalBounds());
        ui::drawWordmark(g, {static_cast<float>(kLeft), kWordmarkBaseline}, kWordmarkHeight);
    }

    void Editor::paintOverChildren(juce::Graphics& g)
    {
        // A still film grain over the whole window, at low opacity so the text stays crisp.
        ui::drawGrain(g, getLocalBounds());
    }

    void Editor::layoutTopBar()
    {
        // The wordmark (painted), the identity after it on its baseline, the tabs, the mode pills at the right margin.
        const int afterWordmark = kLeft + static_cast<int>(std::ceil(ui::wordmarkWidth(kWordmarkHeight))) + 6;
        identity.setBounds(afterWordmark, 32, std::max(0, kTabsLeft - 4 - afterWordmark), 14);
        tabs.setBounds(kTabsLeft, 19, tabs.idealWidth(), 30);
        mode.setBounds(kRight - 150, 20, 150, 28);
    }

    void Editor::measureSpeed()
    {
        // The widest a tempo is in a face: "000.000" in its widest digit.
        const auto widest = [](const juce::Font& font) {
            float width = 0.0f;
            for (int digit = 0; digit < 10; ++digit)
            {
                const juce::String three = juce::String::repeatedString(juce::String(digit), 3);
                width = std::max(width, juce::GlyphArrangement::getStringWidth(font, three + "." + three));
            }
            return static_cast<int>(std::ceil(width));
        };
        const juce::Font small = ui::valueFont(kLeftNumber);
        const juce::Font large = ui::displayFont(kRightNumber);
        const juce::Font unit = bpmCaption.getFont();
        const int boxEdges = 2 * 6 + 2;  // ValueField::fittedWidth(): the box's borders and its two spare pixels
        leftNumberWidth = widest(small) + boxEdges;
        const int rightNumberWidth = widest(large) + boxEdges;

        // Over the left number, room for its longest label and tag ("ORIGINAL", "MANUAL"), so the right number, and
        // with it the hint, starts at one place whatever the labels say. The label starts on the left margin, and
        // so does the number's first digit: its box starts kNumberHang before.
        const int labels = textWidth(leftLabel.getFont(), "ORIGINAL") + 2 + kTagGap + textWidth(leftTag.getFont(), "MANUAL") + 2;
        rightNumberLeft = kLeft + std::max(leftNumberWidth - kNumberHang + kArrowWidth, labels + 8);
        hintLeft = rightNumberLeft + rightNumberWidth + 2 + kBpmCaptionWidth + 12;

        // One baseline for the row: the large number's, in the middle of the row; the small number and "BPM" sit on it.
        const float baseline = static_cast<float>(kTabTop + kLabelsRow) + (static_cast<float>(kBpmRow) - large.getHeight()) * 0.5f
                               + large.getAscent();
        leftNumberTop = juce::roundToInt(baseline - small.getAscent() - (static_cast<float>(kLeftNumberHeight) - small.getHeight()) * 0.5f);
        bpmCaptionTop = juce::roundToInt(baseline - unit.getAscent() - (static_cast<float>(kBpmCaptionHeight) - unit.getHeight()) * 0.5f);
    }

    void Editor::layoutBpmRow()
    {
        const int labelsTop = kTabTop;
        const int rowTop = kTabTop + kLabelsRow;

        // The left number, small, and its label and tag over it. The number reads as text, so its first digit stands
        // on the left margin and its box, which shows only under the mouse, reaches kNumberHang px beyond. A number
        // that shows its box (an ORIGINAL not typed yet) starts on the margin itself. The label starts with its
        // number's box, its words on the margin.
        const int leftX = left.isQuiet() ? kLeft - kNumberHang : kLeft;
        const int leftWidth = std::max(left.fittedWidth(), leftNumberWidth);
        left.setValueWidth(leftWidth);
        left.setBounds(leftX, leftNumberTop, leftWidth, kLeftNumberHeight);
        leftLabel.setBorderSize(juce::BorderSize<int>(0, kLeft - leftX, 0, 0));
        leftLabel.setBounds(leftX, labelsTop, kLeft - leftX + textWidth(leftLabel.getFont(), leftLabel.getText()) + 2, kLabelsRow);
        leftTag.setBounds(leftLabel.getRight() + kTagGap, labelsTop, textWidth(leftTag.getFont(), leftTag.getText()) + 2, kLabelsRow);

        // The right number, large, as wide as its digits, with its label and tag over it and "BPM" after it. It starts
        // at one place; only a number or a label wider than any expected pushes it.
        const int rightLeft = std::max(rightNumberLeft, std::max(left.getRight() + kArrowWidth, leftTag.getRight() + 8));
        arrow.setBounds(left.getRight(), leftNumberTop, rightLeft - left.getRight(), kLeftNumberHeight);
        const int rightWidth = std::max(right.fittedWidth(), 40);
        right.setValueWidth(rightWidth);
        right.setBounds(rightLeft, rowTop, rightWidth, kBpmRow);
        rightLabel.setBounds(rightLeft, labelsTop, kNumberInset + textWidth(rightLabel.getFont(), rightLabel.getText()) + 2, kLabelsRow);
        rightTag.setBounds(rightLabel.getRight() + kTagGap, labelsTop, textWidth(rightTag.getFont(), rightTag.getText()) + 2, kLabelsRow);
        bpmCaption.setBounds(right.getRight() + 2, bpmCaptionTop, kBpmCaptionWidth, kBpmCaptionHeight);

        // At the right of the row, in every state: 8.8's "the host sends no tempo" over the hint that follows an edit
        // or a tempo step (6.2). Neither moves when the other appears.
        const int hintX = std::min(kRight - 120, std::max(hintLeft, std::max(bpmCaption.getRight(), rightTag.getRight()) + 12));
        tempoNote.setBounds(hintX, rowTop + 2, kRight - hintX, kHintRow);
        hint.setBounds(hintX, rowTop + 2 + kHintRow, kRight - hintX, kHintRows * kHintRow);
    }

    void Editor::layoutArmRow()
    {
        // The pill as wide as its words with "armed" after them, so it keeps its width when it is armed.
        const juce::String words = armSpeed.getButtonText().upToFirstOccurrenceOf("  armed", false, false) + "  armed";
        const int width = textWidth(ui::font(kArmFont, true), words) + 28;
        const int top = kFaderTop + fader.idealHeight() + 6;
        armSpeed.setBounds(kLeft, top + 2, width, kArmRow - 4);
        const int after = armSpeed.getRight() + 12;
        armSentence.setBounds(after, top, kRight - after, kArmRow);
    }

    void Editor::layoutSpeed()
    {
        layoutBpmRow();
        // The readings are numbers that read as text: the first starts on the left margin, as the left tempo does.
        total.setBounds(kLeft - kNumberHang, kReadingsTop, total.idealWidth(), kReadingsHeight);
        // The key on the readings' line. Its own part has no room for the advice here: the window says it at the right
        // of STEP's line, under it.
        key.setBounds(kRight - kKeyWidth, kReadingsTop, kKeyWidth, kReadingsHeight);
        layoutStep();
        layoutAdvice();
        fader.setBounds(kLeft, kFaderTop, kFullWidth, fader.idealHeight());
        layoutArmRow();
    }

    void Editor::layoutStep()
    {
        // STEP on the left margin, as wide as its word; the grid's pills after it, then - and +, all on the row's
        // middle line. The key's advice ends the row (layoutAdvice).
        stepCaption.setBounds(kLeft, kStepTop,
                              textWidth(stepCaption.getFont(), stepCaption.getText()) + stepCaption.getBorderSize().getLeftAndRight() + 1,
                              kStepRow);
        const int pillTop = kStepTop + (kStepRow - kStepPill) / 2;
        step.setBounds(stepCaption.getRight() + kStepHeadingGap, pillTop, step.idealWidth(), kStepPill);
        stepDown.setBounds(step.getRight() + kStepButtonsGap, pillTop, kStepButtonWidth, kStepPill);
        stepUp.setBounds(stepDown.getRight() + 6, pillTop, kStepButtonWidth, kStepPill);
    }

    void Editor::layoutAdvice()
    {
        // At the right of STEP's line, under the key, ending at the right margin. A short advice starts under the key's
        // field; a long one (the landings with FL at the new tempo) starts as far left as it needs to show whole, as
        // far as kAdviceGap after the step buttons, and is whole in its tooltip if even that is too little. It stands a
        // little over the line's middle: near the ruler's right end the value over the thumb comes right under it.
        const int needed = textWidth(keyAdvice.getFont(), keyAdvice.getText()) + keyAdvice.getBorderSize().getLeftAndRight() + 1;
        const int from = std::max(stepUp.getRight() + kAdviceGap, std::min(kAdviceLeft, kRight - needed));
        keyAdvice.setBounds(from, kStepTop, kRight - from, kStepRow - 2 * kAdviceLift);
        const bool cut = needed > kRight - from;
        keyAdvice.setTooltip(cut ? keyAdvice.getText() : juce::String());
        keyAdvice.setInterceptsMouseClicks(cut, false);
    }

    void Editor::layoutLive()
    {
        const int controls = kLeft + kCaptionWidth;
        int y = kTabTop;
        corridor.setBounds(kLeft, y, kFullWidth, kMeterHeight);
        y += kMeterHeight + 6;

        // The lookahead, and what it buys.
        lookaheadCaption.setBounds(kLeft, y, kCaptionWidth, kLiveRow);
        lookahead.setBounds(controls, y + 1, 60, kLiveRow - 2);
        lookaheadUnit.setBounds(lookahead.getRight() + 2, y, 16, kLiveRow);
        const int noteLeft = lookaheadUnit.getRight() + 10;
        lookaheadNote.setBounds(noteLeft, y, kRight - noteLeft, kLiveRow);
        y += kLiveRow + 4;

        // The loop.
        loopCaption.setBounds(kLeft, y, kCaptionWidth, kLiveRow);
        loop.setBounds(controls, y + 1, loop.idealWidth() + 12, kLiveRow - 2);
        loopBars.setBounds(loop.getRight() + 8, y + 1, 40, kLiveRow - 2);
        loopBarsUnit.setBounds(loopBars.getRight() + 2, y, 40, kLiveRow);
        y += kLiveRow + 4;

        // The tape's buttons.
        tapeCaption.setBounds(kLeft, y, kCaptionWidth, kLiveRow);
        reprime.setBounds(controls, y + 1, 88, kLiveRow - 2);
        hearLive.setBounds(reprime.getRight() + 8, y + 1, 128, kLiveRow - 2);
        returnButton.setBounds(hearLive.getRight() + 8, y + 1, 80, kLiveRow - 2);
        y += kLiveRow + 6;

        // The gestures, from the controls' column to the right margin, and the note under them.
        gesturesCaption.setBounds(kLeft, y, kCaptionWidth, kGesturesRow);
        stopGesture.setBounds(controls, y + 1, 122, kGesturesRow - 2);
        dipGesture.setBounds(stopGesture.getRight() + 8, y + 1, 152, kGesturesRow - 2);
        bendGesture.setBounds(dipGesture.getRight() + 8, y + 1, 168, kGesturesRow - 2);
        returnGesture.setBounds(bendGesture.getRight() + 8, y + 1, kRight - (bendGesture.getRight() + 8), kGesturesRow - 2);
        y += kGesturesRow + 6;
        liveNote.setBounds(controls, y, kRight - controls, 20);
    }

    void Editor::layoutSettings()
    {
        const auto rowTop = [](int index) { return kTabTop + index * kSettingsRow; };
        const auto heading = [&rowTop](juce::Component& caption, int x, int index) {
            caption.setBounds(x, rowTop(index), kCaptionWidth, kSettingsRow);
        };
        const auto pill = [&rowTop](juce::Component& control, int x, int index, int width) {
            control.setBounds(x, rowTop(index) + 2, width, kSettingsRow - 4);
        };

        // ---- the left column ----
        const int leftControls = kLeft + kCaptionWidth;
        const int leftEnd = kLeft + kLeftColumn;
        heading(flIsAt, kLeft, 0);
        pill(tempoRef, leftControls, 0, std::min(tempoRef.idealWidth(), leftEnd - leftControls));
        heading(sourceCaption, kLeft, 1);
        pill(equalsHost, leftControls, 1, 66);
        pill(manual, equalsHost.getRight() + 6, 1, 72);
        pill(half, manual.getRight() + 6, 1, 40);
        pill(twice, half.getRight() + 6, 1, 40);
        heading(placementCaption, kLeft, 2);
        pill(placementButtons, leftControls, 2, placementButtons.idealWidth());
        const int placementLeft = placementButtons.getRight() + 8;
        placement.setBounds(placementLeft, rowTop(2), leftEnd - placementLeft, kSettingsRow);
        // The glide: a field and its unit, as the ring's. (The snap is on Speed, as STEP.)
        heading(glideCaption, kLeft, 3);
        glide.setBounds(leftControls, rowTop(3) + 3, 52, kSettingsRow - 6);
        glideUnit.setBounds(glide.getRight() + 2, rowTop(3), 22, kSettingsRow);
        heading(notationCaption, kLeft, 4);
        pill(notation, leftControls, 4, notation.idealWidth() + 8);
        heading(trimCaption, kLeft, 5);
        pill(trim, leftControls, 5, trim.idealWidth() + 8);
        trimUnit.setBounds(trim.getRight() + 4, rowTop(5), 24, kSettingsRow);

        // ---- the right column ----
        const int rightColumn = leftEnd + kColumnGap;
        const int rightControls = rightColumn + kCaptionWidth;
        const int rightWidth = kRight - rightControls;
        heading(tuningHzCaption, rightColumn, 0);
        tuningHz.setBounds(rightControls, rowTop(0) + 1, rightWidth, kSettingsRow - 2);
        heading(tuningKeyCaption, rightColumn, 1);
        tuningKey.setBounds(rightControls, rowTop(1) + 1, rightWidth, kSettingsRow - 2);
        heading(ringCaption, rightColumn, 2);
        ring.setBounds(rightControls, rowTop(2) + 3, 52, kSettingsRow - 6);
        ringUnit.setBounds(ring.getRight() + 2, rowTop(2), 16, kSettingsRow);
        heading(reopenCaption, rightColumn, 3);
        pill(restoreTape, rightControls, 3, 132);
        heading(reportCaption, rightColumn, 4);
        pill(reportLookahead, rightControls, 4, 124);
        heading(peakCaption, rightColumn, 5);
        outputPeak.setBounds(rightControls, rowTop(5), rightWidth, kSettingsRow);

        // ---- over both columns: the range, then the print's role and format; a readout ends each ----
        heading(rangeCaption, kLeft, kRangeRow);
        ranges.setBounds(leftControls, rowTop(kRangeRow), ranges.idealWidth(), kSettingsRow);
        heading(printCaption, kLeft, kPrintRow);
        layoutReadouts();
        layoutPrintRow();
    }

    void Editor::layoutPrintRow()
    {
        // The print panel's two controls that are set once: the export role, then "PRINTS FOR" and the format, its
        // button as wide as its words (they change when the format question is answered) and ending before the
        // version at the row's end.
        const int top = kTabTop + kPrintRow * kSettingsRow;
        ui::ChoiceButtons& role = print.roleControl();
        juce::TextButton& format = print.formatControl();
        role.setBounds(kLeft + kCaptionWidth, top + 2, role.idealWidth() + 8, kSettingsRow - 4);
        printsFor.setBounds(role.getRight() + 16, top, textWidth(printsFor.getFont(), printsFor.getText()) + 6, kSettingsRow);
        const int formatLeft = printsFor.getRight() + 4;
        format.setBounds(formatLeft, top + 2,
                         std::min(version.getX() - 8 - formatLeft, textWidth(ui::font(12.5f, true), format.getButtonText()) + 28),
                         kSettingsRow - 4);
    }

    void Editor::layoutReadouts()
    {
        // The latency ends the range's row and the version the print's: each at the right margin, on its row's middle
        // line. No row is under these two, so a footer with more to say than its status row hides neither.
        const auto place = [](juce::Label& readout, int row) {
            const int width = textWidth(readout.getFont(), readout.getText()) + 2;
            readout.setBounds(kRight - width, kTabTop + row * kSettingsRow + (kSettingsRow - kReadout) / 2, width, kReadout);
        };
        place(latency, kRangeRow);
        place(version, kPrintRow);
    }

    void Editor::layoutFooter()
    {
        // The footer is as tall as it needs and ends at the window's bottom; it grows over the tab, which stays put. The
        // resume button is in its status row, at the right margin, and the status keeps clear of it.
        const bool resumeShown = resume.isVisible();
        const int resumeWidth = resumeShown ? textWidth(ui::font(12.5f, true), resume.getButtonText()) + 28 : 0;
        statusFooter.setReservedRight(resumeShown ? resumeWidth + 12 : 0);
        const int height = std::min(statusFooter.heightNeeded(kWidth), kHeight - kTopBar);
        statusFooter.setBounds(0, kHeight - height, kWidth, height);
        // The Print tab fills its tab down to the footer: its list of tiles gives a taller footer the room, so the
        // panel's last two lines stay in view. The panel itself, like every tab's parts, stays where it is.
        print.setShownHeight(statusFooter.getY() - print.getY());
        if (resumeShown)
            resume.setBounds(kRight - resumeWidth, statusFooter.getY() + StatusFooter::kTopPad + 1, resumeWidth,
                             StatusFooter::kStatusRow - 2);
        layoutCover();
    }

    std::vector<juce::Rectangle<int>> Editor::rowsShown()
    {
        std::vector<juce::Rectangle<int>> rows;
        // A part that is one row: it holds nothing, or what it holds is one line of controls (a field, a row of
        // pills, the readings, the key) or looks after its own rows (the list of tiles). A label that says nothing
        // draws nothing.
        const std::function<void(juce::Component&)> collect = [&](juce::Component& part) {
            if (!part.isVisible() || part.getBounds().isEmpty())
                return;
            const bool oneRow = part.getNumChildComponents() == 0 || dynamic_cast<ui::ValueField*>(&part) != nullptr
                                || dynamic_cast<ui::ChoiceButtons*>(&part) != nullptr || dynamic_cast<ui::TotalRow*>(&part) != nullptr
                                || dynamic_cast<common::KeyView*>(&part) != nullptr
                                || dynamic_cast<juce::Viewport*>(&part) != nullptr;
            if (!oneRow)
            {
                for (juce::Component* child : part.getChildren())
                    collect(*child);
                return;
            }
            if (const auto* label = dynamic_cast<juce::Label*>(&part); label != nullptr && label->getText().isEmpty())
                return;
            rows.push_back(getLocalArea(part.getParentComponent(), part.getBounds()));
        };
        for (juce::Component* part : controlsOn(tab))
            collect(*part);
        // The two tempos with their labels over them are one row; so is the drop zone with what is in it.
        if (tab == Tab::Speed)
            rows.push_back({kLeft - kNumberHang, kTabTop, kFullWidth + kNumberHang, kLabelsRow + kBpmRow});
        if (tab == Tab::Print)
            rows.push_back(print.dropZone() + print.getPosition());
        return rows;
    }

    void Editor::layoutCover()
    {
        // A footer with much to say grows over the tab (layoutFooter). A row its top edge would cut through is
        // covered whole, and so is any row that the cover's own top would then cut: a row is seen whole or not at
        // all. In everyday states every row ends above the footer, and there is no cover.
        const int top = statusFooter.getY();
        int from = top;
        const auto rows = rowsShown();
        for (bool moved = true; moved;)
        {
            moved = false;
            for (const auto& row : rows)
                if (row.getY() < from && row.getBottom() > from)
                {
                    from = row.getY();
                    moved = true;
                }
        }
        cover.setBounds(0, from, kWidth, top - from);
        cover.setVisible(from < top);
    }

    void Editor::resized()
    {
        layoutTopBar();
        layoutSpeed();
        layoutLive();
        print.setBounds(kLeft, kTabTop, kFullWidth, bodyArea().getBottom() - kTabTop);
        layoutSettings();
        layoutFooter();
        question.setBounds(getLocalBounds());
    }
}
