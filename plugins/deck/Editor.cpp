#include "Editor.h"

#include "Processor.h"

#include "spool_core/Units.h"

#include <atomic>
#include <cmath>

namespace spool::deck
{
    namespace ui = common::ui;
    namespace cs = common::strip;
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

        void style(juce::Label& label, float height, bool bold, juce::Colour colour,
                   juce::Justification justification = juce::Justification::centredLeft)
        {
            label.setFont(ui::font(height, bold));
            label.setColour(juce::Label::textColourId, colour);
            label.setJustificationType(justification);
            label.setMinimumHorizontalScale(0.8f);
            label.setInterceptsMouseClicks(false, false);
        }

        void styleButton(juce::TextButton& button, float height, const juce::String& tooltip = {})
        {
            button.getProperties().set("fontHeight", height);
            button.setTooltip(tooltip);
        }

        // Rows of the strip, from the top of the window.
        constexpr int kMargin = 12;
        constexpr int kHeaderHeight = 50;
        // The PRINT panel: its three rows, three tiles, the rule note and the folder line (PrintPanel::resized).
        constexpr int kPrintHeight = 228;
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

        // ---- header ----
        style(title, 19.0f, true, ui::palette::text);
        title.setText("SPOOL DECK", juce::dontSendNotification);
        style(identity, 12.0f, true, ui::palette::faint);
        identity.setText(SPOOL_IDENTITY_DEV ? "dev" : "", juce::dontSendNotification);
        mode.setTooltipAt(0, "THRU: audio passes untouched, 66 samples late; the strip is a calculator");
        mode.setTooltipAt(1, "TAPE: true varispeed of the live input (FL stays at the original tempo)");
        mode.onChoose = [this](int index) { pressMode(index == 1 ? DeckMode::Tape : DeckMode::Thru); };
        style(badge, 14.5f, true, ui::palette::accent);
        styleButton(resume, 13.5f, "Reopened in THRU from a TAPE save (11.2): press to play TAPE again");
        resume.setColour(juce::TextButton::buttonColourId, ui::palette::accent.withAlpha(0.3f));
        resume.onClick = [this] {
            processor.resumeTape();
            refresh();
        };
        style(state, 14.5f, true, ui::palette::text, juce::Justification::centredRight);
        style(latency, 13.0f, false, ui::palette::dim, juce::Justification::centredRight);
        latency.setTooltip("The latency the Deck reports to the host, at the current sample rate");

        // ---- "FL is at" and placement ----
        tempoRef.setTooltipAt(0, "FL plays at the material's own tempo; the Deck's speed is the varispeed (TAPE, Print)");
        tempoRef.setTooltipAt(1, "FL is already at the new tempo (Resample clips, Hosts): the Deck reads what happened");
        tempoRef.onChoose = [this](int index) { pressTempoRef(index == 1); };
        style(hint, 13.5f, false, ui::palette::hint);
        style(placement, 13.5f, false, ui::palette::text, juce::Justification::centredRight);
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
        style(tempoNote, 13.0f, false, ui::palette::warning);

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
        style(outputPeak, 13.5f, false, ui::palette::dim, juce::Justification::centredRight);
        outputPeak.setTooltip("The Deck's output peak, held for 1.5 s: resampling a limited master can go over 0 dBFS");

        // ---- the corridor ----
        styleButton(returnButton, 14.0f, "Return to rest: back in sync with FL, behind a crossfade");
        returnButton.onClick = [this] {
            processor.requestReturn();
            refresh();
        };

        // ---- print, lines, questions ----
        print.onEdit = [this](const view::Edit& e) { applyEdit(e); };
        lines.onDismiss = [this](std::uint32_t bit) {
            processor.clearNotes(bit);
            refresh();
        };

        for (juce::Component* c : std::initializer_list<juce::Component*>{
                 &title, &identity, &modeCaption, &mode, &badge, &state, &latency, &flIsAt, &tempoRef, &hint, &placementCaption,
                 &placement, &placementButtons, &bpmCaption, &leftLabel, &left, &equalsHost, &manual, &arrow, &rightLabel, &right,
                 &tempoNote, &total, &key, &fader, &snap, &notationCaption, &notation, &outputPeak, &corridor, &returnButton, &print,
                 &lines})
            addAndMakeVisible(c);
        addChildComponent(resume);
        addChildComponent(half);
        addChildComponent(twice);
        addChildComponent(question);

        setSize(kWidth, kHeight);
        refresh();
        startTimerHz(30);
    }

    Editor::~Editor()
    {
        stopTimer();
        if (dragging)
            processor.endSpeedGesture();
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
        outputPeak.setColour(juce::Label::textColourId, heldPeak > 1.0f ? ui::palette::warning : ui::palette::dim);
    }

    void Editor::update(const view::View& v)
    {
        // Header.
        mode.setSelected(v.tape ? 1 : 0);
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
        tempoRef.setTooltipAt(1, v.newTempoAllowed ? "FL is already at the new tempo (Resample clips, Hosts): the Deck reads what happened"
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
        key.setContent({fromStd(v.typedKey), fromStd(v.tuning), fromStd(v.reading), fromStd(v.a4), advice, Tone::Accent});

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

        // The corridor.
        corridor.setContent({v.corridorVisible, v.ringSeconds, v.headSeconds, v.restSeconds, fromStd(v.corridorText),
                             fromStd(v.ringText), v.corridorTone});
        returnButton.setVisible(v.corridorVisible);
        returnButton.setEnabled(v.returnEnabled);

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
        g.fillAll(ui::palette::background);
        g.setColour(ui::palette::panel);
        g.fillRect(getLocalBounds().removeFromTop(kHeaderHeight));
        g.setColour(current.tape ? ui::palette::accent : ui::palette::panelEdge);
        g.fillRect(0, kHeaderHeight - 2, getWidth(), 2);

        // The strip and the corridor sit on panels.
        const auto panel = [&g](juce::Rectangle<int> area) {
            g.setColour(ui::palette::panel);
            g.fillRoundedRectangle(area.toFloat(), 6.0f);
            g.setColour(ui::palette::panelEdge);
            g.drawRoundedRectangle(area.toFloat().reduced(0.5f), 6.0f, 1.0f);
        };
        panel(juce::Rectangle<int>(kMargin, flIsAt.getY() - 6, getWidth() - 2 * kMargin, snap.getBottom() - flIsAt.getY() + 12));
        panel(corridor.getBounds().expanded(0, 2).withRight(returnButton.getRight() + 10));
    }

    void Editor::layoutHeader(juce::Rectangle<int> area)
    {
        area = area.reduced(14, 10);
        title.setBounds(area.removeFromLeft(118));
        identity.setBounds(area.removeFromLeft(34));
        area.removeFromLeft(10);
        modeCaption.setBounds(area.removeFromLeft(40));
        mode.setBounds(area.removeFromLeft(140));
        area.removeFromLeft(14);
        badge.setBounds(area.removeFromLeft(170));
        latency.setBounds(area.removeFromRight(150));
        if (resume.isVisible())
        {
            resume.setBounds(area.removeFromLeft(240));
            area.removeFromLeft(10);
        }
        state.setBounds(area);
    }

    void Editor::layoutBpmRow(juce::Rectangle<int> row)
    {
        bpmCaption.setBounds(row.removeFromLeft(56));
        leftLabel.setBounds(row.removeFromLeft(74));
        left.setBounds(row.removeFromLeft(160));
        row.removeFromLeft(4);
        equalsHost.setBounds(row.removeFromLeft(58).reduced(0, 3));
        if (half.isVisible())
        {
            row.removeFromLeft(3);
            half.setBounds(row.removeFromLeft(32).reduced(0, 3));
            row.removeFromLeft(3);
            twice.setBounds(row.removeFromLeft(32).reduced(0, 3));
        }
        row.removeFromLeft(3);
        manual.setBounds(row.removeFromLeft(62).reduced(0, 3));
        arrow.setBounds(row.removeFromLeft(34));
        rightLabel.setBounds(row.removeFromLeft(66));
        right.setBounds(row.removeFromLeft(160));
        row.removeFromLeft(10);
        // The rest of the row, in every state: the hint that follows an edit or a tempo step, on two lines (6.2).
        hint.setBounds(row.expanded(0, 3));
    }

    void Editor::resized()
    {
        auto area = getLocalBounds();
        layoutHeader(area.removeFromTop(kHeaderHeight));
        area = area.reduced(kMargin, 0);
        area.removeFromTop(12);

        auto strip = area.withTrimmedLeft(10).withTrimmedRight(10);
        auto row = strip.removeFromTop(28);
        flIsAt.setBounds(row.removeFromLeft(64));
        tempoRef.setBounds(row.removeFromLeft(300));
        placementButtons.setBounds(row.removeFromRight(190).reduced(0, 2));
        placement.setBounds(row.removeFromRight(170));
        placementCaption.setBounds(row.removeFromRight(70));
        // 8.8's "the host sends no tempo" (shown only then), in this row's free middle, after the switch it is about.
        // On the BPM row it would take the width the hint needs for its two lines.
        tempoNote.setBounds(row.withTrimmedLeft(12).withTrimmedRight(12));

        strip.removeFromTop(8);
        layoutBpmRow(strip.removeFromTop(30));
        strip.removeFromTop(6);
        total.setBounds(strip.removeFromTop(30));
        strip.removeFromTop(8);
        key.setBounds(strip.removeFromTop(52));
        strip.removeFromTop(4);
        fader.setBounds(strip.removeFromTop(50));
        strip.removeFromTop(4);
        row = strip.removeFromTop(28);
        snap.setBounds(row.removeFromLeft(snap.idealWidth()));
        row.removeFromLeft(24);
        notationCaption.setBounds(row.removeFromLeft(70));
        notation.setBounds(row.removeFromLeft(120).reduced(0, 2));
        outputPeak.setBounds(row.removeFromRight(240));

        area.removeFromTop(strip.getY() - area.getY() + 14);
        auto corridorRow = area.removeFromTop(60);
        returnButton.setBounds(corridorRow.removeFromRight(100).reduced(10, 14));
        corridor.setBounds(corridorRow);

        area.removeFromTop(10);
        print.setBounds(area.removeFromTop(kPrintHeight));
        area.removeFromTop(8);
        lines.setBounds(area);
        // 8.8: the standing warning and the sticky notes must never fall outside the window.
        jassert(lines.getHeight() >= LinesView::heightFor(LinesView::kMostLines + LinesView::kMaxNotes));
        question.setBounds(getLocalBounds());
    }
}
