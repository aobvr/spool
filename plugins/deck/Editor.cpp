#include "Editor.h"

#include "Processor.h"

#include "spool_core/Units.h"

#include <atomic>
#include <cmath>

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

        void styleLabel(juce::Label& label, const juce::Font& font, juce::Colour colour,
                   juce::Justification justification = juce::Justification::centredLeft)
        {
            label.setFont(font);
            label.setColour(juce::Label::textColourId, colour);
            label.setJustificationType(justification);
            label.setMinimumHorizontalScale(0.8f);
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

        // ---- the window's rows (deck-style.md: no boxes, space and headings; wash panels for the groups) ----
        constexpr int kMargin = 24;
        constexpr int kHeaderHeight = 72;
        constexpr float kWordmarkHeight = 30.0f;
        constexpr int kHeadingWidth = 84;
        constexpr int kCorridorHeight = 150;
        constexpr int kGesturesHeight = 40;
        // The PRINT panel: its rows, three tiles, the rule note, the export tile, the pre-fader line and the folder
        // (PrintPanel::kHeight).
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

        // ---- header: the wordmark is painted; the identity, mode, badge, status line and latency are parts ----
        styleLabel(identity, ui::headingFont(11.5f), tokens::slate);
        identity.setText(SPOOL_IDENTITY_DEV ? "DEV" : "", juce::dontSendNotification);
        mode.setTooltipAt(0, "THRU: audio passes untouched, 66 samples late; the strip is a calculator");
        mode.setTooltipAt(1, "TAPE: true varispeed of the live input (FL stays at the original tempo)");
        mode.onChoose = [this](int index) { pressMode(index == 1 ? DeckMode::Tape : DeckMode::Thru); };
        armedSwitch(restoreTape, 12.0f, "Reopen in TAPE: a project saved in TAPE opens in TAPE, armed as saved. Off: it opens in "
                                        "THRU with a resume button (11.2)");
        restoreTape.onClick = [this] { applyEdit(view::setRestoreTape(inputs(), !current.restoreTape)); };
        styleLabel(badge, ui::displayFont(17.0f), tokens::light);
        armedSwitch(resume, 13.0f, "Reopened in THRU from a TAPE save (11.2): press to play TAPE again");
        resume.setToggleState(true, juce::dontSendNotification);
        resume.onClick = [this] {
            processor.resumeTape();
            refresh();
        };
        // The status line is read while it changes: a little less tight than the badge, so its words stay apart.
        styleLabel(state, ui::styleFont(ui::Face::Display, 16.0f, -0.012f, true), tokens::light);
        styleLabel(latency, ui::styleFont(ui::Face::Medium, 12.5f, 0.02f, true), tokens::steel, juce::Justification::centredRight);
        latency.setTooltip("The latency the Deck reports to the host, at the current sample rate");

        // ---- "FL is at" and placement ----
        tempoRef.setTooltipAt(0, "FL plays at the material's own tempo; the Deck's speed is the varispeed (TAPE, Print)");
        tempoRef.setTooltipAt(1, "FL is already at the new tempo (Resample clips): the Deck reads what happened");
        tempoRef.onChoose = [this](int index) { pressTempoRef(index == 1); };
        styleLabel(hint, ui::font(13.5f), tokens::silver);
        styleLabel(placement, ui::styleFont(ui::Face::Medium, 13.5f), tokens::light);
        placementButtons.setTooltipAt(0, "From the track name the host sends");
        placementButtons.onChoose = [this](int index) {
            const PlacementSetting setting = index == 1 ? PlacementSetting::Master : index == 2 ? PlacementSetting::Track
                                                                                               : PlacementSetting::Auto;
            applyEdit(view::choosePlacement(inputs(), setting));
        };

        // ---- the BPM row ----
        leftLabel.setFont(ui::font(13.0f, true));
        rightLabel.setFont(ui::font(13.0f, true));
        left.setValueWidth(92);
        right.setValueWidth(92);
        left.onCommit = [this](const juce::String& text) { applyEdit(view::typeLeft(inputs(), text.toStdString())); };
        right.onCommit = [this](const juce::String& text) {
            const view::Inputs in = inputs();
            applyEdit(view::atNewTempo(in) ? view::typeHostBpm(in, text.toStdString()) : view::typeResult(in, text.toStdString()));
        };
        left.setTooltip("SOURCE: the material's own tempo (typing it changes RESULT only). ORIGINAL at the new tempo");
        right.setTooltip("RESULT: type a tempo to solve for the speed");
        styleButton(equalsHost, 12.5f, "SOURCE follows FL's tempo");
        equalsHost.onClick = [this] {
            const view::Inputs in = inputs();
            applyEdit(view::atNewTempo(in) ? view::originalEqualsHost(in) : view::sourceEqualsHost(in));
        };
        styleButton(half, 12.5f, "Halve ORIGINAL");
        half.onClick = [this] { applyEdit(view::originalHalf(inputs())); };
        styleButton(twice, 12.5f, "Double ORIGINAL");
        twice.onClick = [this] { applyEdit(view::originalDouble(inputs())); };
        styleButton(manual, 12.5f, "Use the manual tempo even when the host sends one");
        manual.onClick = [this] {
            const view::Inputs in = inputs();
            applyEdit(view::setManualForce(in, !in.settings.manualForce));
        };
        arrow.setJustificationType(juce::Justification::centred);
        styleLabel(tempoNote, ui::font(13.0f), tokens::red);

        // ---- the strip ----
        total.onTotalTyped = [this](cs::Field field, const juce::String& text) {
            applyEdit(view::typeTotal(inputs(), field, text.toStdString()));
        };
        total.onHzFromTyped = [this](const juce::String& text) { applyEdit(view::typeHzFrom(inputs(), text.toStdString())); };
        total.onHzToTyped = [this](const juce::String& text) { applyEdit(view::typeHzTo(inputs(), text.toStdString())); };
        total.onHzPreset = [this](int preset) {
            const view::Inputs in = inputs();
            applyEdit(preset < 0 ? view::resetHzFrom(in) : view::chooseHzPreset(in, static_cast<std::size_t>(preset)));
        };
        key.onKeyTyped = [this](const juce::String& text) { applyEdit(view::typeKey(inputs(), text.toStdString())); };
        key.onTuningTyped = [this](const juce::String& text) { applyEdit(view::typeTuning(inputs(), text.toStdString())); };

        fader.fader.onDragStart = [this] {
            dragging = true;
            processor.beginSpeedGesture();
        };
        fader.fader.onMove = [this](double percent) {
            const view::Edit e = view::faderTo(inputs(), percent);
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
        fader.ranges.onChoose = [this](int index) { applyEdit(view::chooseRange(inputs(), static_cast<std::size_t>(index))); };
        fader.onCustomTyped = [this](const juce::String& text) { applyEdit(view::typeCustomRange(inputs(), text.toStdString())); };
        snap.snap.onChoose = [this](int index) {
            const auto setting = index == 1 ? DeckSettings::Snap::Semitone : index == 2 ? DeckSettings::Snap::Key : DeckSettings::Snap::Off;
            applyEdit(view::chooseSnap(inputs(), setting));
        };
        snap.onGlideTyped = [this](const juce::String& text) { applyEdit(view::typeGlide(inputs(), text.toStdString())); };
        notation.setTooltipAt(0, "Keys as note names first: \"Bb min (3A)\"");
        notation.setTooltipAt(1, "Keys as Camelot codes first, as in rekordbox: \"3A (Bb min)\"");
        notation.onChoose = [this](int index) { setNotation(index == 1 ? keys::Notation::CamelotFirst : keys::Notation::NoteNames); };
        styleLabel(outputPeak, ui::valueFont(13.0f), tokens::steel, juce::Justification::centredRight);
        outputPeak.setTooltip("The Deck's output peak, held for 1.5 s: resampling a limited master can go over 0 dBFS");
        for (int i = 0; i < 4; ++i)
            trim.setTooltipAt(i, "Monitor trim: TAPE's live output only, never a print or FL's export (6.6.6)");
        trim.onChoose = [this](int index) {
            applyEdit(view::chooseTrim(inputs(), view::kTrimSteps[static_cast<std::size_t>(std::clamp(index, 0, 3))]));
        };

        // ---- the corridor ----
        ring.setValueWidth(52);
        ring.setFontHeight(13.5f);
        ring.setTooltip("The ring's length, 10 .. 300 s: how far behind a slow-down can fall, and the longest loop slip can "
                        "use (used from the next stop)");
        ring.onCommit = [this](const juce::String& text) { applyEdit(view::typeRing(inputs(), text.toStdString())); };
        lookahead.setValueWidth(60);
        lookahead.setFontHeight(13.5f);
        lookahead.setTooltip("Lookahead: silence after each start or seek while a bank fills, which a speed-up then spends (6.6.2)");
        lookahead.onCommit = [this](const juce::String& text) { applyEdit(view::typeLookahead(inputs(), text.toStdString())); };
        armedSwitch(reportLookahead, 12.0f, "Report the lookahead to the host as latency (at most 0.50 s), so a bus stays "
                                            "aligned with the other tracks");
        reportLookahead.onClick = [this] { applyEdit(view::setReportLookahead(inputs(), !current.reportLookahead)); };
        styleLabel(lookaheadNote, ui::font(13.0f), tokens::steel);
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

        // ---- the gestures (6.7): each is also a host parameter ----
        armedSwitch(stopGesture, 13.0f, "Tape stop: on stops the tape over the stop time, off starts it again (the Tape stop parameter)");
        stopGesture.onClick = [this] {
            processor.setGestureSwitch(Processor::GestureButton::Stop, !processor.gestureSwitch(Processor::GestureButton::Stop));
            refresh();
        };
        styleButton(dipGesture, 13.0f, "Dip: the speed drops for the dip's length, then catches up exactly (the Dip parameter)");
        dipGesture.onClick = [this] {
            processor.pressGesture(Processor::GestureButton::Dip);
            refresh();
        };
        bendGesture.onBend = [this](double amount) { processor.beginBend(amount); };
        bendGesture.onRelease = [this] { processor.endBend(); };
        styleButton(returnGesture, 13.0f, "Return on the next bar or beat as heard (the Return parameter)");
        returnGesture.onClick = [this] {
            processor.pressGesture(Processor::GestureButton::Return);
            refresh();
        };
        styleLabel(gestureNote, ui::font(13.0f), tokens::steel);

        // ---- print, lines, questions ----
        print.onEdit = [this](const view::Edit& e) { applyEdit(e); };
        lines.onDismiss = [this](std::uint32_t bit) {
            processor.clearNotes(bit);
            refresh();
        };

        for (juce::Component* c : std::initializer_list<juce::Component*>{
                 &identity, &mode, &restoreTape, &badge, &state, &latency, &flIsAt, &tempoRef, &hint, &placementCaption, &placement,
                 &placementButtons, &bpmCaption, &leftLabel, &left, &equalsHost, &manual, &arrow, &rightLabel, &right, &tempoNote,
                 &total, &key, &fader, &snap, &notationCaption, &notation, &outputPeak, &trimCaption, &trim, &trimUnit, &corridor,
                 &print, &lines})
            addAndMakeVisible(c);
        for (juce::Component* c : std::initializer_list<juce::Component*>{
                 &resume, &half, &twice, &ring, &ringCaption, &ringUnit, &lookaheadCaption, &lookahead, &lookaheadUnit,
                 &reportLookahead, &lookaheadNote, &reprime, &hearLive, &returnButton, &loopCaption, &loop, &loopBars,
                 &loopBarsUnit, &gesturesCaption, &stopGesture, &dipGesture, &bendGesture, &returnGesture,
                 &gestureNote, &question})
            addChildComponent(c);

        setSize(kWidth, kHeight);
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

        // The live output peak, held for 1.5 s (6.6.6).
        const float peak = processor.takeOutputPeak();
        if (peak >= heldPeak || now >= peakHoldUntil)
        {
            heldPeak = peak;
            peakHoldUntil = now + 1500;
        }
        setText(outputPeak, "output peak " + fromStd(view::dbfsText(heldPeak)));
        outputPeak.setColour(juce::Label::textColourId, heldPeak > 1.0f ? tokens::red : tokens::steel);
    }

    void Editor::showInputs(const view::Inputs& in)
    {
        current = view::makeView(in);
        update(current);
        print.refresh(current, in);
    }

    void Editor::update(const view::View& v)
    {
        // Header.
        mode.setSelected(v.tape ? 1 : 0);
        restoreTape.setToggleState(v.restoreTape, juce::dontSendNotification);
        setText(badge, fromStd(v.badge));
        badge.setColour(juce::Label::textColourId, ui::toneColour(v.badgeTone));
        const bool resumeShown = !v.resume.empty();
        if (resumeShown)
            resume.setButtonText(fromStd(v.resume));
        if (resume.isVisible() != resumeShown)
        {
            resume.setVisible(resumeShown);
            resized();
        }
        setText(state, fromStd(v.state));
        state.setColour(juce::Label::textColourId, ui::toneColour(v.stateTone));
        setText(latency, "latency " + fromStd(v.latency));

        // "FL is at" and placement.
        tempoRef.setSelected(v.newTempo ? 1 : 0);
        tempoRef.setEnabledAt(1, v.newTempoAllowed || v.newTempo);
        tempoRef.setTooltipAt(1, v.newTempoAllowed ? "FL is already at the new tempo (Resample clips): the Deck reads what happened"
                                                   : "TAPE needs FL at the original tempo");
        placementButtons.setSelected(static_cast<int>(v.placementSetting));
        setText(placement, fromStd(v.placement));

        // The BPM row.
        leftLabel.setText(fromStd(v.leftLabel), juce::dontSendNotification);
        left.setText(fromStd(v.leftValue));
        left.setTag(fromStd(v.leftTag), v.leftTagTone);
        left.setPlaceholder(v.newTempo ? "type it" : "");
        equalsHost.setToggleState(!v.newTempo && v.sourceIsHost, juce::dontSendNotification);
        if (half.isVisible() != v.newTempo)
        {
            half.setVisible(v.newTempo);
            twice.setVisible(v.newTempo);
            resized();
        }
        manual.setToggleState(v.manualForce, juce::dontSendNotification);
        rightLabel.setText(fromStd(v.rightLabel), juce::dontSendNotification);
        right.setText(fromStd(v.rightValue));
        right.setTag(fromStd(v.rightTag), v.rightTagTone);
        right.setEditable(v.rightEditable);
        setText(tempoNote, fromStd(v.tempoNote));

        // The strip.
        total.setContent({fromStd(v.totals.percent), fromStd(v.totals.semitones), fromStd(v.totals.semitonesAndCents),
                          fromStd(v.totals.cents), fromStd(v.totals.ratio), fromStd(v.hzFrom), fromStd(v.hzTo)});
        // At the new tempo with a snap, the snap's advice says what the landing says, phrased for the snap (8.5).
        juce::String advice = fromStd(v.snapAdvice.empty() ? v.landing : v.snapAdvice);
        if (!v.keepTempo.empty())
            advice << (advice.isEmpty() ? "" : "     ") << fromStd(v.keepTempo);
        key.setContent({fromStd(v.typedKey), fromStd(v.tuning), fromStd(v.reading), fromStd(v.a4), advice, Tone::Normal});

        fader.fader.setRange(v.faderLow, v.faderHigh, v.faderStep);
        fader.fader.setValue(v.faderPercent);
        fader.fader.setValueText(fromStd(v.faderText));
        fader.fader.setEndTexts(fromStd(v.faderLowText), fromStd(v.faderHighText));
        fader.fader.setShading(v.shadeFrom, v.shadeTo);
        fader.fader.setUnreachableBelow(v.unreachableBelow);
        fader.ranges.setSelected(static_cast<int>(v.rangeIndex));
        fader.custom.setText(fromStd(v.customPercent));
        setText(fader.side, fromStd(v.bankText));
        snap.snap.setSelected(static_cast<int>(v.snap));
        snap.glide.setText(fromStd(v.glide));
        notation.setSelected(window.notation == keys::Notation::CamelotFirst ? 1 : 0);
        trim.setSelected(static_cast<int>(v.trimIndex));

        // The corridor: TAPE's meter and controls; in THRU one line (8.7: the panels collapse).
        CorridorMeter::Content meter;
        meter.tape = v.corridorVisible;
        meter.ringSeconds = v.ringSeconds;
        meter.headSeconds = v.headSeconds;
        meter.restSeconds = v.restSeconds;
        meter.loopSeconds = v.loopSeconds;
        meter.text = fromStd(v.corridorText);
        meter.loopText = fromStd(v.loopText);
        meter.hearing = fromStd(v.hearing);
        meter.note = fromStd(v.meterNote);
        meter.thruText = "THRU: the input passes through, 66 samples late. In TAPE the ring, the read head, the lookahead, "
                         "the loop and the gestures show here.";
        meter.tone = v.corridorTone;
        corridor.setContent(meter);
        const bool tape = v.corridorVisible;
        if (tape != laidOutTape)
        {
            // TAPE's corridor and gestures open, or collapse to THRU's one line.
            laidOutTape = tape;
            resized();
            repaint();
        }
        for (juce::Component* c : std::initializer_list<juce::Component*>{
                 &ring, &ringCaption, &ringUnit, &lookaheadCaption, &lookahead, &lookaheadUnit, &reportLookahead, &lookaheadNote,
                 &reprime, &hearLive, &returnButton, &loopCaption, &loop, &loopBars, &loopBarsUnit, &gesturesCaption, &stopGesture,
                 &dipGesture, &bendGesture, &returnGesture})
            c->setVisible(tape);
        ring.setText(fromStd(v.ring));
        lookahead.setText(fromStd(v.lookahead));
        reportLookahead.setToggleState(v.reportLookahead, juce::dontSendNotification);
        {
            juce::String note = fromStd(v.lookaheadBuys);
            if (!v.lookaheadTag.empty())
                note = fromStd(v.lookaheadTag) + "    " + note;
            setText(lookaheadNote, note);
            lookaheadNote.setColour(juce::Label::textColourId, v.lookaheadTag.empty() ? tokens::steel : ui::toneColour(v.lookaheadTagTone));
        }
        reprime.setEnabled(v.reprimeEnabled);
        hearLive.setEnabled(tape);
        returnButton.setEnabled(v.returnEnabled);
        loop.setSelected(static_cast<int>(v.loopSetting));
        loopBars.setText(fromStd(v.loopBars));

        // The gestures.
        stopGesture.setButtonText(fromStd(v.stopLabel));
        stopGesture.setToggleState(v.stopOn, juce::dontSendNotification);
        dipGesture.setButtonText(fromStd(v.dipLabel));
        bendGesture.setLabel(fromStd(v.bendLabel));
        returnGesture.setButtonText(fromStd(v.returnLabel));
        for (juce::Component* c : std::initializer_list<juce::Component*>{&stopGesture, &dipGesture, &bendGesture, &returnGesture})
            c->setEnabled(v.gesturesEnabled || (c == &stopGesture && v.stopOn));
        gestureNote.setVisible(tape);
        setText(gestureNote, v.gesturesEnabled ? juce::String() : juce::String("the gestures act while TAPE plays"));

        lines.setContent(v.lines, v.notes);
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
        hintClearsAtBpm = text.empty() ? std::nullopt : clearsAtBpm;
        hintUntil = milliseconds > 0 ? juce::Time::getMillisecondCounter() + static_cast<juce::uint32>(milliseconds) : 0;
    }

    // ---- painting and layout ----

    void Editor::paint(juce::Graphics& g)
    {
        // deck-style.md: the night ground with its soft lights; the wordmark; groups as wash panels, no heavy borders.
        ui::drawGround(g, getLocalBounds());
        const float wordmarkWidth = ui::drawWordmark(g, {static_cast<float>(kMargin), 40.0f}, kWordmarkHeight);
        ui::drawHeading(g, "deck", {static_cast<float>(kMargin) + wordmarkWidth + 10.0f, 25.0f, 60.0f, 16.0f});
        g.setColour(tokens::line);
        g.fillRect(juce::Rectangle<int>(kMargin, kHeaderHeight - 1, getWidth() - 2 * kMargin, 1));
        // In THRU the corridor and the gestures collapse to one line (8.7).
        if (!corridorArea.isEmpty())
            ui::drawWashPanel(g, (laidOutTape ? corridorArea : corridorArea.withHeight(44)).toFloat());
        if (!gesturesArea.isEmpty() && laidOutTape)
            ui::drawWashPanel(g, gesturesArea.toFloat());
    }

    void Editor::paintOverChildren(juce::Graphics& g)
    {
        // A still film grain over the whole window, at low opacity so the text stays crisp.
        ui::drawGrain(g, getLocalBounds());
    }

    void Editor::layoutHeader(juce::Rectangle<int> area)
    {
        // Row one: the wordmark (painted), the identity, the mode pills, reopen in TAPE or the resume button, the badge,
        // the latency. Row two: the status line, from under the badge to the edge.
        area = area.withTrimmedLeft(kMargin).withTrimmedRight(kMargin);
        auto top = area.removeFromTop(46).withTrimmedTop(16);
        // After the painted wordmark and its "DECK".
        const int wordmark = juce::roundToInt(ui::wordmarkWidth(kWordmarkHeight)) + 10
                             + juce::roundToInt(juce::GlyphArrangement::getStringWidth(ui::headingFont(12.0f), "DECK")) + 8;
        top.removeFromLeft(wordmark);
        identity.setBounds(top.removeFromLeft(40).withTrimmedTop(4));
        top.removeFromLeft(std::max(8, 160 - wordmark));
        mode.setBounds(top.removeFromLeft(150).withSizeKeepingCentre(150, 28));
        top.removeFromLeft(10);
        if (resume.isVisible())
        {
            resume.setBounds(top.removeFromLeft(250).withSizeKeepingCentre(250, 26));
            restoreTape.setBounds({});
        }
        else
        {
            restoreTape.setBounds(top.removeFromLeft(132).withSizeKeepingCentre(132, 24));
        }
        top.removeFromLeft(16);
        latency.setBounds(top.removeFromRight(150));
        badge.setBounds(top);
        auto bottom = area.withTrimmedTop(2).withTrimmedBottom(6);
        bottom.removeFromLeft(152 + 40 + 8);
        state.setBounds(bottom);
    }

    void Editor::layoutBpmRow(juce::Rectangle<int> row)
    {
        bpmCaption.setBounds(row.removeFromLeft(kHeadingWidth));
        leftLabel.setBounds(row.removeFromLeft(74));
        left.setBounds(row.removeFromLeft(160));
        row.removeFromLeft(6);
        equalsHost.setBounds(row.removeFromLeft(70).reduced(0, 2));
        if (half.isVisible())
        {
            row.removeFromLeft(6);
            half.setBounds(row.removeFromLeft(42).reduced(0, 2));
            row.removeFromLeft(6);
            twice.setBounds(row.removeFromLeft(42).reduced(0, 2));
        }
        row.removeFromLeft(6);
        manual.setBounds(row.removeFromLeft(78).reduced(0, 2));
        arrow.setBounds(row.removeFromLeft(34));
        rightLabel.setBounds(row.removeFromLeft(66));
        right.setBounds(row.removeFromLeft(160));
        row.removeFromLeft(12);
        // The rest of the row, in every state: the hint that follows an edit or a tempo step, on two lines (6.2).
        hint.setBounds(row.expanded(0, 3));
    }

    void Editor::layoutCorridor(juce::Rectangle<int> area)
    {
        corridorArea = area;
        auto inner = area.reduced(12, 8);
        // The meter, with the ring's size at its top right.
        auto meterRow = inner.removeFromTop(78);
        auto ringRow = meterRow.withHeight(22).removeFromRight(120);
        ringUnit.setBounds(ringRow.removeFromRight(16));
        ring.setBounds(ringRow.removeFromRight(52));
        ringCaption.setBounds(ringRow.removeFromRight(36));
        corridor.setBounds(meterRow);

        // The lookahead and the corridor's buttons.
        inner.removeFromTop(4);
        auto row = inner.removeFromTop(24);
        returnButton.setBounds(row.removeFromRight(84).reduced(0, 1));
        row.removeFromRight(8);
        hearLive.setBounds(row.removeFromRight(130).reduced(0, 1));
        row.removeFromRight(8);
        reprime.setBounds(row.removeFromRight(92).reduced(0, 1));
        row.removeFromRight(16);
        row.removeFromLeft(4);
        lookaheadCaption.setBounds(row.removeFromLeft(kHeadingWidth));
        lookahead.setBounds(row.removeFromLeft(60));
        lookaheadUnit.setBounds(row.removeFromLeft(18));
        row.removeFromLeft(6);
        reportLookahead.setBounds(row.removeFromLeft(124).reduced(0, 1));
        row.removeFromLeft(12);
        lookaheadNote.setBounds(row);

        // The loop control.
        inner.removeFromTop(4);
        row = inner.removeFromTop(24);
        row.removeFromLeft(4);
        loopCaption.setBounds(row.removeFromLeft(kHeadingWidth));
        loop.setBounds(row.removeFromLeft(loop.idealWidth()).reduced(0, 1));
        row.removeFromLeft(8);
        loopBars.setBounds(row.removeFromLeft(40));
        loopBarsUnit.setBounds(row.removeFromLeft(40));
    }

    void Editor::layoutGestures(juce::Rectangle<int> area)
    {
        gesturesArea = area;
        auto row = area.reduced(16, 6);
        gesturesCaption.setBounds(row.removeFromLeft(kHeadingWidth));
        stopGesture.setBounds(row.removeFromLeft(150));
        row.removeFromLeft(10);
        dipGesture.setBounds(row.removeFromLeft(170));
        row.removeFromLeft(10);
        bendGesture.setBounds(row.removeFromLeft(190));
        row.removeFromLeft(10);
        returnGesture.setBounds(row.removeFromLeft(140));
        row.removeFromLeft(16);
        gestureNote.setBounds(row);
    }

    void Editor::resized()
    {
        auto area = getLocalBounds();
        layoutHeader(area.removeFromTop(kHeaderHeight));
        area = area.reduced(kMargin, 0);
        area.removeFromTop(12);

        // The strip: section headings on the left, no boxes (deck-style.md, "Groups").
        auto strip = area;
        auto row = strip.removeFromTop(28);
        flIsAt.setBounds(row.removeFromLeft(kHeadingWidth));
        tempoRef.setBounds(row.removeFromLeft(tempoRef.idealWidth() + 12).reduced(0, 1));
        placementButtons.setBounds(row.removeFromRight(placementButtons.idealWidth() + 12).reduced(0, 1));
        row.removeFromRight(8);
        placement.setBounds(row.removeFromRight(170));
        placementCaption.setBounds(row.removeFromRight(72));
        // 8.8's "the host sends no tempo" (shown only then), in this row's free middle, after the switch it is about.
        // On the BPM row it would take the width the hint needs for its two lines.
        tempoNote.setBounds(row.withTrimmedLeft(16).withTrimmedRight(12));

        strip.removeFromTop(6);
        layoutBpmRow(strip.removeFromTop(30));
        strip.removeFromTop(6);
        total.setBounds(strip.removeFromTop(30));
        strip.removeFromTop(6);
        key.setBounds(strip.removeFromTop(48));
        strip.removeFromTop(2);
        fader.setBounds(strip.removeFromTop(60));
        strip.removeFromTop(4);
        row = strip.removeFromTop(28);
        snap.setBounds(row.removeFromLeft(snap.idealWidth()));
        row.removeFromLeft(24);
        notationCaption.setBounds(row.removeFromLeft(72));
        notation.setBounds(row.removeFromLeft(notation.idealWidth() + 8).reduced(0, 1));
        trimUnit.setBounds(row.removeFromRight(24));
        trim.setBounds(row.removeFromRight(trim.idealWidth() + 8).reduced(0, 1));
        trimCaption.setBounds(row.removeFromRight(36));
        row.removeFromRight(12);
        outputPeak.setBounds(row);
        stripArea = area.withBottom(strip.getY());

        area.removeFromTop(strip.getY() - area.getY() + 12);
        layoutCorridor(area.removeFromTop(kCorridorHeight));
        if (!laidOutTape)
            corridor.setBounds(corridorArea.withHeight(44).reduced(12, 0));
        area.removeFromTop(8);
        layoutGestures(area.removeFromTop(kGesturesHeight));

        area.removeFromTop(10);
        print.setBounds(area.removeFromTop(PrintPanel::kHeight));
        area.removeFromTop(6);
        lines.setBounds(area.withTrimmedBottom(6));
        // 8.8: the standing warning and the sticky notes must never fall outside the window.
        jassert(lines.getHeight() >= LinesView::heightFor(LinesView::kMostLines + LinesView::kMaxNotes));
        question.setBounds(getLocalBounds());
    }
}
