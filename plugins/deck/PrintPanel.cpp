#include "PrintPanel.h"

#include "Processor.h"

#include "spool_core/Units.h"

#include <algorithm>
#include <cmath>

namespace spool::deck
{
    namespace ui = common::ui;
    using Tone = common::strip::Tone;

    namespace
    {
        // ---- the panel in its tab (docs/design/deck-layout.md), from the top ----
        constexpr int kArmRow = 32;        // PRINT ON EXPORT, its sentence, the project
        constexpr float kArmFont = 12.5f;
        constexpr int kProjectMin = 64;
        constexpr int kProjectMax = 150;
        constexpr int kRowGap = 4;
        constexpr int kDropHeight = 44;    // the drop zone
        constexpr int kDropPad = 14;       // from the zone's edge to its text
        constexpr int kDropPill = 28;
        constexpr int kBrowseWidth = 78;
        constexpr int kPrintWidth = 84;
        constexpr int kKeyRow = 18;        // the file's key, LOCK, which key names the prints: while they say something
        constexpr int kLockWidth = 50;
        constexpr int kTemposRow = 16;     // the tempo suggestions: while there are any
        constexpr int kPrintAtRow = 28;    // "PRINT at" the total, and the further speeds
        constexpr int kSpeedsWidth = 176;
        constexpr int kCancelWidth = 66;
        constexpr int kTilesGap = 6;       // over the tiles, and between two of them
        constexpr int kScrollBar = 8;
        constexpr int kLastLine = 16;      // the pre-fader line; the folder
        constexpr int kLastGap = 8;        // between the tiles and the pre-fader line
        constexpr int kBottomGap = 4;      // under the folder, to the footer's line
        constexpr int kFolderLeast = 200;  // what the folder keeps beside a leftover's name
        // The panel's least height: every row with a file loaded and analysed, the list's least room, the last two
        // lines.
        static_assert(kArmRow + kRowGap + kDropHeight + kRowGap + kKeyRow + kTemposRow + kRowGap + kPrintAtRow + kTilesGap
                          + PrintPanel::kLeastTiles + kLastGap + 2 * kLastLine + kBottomGap
                      == PrintPanel::kMinHeight);

        // A tile: its name, its numbers, then the row of its buttons. Its words start as far inside it as the drop
        // zone's do inside the zone.
        constexpr int kTilePad = kDropPad;
        constexpr int kTilePitch = PrintTile::kHeight + kTilesGap;  // a tile and the gap under it
        constexpr int kTileTop = 8;
        constexpr int kTileName = 18;
        constexpr int kTileDetail = 16;
        constexpr int kTileButtonsTop = kTileTop + kTileName + kTileDetail + 4;
        constexpr int kTileButton = 22;
        static_assert(kTileButtonsTop + kTileButton + 6 == PrintTile::kHeight);

        // Where Browse starts: the folder of the last file chosen in this process.
        juce::File& lastBrowseFolder()
        {
            static juce::File folder;
            return folder;
        }

        juce::String fromStd(const std::string& text)
        {
            return juce::String::fromUTF8(text.data(), static_cast<int>(text.size()));
        }

        juce::String rateText(std::uint32_t rate)
        {
            if (rate % 1000 == 0)
                return juce::String(rate / 1000) + " kHz";
            return juce::String(rate / 1000.0, 1) + " kHz";
        }

        juce::String channelsText(int channels)
        {
            return channels == 1 ? "mono" : channels == 2 ? "stereo" : juce::String(channels) + " channels";
        }

        juce::String speedText(double cents, double sourceBpm)
        {
            const juce::String c = fromStd(units::formatCents(cents)) + " c";
            if (sourceBpm > 0.0)
                return fromStd(units::formatBpm(sourceBpm * units::ratioFromCents(cents))) + " BPM (" + c + ")";
            return c;
        }

        float widthOf(const juce::Font& font, const juce::String& text)
        {
            return juce::GlyphArrangement::getStringWidth(font, text);
        }

        int textWidth(const juce::Font& font, const juce::String& text)
        {
            return static_cast<int>(std::ceil(widthOf(font, text)));
        }

        // The width a label takes to show its text whole on one line.
        int widthFor(const juce::Label& label)
        {
            return textWidth(label.getFont(), label.getText()) + label.getBorderSize().getLeftAndRight() + 1;
        }

        // A text cut in its middle to fit a width: its start, "..." and its end, two thirds of what is kept from the
        // start. A print's name ends in what tells it from the others (its tempos, its key, its type), so the end stays.
        juce::String cutInTheMiddle(const juce::Font& font, const juce::String& text, float width)
        {
            if (widthOf(font, text) <= width)
                return text;
            const juce::String dots("...");
            juce::String best = dots;
            int low = 1;
            int high = text.length() - 1;
            while (low <= high)
            {
                const int kept = (low + high) / 2;
                const int head = (2 * kept + 2) / 3;
                const juce::String cut = text.substring(0, head) + dots + text.substring(text.length() - (kept - head));
                if (widthOf(font, cut) <= width)
                {
                    best = cut;
                    low = kept + 1;
                }
                else
                {
                    high = kept - 1;
                }
            }
            return best;
        }

        void styleLabel(juce::Label& label, float height, juce::Colour colour, bool bold = false)
        {
            label.setFont(ui::font(height, bold));
            label.setColour(juce::Label::textColourId, colour);
            label.setJustificationType(juce::Justification::centredLeft);
            label.setMinimumHorizontalScale(0.8f);
            label.setBorderSize(juce::BorderSize<int>(0));
        }

        // Whether the text changed.
        bool setLabel(juce::Label& label, const juce::String& text)
        {
            if (label.getText() == text)
                return false;
            label.setText(text, juce::dontSendNotification);
            return true;
        }

        bool sameLines(const std::vector<view::Line>& a, const std::vector<view::Line>& b)
        {
            return std::equal(a.begin(), a.end(), b.begin(), b.end(),
                              [](const view::Line& x, const view::Line& y) { return x.text == y.text && x.tone == y.tone; });
        }

        // The tile of a job of the last PRINT: a print by its file's name, with its length and its peak beside the
        // source's own true peak (6.8.5), so overs already in the master show as such; a job that is not a file by
        // its speed, with what became of it.
        PrintTile::Content jobTile(const PrintService::PrintResult& r, double sourceBpm)
        {
            using Status = PrintService::PrintResult::Status;
            PrintTile::Content c;
            c.name = speedText(r.cents, sourceBpm);
            c.nameColour = ui::tokens::light;
            c.namePath = r.file != juce::File() ? r.file.getFullPathName() : juce::String();
            c.detailColour = ui::tokens::steel;
            switch (r.status)
            {
            case Status::Queued:
                c.detail = "queued";
                c.nameColour = ui::tokens::steel;
                break;
            case Status::Running:
                c.detail = "printing ...";
                c.nameColour = ui::tokens::silver;
                break;
            case Status::Done:
            {
                c.name = r.file.getFileName();
                const juce::String sourcePeak = fromStd(view::dbfsText(r.sourceTruePeak)).upToFirstOccurrenceOf(" dBFS", false, false);
                c.detail = fromStd(view::lengthText(r.sampleRate > 0 ? static_cast<double>(r.frames) / r.sampleRate : -1.0)) + "   peak "
                           + fromStd(view::dbfsText(r.peak)) + " (source " + sourcePeak + ")";
                if (r.file.existsAsFile())
                    c.file = r.file;
                break;
            }
            case Status::Refused:
                c.detail = r.message;
                c.nameColour = ui::tokens::red;
                break;
            case Status::Failed:
                c.detail = "failed: " + r.message;
                c.nameColour = ui::tokens::red;
                break;
            case Status::Cancelled:
                c.detail = "cancelled";
                c.nameColour = ui::tokens::steel;
                break;
            }
            c.note = r.note;
            c.noteTooltip = r.note;
            return c;
        }
    }

    // ---- DragTile ----

    DragTile::DragTile()
    {
        setMouseCursor(juce::MouseCursor::DraggingHandCursor);
       #if JUCE_MAC
        setTooltip("Drag the print to FL's Playlist, a sampler or Finder");
       #else
        setTooltip("Drag the print to FL's Playlist, a sampler or Explorer");
       #endif
    }

    void DragTile::setFile(const juce::File& file)
    {
        target = file;
        setVisible(file != juce::File());
        repaint();
    }

    void DragTile::paint(juce::Graphics& g)
    {
        // A silver-outlined pill: the one thing in the panel that is picked up and moved.
        const auto area = getLocalBounds().toFloat().reduced(1.0f);
        const float radius = area.getHeight() * 0.5f;
        g.setColour(ui::tokens::silver.withAlpha(0.14f));
        g.fillRoundedRectangle(area, radius);
        g.setColour(ui::tokens::silver);
        g.drawRoundedRectangle(area.reduced(0.5f), radius - 0.5f, 1.0f);
        g.setFont(ui::font(12.5f, true));
        g.drawText("drag me", area, juce::Justification::centred);
    }

    void DragTile::mouseDown(const juce::MouseEvent&)
    {
        dragStarted = false;
    }

    void DragTile::mouseDrag(const juce::MouseEvent& e)
    {
        if (dragStarted || e.getDistanceFromDragStart() < 5 || !target.existsAsFile())
            return;
        dragStarted = true;
        // The operating system's drag: JUCE runs it on its own pool thread, with nothing that refers back to us.
        juce::DragAndDropContainer::performExternalDragDropOfFiles({target.getFullPathName()}, false, this);
    }

    // ---- TilesWindow ----

    void TilesWindow::mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel)
    {
        // A wheel's notch: to the next tile's top that way. Fine scrolling, and sideways, as any viewport.
        if (pitch <= 0 || wheel.isSmooth || wheel.deltaY == 0.0f || std::abs(wheel.deltaX) > std::abs(wheel.deltaY)
            || !canScrollVertically())
        {
            juce::Viewport::mouseWheelMove(e, wheel);
            return;
        }
        const bool down = wheel.deltaY < 0.0f;
        const int at = getViewPositionY();
        const int next = down ? (at / pitch + 1) * pitch : (at + pitch - 1) / pitch * pitch - pitch;
        setViewPosition(getViewPositionX(), std::max(0, next));
    }

    // ---- PrintTile ----

    PrintTile::PrintTile()
    {
        styleLabel(name, 13.5f, ui::tokens::light, true);
        styleLabel(detail, 12.5f, ui::tokens::steel);
        // The note is on the buttons' line, or on two lines beside them when one is too short for it.
        styleLabel(note, 12.0f, ui::tokens::steel);
        note.setMinimumHorizontalScale(1.0f);
        show.getProperties().set("fontHeight", 12.0f);
        copy.getProperties().set("fontHeight", 12.0f);
       #if JUCE_MAC
        show.setTooltip("Show in Finder");
       #else
        show.setTooltip("Show in Explorer");
       #endif
        copy.setTooltip("Copy the file's path");
        show.onClick = [this] {
            if (shown.file.existsAsFile())
                shown.file.revealToUser();
        };
        copy.onClick = [this] { juce::SystemClipboard::copyTextToClipboard(shown.file.getFullPathName()); };

        name.setComponentID("name");
        detail.setComponentID("detail");
        note.setComponentID("note");
        drag.setComponentID("drag");
        show.setComponentID("show");
        copy.setComponentID("copy");
        addAndMakeVisible(name);
        addAndMakeVisible(detail);
        addChildComponent(note);
        addChildComponent(drag);
        addChildComponent(show);
        addChildComponent(copy);
    }

    void PrintTile::setContent(const Content& content)
    {
        if (content == shown)
            return;
        shown = content;
        name.setColour(juce::Label::textColourId, content.nameColour);
        detail.setColour(juce::Label::textColourId, content.detailColour);
        note.setText(content.note, juce::dontSendNotification);
        note.setTooltip(content.noteTooltip);
        note.setVisible(content.note.isNotEmpty());
        const bool onDisk = content.file != juce::File();
        drag.setFile(content.file);
        show.setVisible(onDisk);
        copy.setVisible(onDisk);
        layout();
    }

    void PrintTile::paint(juce::Graphics& g)
    {
        // deck-style.md, "Groups": a wash panel with a 12 px radius, no border.
        ui::drawWashPanel(g, getLocalBounds().toFloat());
    }

    void PrintTile::resized()
    {
        layout();
    }

    void PrintTile::layout()
    {
        const int left = kTilePad;
        const int width = std::max(0, getWidth() - 2 * kTilePad);
        name.setBounds(left, kTileTop, width, kTileName);
        detail.setBounds(left, kTileTop + kTileName, width, kTileDetail);

        // The drag tile, Show and Copy path while the print is a file; the note after them.
        int x = left;
        if (shown.file != juce::File())
        {
            drag.setBounds(x, kTileButtonsTop, 78, kTileButton);
            show.setBounds(drag.getRight() + 6, kTileButtonsTop, 56, kTileButton);
            copy.setBounds(show.getRight() + 6, kTileButtonsTop, 84, kTileButton);
            x = copy.getRight() + 12;
        }
        note.setBounds(x, kTileButtonsTop - 2, std::max(0, left + width - x), kTileButton + 4);

        // A name wider than the tile is cut in its middle; its tooltip is then the whole name, the file's path
        // otherwise.
        const juce::String cut = cutInTheMiddle(name.getFont(), shown.name, static_cast<float>(name.getWidth()));
        name.setText(cut, juce::dontSendNotification);
        name.setTooltip(cut != shown.name ? shown.name : shown.namePath);

        // The line under it: a file's name it starts with is cut in its middle too, and the numbers after the name
        // stay. A line that is not shown whole is whole in its tooltip.
        juce::String numbers = shown.detail;
        if (shown.detailName.isNotEmpty() && shown.detail.startsWith(shown.detailName))
        {
            const juce::String rest = shown.detail.substring(shown.detailName.length());
            const float room = static_cast<float>(detail.getWidth()) - widthOf(detail.getFont(), rest) - 1.0f;
            numbers = cutInTheMiddle(detail.getFont(), shown.detailName, room) + rest;
        }
        detail.setText(numbers, juce::dontSendNotification);
        detail.setTooltip(numbers != shown.detail || widthOf(detail.getFont(), numbers) > static_cast<float>(detail.getWidth())
                              ? shown.detail
                              : juce::String());
    }

    // ---- PrintPanel ----

    PrintPanel::PrintPanel(Processor& processorIn, ui::QuestionBox& questionIn)
        : processor(processorIn),
          question(questionIn)
    {
        // ---- on Settings: the export role and the print format (added and placed by the window) ----
        role.setTooltipAt(0, "MASTER: FL's export is the original, the held speed ignored (6.8.4)");
        role.setTooltipAt(1, "EFFECT: FL's export gets what TAPE plays, for a Deck on a bus");
        format.getProperties().set("fontHeight", 12.5f);
        format.setTooltip("What prints are for: change it here");
        format.onClick = [this] { askFormat(false); };

        // ---- the arm row ----
        arm.getProperties().set("fontHeight", kArmFont);
        arm.getProperties().set("armed", true);
        arm.setClickingTogglesState(false);
        arm.setTooltip("PRINT ON EXPORT: with this armed, FL's export of the project also writes the varispeeded print, "
                       "named after the project (6.8.3)");
        arm.onClick = [this] { pressArm(); };
        addAndMakeVisible(arm);
        // What an export will write: on one line, or on two beside a long project name.
        styleLabel(sentence, 13.0f, ui::tokens::steel);
        sentence.setMinimumHorizontalScale(1.0f);
        sentence.setInterceptsMouseClicks(false, false);
        addAndMakeVisible(sentence);
        addAndMakeVisible(projectCaption);
        project.setFontHeight(13.5f);
        project.setPlaceholder("untitled");
       #if JUCE_MAC
        // On Windows an empty field takes the name from FL's window title at a file print (6.8.5); on macOS that title
        // is not read yet (PrintService::flMainWindowTitle), so the field says to type it.
        project.setTooltip("The project's name, for the prints' names and folder. Type it: on macOS it is not taken "
                           "from FL's window yet");
       #else
        project.setTooltip("The project's name, for the prints' names and folder");
       #endif
        addAndMakeVisible(project);

        // ---- the drop zone ----
        styleLabel(dropText, 13.0f, ui::tokens::steel);
        dropText.setText("drop a WAV, AIFF, FLAC or MP3 here, or", juce::dontSendNotification);
        dropText.setInterceptsMouseClicks(false, false);
        addAndMakeVisible(dropText);
        browseButton.getProperties().set("fontHeight", 13.0f);
        browseButton.onClick = [this] { browse(); };
        addAndMakeVisible(browseButton);
        // The loaded file's line. It takes the mouse, for the tooltip with the whole name.
        styleLabel(source, 13.5f, ui::tokens::light);
        addChildComponent(source);
        // PRINT is the panel's action: a light pill (deck-style.md, "Shapes").
        printButton.getProperties().set("fontHeight", 13.5f);
        printButton.setClickingTogglesState(false);
        printButton.setToggleState(true, juce::dontSendNotification);
        printButton.setEnabled(false);
        printButton.onClick = [this] { startPrint(); };
        addAndMakeVisible(printButton);

        // ---- the file's key and tempos ----
        styleLabel(keyLine, 13.0f, ui::tokens::light);
        keyLine.setInterceptsMouseClicks(false, false);
        addChildComponent(keyLine);
        lock.getProperties().set("fontHeight", 11.0f);
        lock.setTooltip("LOCK: the detected key and its tuning become the typed key (9.2)");
        lock.onClick = [this] {
            if (!onEdit)
                return;
            view::Inputs in;
            in.settings = processor.settings();
            in.status = processor.status();
            in.printAnalysis = processor.printAnalysis();
            onEdit(view::lockDetectedKey(in));
        };
        addChildComponent(lock);
        styleLabel(keyNote, 12.0f, ui::tokens::steel);
        addChildComponent(keyNote);
        styleLabel(tempos, 12.0f, ui::tokens::steel);
        addChildComponent(tempos);

        // ---- "PRINT at" ----
        printAt.setBorderSize(juce::BorderSize<int>(0, 0, 0, 2));
        addAndMakeVisible(printAt);
        styleLabel(total, 14.0f, ui::tokens::light, true);
        total.setInterceptsMouseClicks(false, false);
        addAndMakeVisible(total);
        addAndMakeVisible(andCaption);
        speeds.setValueWidth(kSpeedsWidth);
        speeds.setFontHeight(13.5f);
        speeds.setPlaceholder("further speeds: 110, -1 st");
        speeds.setTooltip("Further speeds to print: result BPMs (\"140 and 110\") or totals (\"+1 st\", \"-5 %\")");
        addAndMakeVisible(speeds);
        cancelButton.getProperties().set("fontHeight", 12.5f);
        cancelButton.onClick = [this] { processor.printService().cancel(); };
        addChildComponent(cancelButton);
        // What the last action or the running print says: on one line or two.
        styleLabel(message, 12.5f, ui::tokens::steel);
        message.setMinimumHorizontalScale(1.0f);
        addAndMakeVisible(message);

        // ---- the tiles ----
        tilesViewport.setPitch(kTilePitch);
        tilesViewport.setViewedComponent(&tileList, false);
        tilesViewport.setScrollBarsShown(true, false);
        tilesViewport.setScrollBarThickness(kScrollBar);
        tilesViewport.setScrollOnDragMode(juce::Viewport::ScrollOnDragMode::never);
        tilesViewport.getVerticalScrollBar().setColour(juce::ScrollBar::thumbColourId, ui::tokens::line);
        addAndMakeVisible(tilesViewport);

        // ---- the last two lines ----
        styleLabel(preFader, 12.0f, ui::tokens::steel);
        preFader.setInterceptsMouseClicks(false, false);
        addAndMakeVisible(preFader);
        styleLabel(folder, 12.0f, ui::tokens::steel);
        addAndMakeVisible(folder);
        styleLabel(partials, 12.0f, ui::tokens::red);
        partials.setJustificationType(juce::Justification::centredRight);
        addAndMakeVisible(partials);

        // The names the window's tests find the parts by.
        arm.setComponentID("arm");
        sentence.setComponentID("arm.sentence");
        projectCaption.setComponentID("project.caption");
        project.setComponentID("project");
        dropText.setComponentID("drop.text");
        browseButton.setComponentID("browse");
        source.setComponentID("source");
        printButton.setComponentID("print");
        keyLine.setComponentID("key");
        lock.setComponentID("lock");
        keyNote.setComponentID("key.note");
        tempos.setComponentID("tempos");
        printAt.setComponentID("printAt");
        total.setComponentID("total");
        andCaption.setComponentID("and");
        speeds.setComponentID("speeds");
        cancelButton.setComponentID("cancel");
        message.setComponentID("message");
        tilesViewport.setComponentID("tiles");
        preFader.setComponentID("preFader");
        folder.setComponentID("folder");
        partials.setComponentID("partials");

        role.onChoose = [this](int index) {
            if (onEdit)
                onEdit(view::chooseRole({}, index == 1 ? ExportRole::Effect : ExportRole::Master));
        };
        project.onCommit = [this](const juce::String& text) {
            if (onEdit)
                onEdit(view::typeProject({}, text.toStdString()));
        };
        speeds.onCommit = [this](const juce::String& text) {
            if (!onEdit)
                return;
            view::Inputs in;
            in.settings = processor.settings();
            in.status = processor.status();
            onEdit(view::typePrintSpeeds(in, text.toStdString()));
        };
    }

    PrintPanel::~PrintPanel()
    {
        chooser.reset();  // cancels an open dialog and joins its thread
        tilesViewport.setViewedComponent(nullptr, false);
    }

    bool PrintPanel::isPrintable(const juce::File& file)
    {
        return file.hasFileExtension("wav;wave;aif;aiff;aifc;flac;mp3");
    }

    bool PrintPanel::fileLoaded() const noexcept
    {
        return service.source.state != PrintService::SourceInfo::State::None;
    }

    // ---- refreshing ----

    void PrintPanel::refresh(const view::View& v, const view::Inputs& in)
    {
        bool rowsChanged = false;
        bool tilesChanged = false;

        role.setSelected(v.exportRole == ExportRole::Effect ? 1 : 0);
        armed = v.printArmed;
        arm.setToggleState(v.printArmed, juce::dontSendNotification);
        const juce::String armText = fromStd(v.printArm).upToFirstOccurrenceOf(" [armed]", false, false) + (v.printArmed ? "  armed" : "");
        if (arm.getButtonText() != armText)
        {
            arm.setButtonText(armText);
            rowsChanged = true;
        }
        rowsChanged |= setLabel(sentence, fromStd(v.exportShort));
        project.setText(fromStd(v.project));
        if (const int fitted = project.fittedWidth(); fitted != projectFitted)
        {
            projectFitted = fitted;
            rowsChanged = true;
        }
        if (const bool typed = project.isBeingEdited(); typed != projectTyped)
        {
            projectTyped = typed;
            rowsChanged = true;
        }

        // The file's key (T3.06), LOCK while a key was detected, and the tempo suggestions.
        rowsChanged |= setLabel(keyLine, fromStd(v.printKey));
        keyLine.setColour(juce::Label::textColourId, ui::toneColour(v.printKeyTone));
        rowsChanged |= setLabel(keyNote, fromStd(v.printKeyNote));
        rowsChanged |= setLabel(tempos, fromStd(v.printTempos));
        if (const bool running = in.printAnalysis.state == AnalysisService::FileResult::State::Running; running != analysing)
        {
            analysing = running;
            rowsChanged = true;
        }
        if (const bool wanted = !v.printKeyNote.empty(); wanted != lockWanted)
        {
            lockWanted = wanted;
            lock.setVisible(fileLoaded() && lockWanted);
            rowsChanged = true;
        }

        // The last export's print (6.8.3): the first tile. Complete or not, it is a file once the export is over; a
        // provisional one is written again if the export goes on.
        using ExportStatus = PrintService::ExportResult::Status;
        const bool written = in.exportPrint.status == ExportStatus::Done || in.exportPrint.status == ExportStatus::Incomplete;
        if (!sameLines(v.exportPrint, exportLines) || in.exportPrint.file != exportFile || written != exportWritten)
        {
            exportLines = v.exportPrint;
            exportFile = in.exportPrint.file;
            exportWritten = written;
            tilesChanged = true;
        }
        // The jobs that are not files yet are named by their speed, at the Deck's source tempo.
        if (const double bpm = view::sourceBpm(in); bpm != shownSourceBpm)
        {
            shownSourceBpm = bpm;
            tilesChanged = true;
        }

        setLabel(preFader, fromStd(v.printPreFader));
        speeds.setText(fromStd(v.printSpeeds));
        rowsChanged |= setLabel(total, fromStd(v.printTotal));
        if (!formatRead)
            refreshFormat();

        const std::uint64_t change = processor.printService().changeCount();
        if (change != lastChange)
        {
            lastChange = change;
            auto& print = processor.printService();
            service.source = print.source();
            service.results = print.results();
            service.progress = print.progress();
            service.busy = print.busy();
            applyService();
            rowsChanged = false;
            tilesChanged = false;
        }
        if (rowsChanged)
            layoutRows();
        if (tilesChanged)
            updateTiles();

        // The folder follows the project's name and the print folder setting. Working it out can read the settings file
        // (the default print folder), so it is done when those change and every 2 s, not 30 times a second; its size and
        // leftovers are read again when it changes, after a print, and every 5 s.
        const juce::uint32 now = juce::Time::getMillisecondCounter();
        const juce::String folderKey = in.settings.projectName + "|" + in.settings.printFolder + "|"
                                       + (in.settings.printBeside ? "beside|" + processor.printService().source().file.getFullPathName() : "");
        if (folderKey != lastFolderKey || now >= nextFolderCheck)
        {
            lastFolderKey = folderKey;
            nextFolderCheck = now + 2000;
            currentFolder = shownFolder != juce::File() ? shownFolder : processor.printService().folderFor(processor.makePrintRequest());
        }
        if (currentFolder != scannedFolder || now >= nextFolderScan)
            refreshFolder(currentFolder);
        if (messageUntil != 0 && juce::Time::getMillisecondCounter() >= messageUntil)
        {
            messageUntil = 0;
            setMessage({}, Tone::Dim);
        }
    }

    void PrintPanel::refreshFormat()
    {
        formatRead = true;
        knownFormat = processor.printService().formatChoice();
        juce::String text = "not chosen yet: asked at the first PRINT";
        if (knownFormat.has_value())
        {
            if (knownFormat->format == print::SampleFormat::Float32)
                text = PrintService::kFormatFloatAnswer;
            else
                text = juce::String(PrintService::kFormatInt24Answer)
                       + (knownFormat->overs == print::OversRule::Trim ? ", overs trimmed" : ", overs as float");
        }
        format.setButtonText(text);
    }

    void PrintPanel::showService(const ServiceState& state)
    {
        service = state;
        lastChange = processor.printService().changeCount();
        applyService();
    }

    void PrintPanel::applyService()
    {
        using State = PrintService::SourceInfo::State;
        using Status = PrintService::PrintResult::Status;

        // The loaded file's line: its name, then its length, rate and true peak, or what went wrong.
        const PrintService::SourceInfo& info = service.source;
        sourceLead = {};
        sourceName = info.file.getFileName();
        sourceRest = {};
        sourcePath = info.file.getFullPathName();
        switch (info.state)
        {
        case State::None:
            sourceName = {};
            break;
        case State::Loading:
            sourceLead = "loading ";
            sourceRest = " ...";
            source.setColour(juce::Label::textColourId, ui::tokens::steel);
            break;
        case State::Ready:
            sourceRest = "   " + fromStd(view::lengthText(info.seconds())) + "   " + rateText(info.sampleRate) + " "
                         + channelsText(info.channels) + "   true peak " + fromStd(view::dbfsText(info.truePeak));
            source.setColour(juce::Label::textColourId, ui::tokens::light);
            break;
        case State::Failed:
            sourceRest = ": " + info.message;
            source.setColour(juce::Label::textColourId, ui::tokens::red);
            break;
        }
        // The key and the tempos are the file's: their lines are there with a file, and take no room without one, or
        // while they say nothing (layoutRows).
        const bool loaded = fileLoaded();
        source.setVisible(loaded);
        dropText.setVisible(!loaded);
        keyLine.setVisible(loaded);
        keyNote.setVisible(loaded);
        tempos.setVisible(loaded);
        lock.setVisible(loaded && lockWanted);

        printButton.setEnabled(info.state == State::Ready && !service.busy);
        cancelButton.setVisible(service.busy);

        const int done = static_cast<int>(std::count_if(service.results.begin(), service.results.end(),
                                                         [](const PrintService::PrintResult& r) { return r.status == Status::Done; }));
        const PrintService::Progress& progress = service.progress;
        if (service.busy && progress.job >= 0 && progress.total > 0)
        {
            const int percent = static_cast<int>(100 * progress.done / std::max<std::int64_t>(1, progress.total));
            setMessage(juce::String(progress.dryRun ? "measuring the peak for 24-bit: " : "printing: ") + juce::String(percent) + " %  ("
                           + juce::String(progress.job + 1) + " of " + juce::String(static_cast<int>(service.results.size())) + ")",
                       Tone::Accent);
            messageUntil = 0;
        }
        else if (service.busy)
        {
            setMessage("loading ...", Tone::Dim);
            messageUntil = 0;
        }
        else if (messageUntil == 0)
        {
            setMessage(done > 0 ? juce::String(done) + (done == 1 ? " print" : " prints") + " written" : juce::String(), Tone::Dim);
        }

        if (done != lastDoneCount)
        {
            lastDoneCount = done;
            nextFolderScan = 0;  // the folder changed
        }
        layoutRows();
        updateTiles();
    }

    void PrintPanel::refreshFolder(const juce::File& folderNow)
    {
        nextFolderScan = juce::Time::getMillisecondCounter() + 5000;
        scannedFolder = folderNow;
        const std::uint64_t bytes = folderNow.isDirectory() ? PrintService::folderBytes(folderNow) : 0;
        folderPath = folderNow.getFullPathName();
        folderSize = fromStd(view::bytesText(bytes));
        folder.setTooltip(folderPath);

        // Prints a crash left incomplete (6.8.1): the first by its name, all of them in the tooltip.
        const auto incomplete = PrintService::partialPrints(folderNow);
        juce::String text;
        juce::StringArray all;
        for (const auto& partial : incomplete)
            all.add(fromStd(print::utf8FromPath(partial.path.filename())) + " " + fromStd(view::lengthText(partial.seconds())));
        if (!all.isEmpty())
        {
            text = "incomplete: " + all[0];
            if (all.size() > 1)
                text += " and " + juce::String(all.size() - 1) + " more";
        }
        setLabel(partials, text);
        partials.setTooltip(all.joinIntoString("\n"));
        layoutRows();
        // A print deleted from the folder is no longer a file to drag or show.
        updateTiles();
    }

    void PrintPanel::setFolderForDisplay(const juce::File& folderToShow)
    {
        shownFolder = folderToShow;
        nextFolderCheck = 0;
        nextFolderScan = 0;
    }

    void PrintPanel::setMessage(const juce::String& text, Tone tone)
    {
        setLabel(message, text);
        message.setColour(juce::Label::textColourId, ui::toneColour(tone));
        // A message longer than its place is whole in its tooltip.
        message.setTooltip(widthOf(message.getFont(), text) > static_cast<float>(message.getWidth()) ? text : juce::String());
    }

    // ---- the tiles ----

    void PrintPanel::updateTiles()
    {
        // The export's print first: its state and file, its size under it, then its notes.
        std::vector<PrintTile::Content> contents;
        const bool exportShown = !exportLines.empty();
        if (exportShown)
        {
            PrintTile::Content c;
            c.name = fromStd(exportLines[0].text);
            c.nameColour = ui::toneColour(exportLines[0].tone);
            c.namePath = exportFile != juce::File() ? exportFile.getFullPathName() : juce::String();
            c.detail = exportLines.size() > 1 ? fromStd(exportLines[1].text) : juce::String();
            // A print left incomplete says its file there, with its length and its peak after the name.
            if (exportFile != juce::File() && c.detail.startsWith(exportFile.getFileName()))
                c.detailName = exportFile.getFileName();
            c.detailColour = ui::tokens::steel;
            juce::StringArray notes;
            for (std::size_t i = 2; i < exportLines.size(); ++i)
                notes.add(fromStd(exportLines[i].text));
            c.note = notes.joinIntoString("   ");
            c.noteTooltip = notes.joinIntoString("\n");
            if (exportWritten && exportFile.existsAsFile())
                c.file = exportFile;
            contents.push_back(std::move(c));
        }
        // Then the jobs of the last PRINT. The service lists them in the order asked and writes them in that order,
        // so the newest is the last: it leads.
        std::vector<double> jobs;
        for (auto r = service.results.rbegin(); r != service.results.rend(); ++r)
        {
            contents.push_back(jobTile(*r, shownSourceBpm));
            jobs.push_back(r->cents);
        }

        while (tiles.size() < static_cast<int>(contents.size()))
            tileList.addChildComponent(tiles.add(new PrintTile()));
        for (int i = 0; i < tiles.size(); ++i)
        {
            const bool used = i < static_cast<int>(contents.size());
            if (used)
            {
                tiles[i]->setComponentID(exportShown && i == 0 ? "tile.export" : "tile.print");
                tiles[i]->setContent(contents[static_cast<std::size_t>(i)]);
            }
            tiles[i]->setVisible(used);
        }
        tilesShown = static_cast<int>(contents.size());
        layoutTiles();

        // Another list (a new PRINT, another export): it shows from its top. The same list stays where it was scrolled.
        const bool another = jobs != listedJobs || exportShown != listedExport || exportFile != listedExportFile
                             || (service.busy && !listedBusy);
        listedJobs = std::move(jobs);
        listedExport = exportShown;
        listedExportFile = exportFile;
        listedBusy = service.busy;
        if (another)
            tilesViewport.setViewPosition(0, 0);
    }

    juce::String PrintPanel::exportTileText() const
    {
        juce::StringArray texts;
        for (const auto& line : exportLines)
            texts.add(fromStd(line.text));
        return texts.joinIntoString("\n");
    }

    // ---- actions ----

    void PrintPanel::loadFile(const juce::File& file)
    {
        if (!isPrintable(file))
        {
            setMessage("Print takes WAV, AIFF, FLAC and MP3 files", Tone::Warning);
            messageUntil = juce::Time::getMillisecondCounter() + 6000;
            return;
        }
        lastBrowseFolder() = file.getParentDirectory();
        processor.printService().loadSource(file);
        setMessage({}, Tone::Dim);
    }

    void PrintPanel::browse()
    {
        juce::File start = lastBrowseFolder();
        if (!start.isDirectory())
            start = juce::File::getSpecialLocation(juce::File::userDocumentsDirectory);
        chooser = std::make_unique<juce::FileChooser>("A file to print", start, "*.wav;*.wave;*.aif;*.aiff;*.aifc;*.flac;*.mp3");
        juce::Component::SafePointer<PrintPanel> safe(this);
        chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                             [safe](const juce::FileChooser& c) {
                                 if (safe == nullptr)
                                     return;
                                 const juce::File chosen = c.getResult();
                                 if (chosen != juce::File())
                                     safe->loadFile(chosen);
                             });
    }

    void PrintPanel::startPrint()
    {
        auto& print = processor.printService();
        const PrintService::StartResult start = print.print(processor.makePrintRequest());
        switch (start.status)
        {
        case PrintService::StartStatus::Started:
            setMessage(start.refused > 0 ? juce::String(start.refused) + " speed(s) refused: see below" : juce::String("printing ..."),
                       start.refused > 0 ? Tone::Warning : Tone::Accent);
            messageUntil = 0;
            break;
        case PrintService::StartStatus::NeedsFormatChoice:
            askFormat(true);
            break;
        case PrintService::StartStatus::NoSource:
        case PrintService::StartStatus::SourceFailed:
        case PrintService::StartStatus::NothingToPrint:
        case PrintService::StartStatus::Busy:
            setMessage(start.message, Tone::Warning);
            messageUntil = juce::Time::getMillisecondCounter() + 8000;
            break;
        }
        lastChange = ~std::uint64_t{0};
    }

    void PrintPanel::askFormat(bool thenPrint)
    {
        juce::Component::SafePointer<PrintPanel> safe(this);
        askFormat(thenPrint ? std::function<void()>([safe] {
            if (safe != nullptr)
                safe->startPrint();
        })
                            : std::function<void()>());
    }

    void PrintPanel::askFormat(std::function<void()> then)
    {
        // 6.8.5: asked once, with the overs rule for 24-bit; the answer lives in the settings file.
        juce::Component::SafePointer<PrintPanel> safe(this);
        question.ask("PRINT", PrintService::kFormatQuestion,
                     {PrintService::kFormatInt24Answer, PrintService::kFormatFloatAnswer}, [safe, then](int answer) {
                         if (safe == nullptr || answer < 0)
                             return;
                         if (answer == 1)
                         {
                             safe->chooseFormat({print::SampleFormat::Float32, print::OversRule::Float}, then);
                             return;
                         }
                         safe->question.ask("PRINT: 24-bit", PrintService::kOversQuestion,
                                            {PrintService::kOversTrimAnswer, PrintService::kOversFloatAnswer},
                                            [safe, then](int overs) {
                                                if (safe == nullptr || overs < 0)
                                                    return;
                                                safe->chooseFormat({print::SampleFormat::Int24,
                                                                    overs == 0 ? print::OversRule::Trim : print::OversRule::Float},
                                                                   then);
                                            });
                     });
    }

    void PrintPanel::pressArm()
    {
        if (!onEdit)
            return;
        if (armed)
        {
            onEdit(view::setPrintArmed({}, false));
            return;
        }
        // T3.05: an export never asks during a render, so the format is asked when arming if it never was.
        if (!processor.printService().formatChoice().has_value())
        {
            juce::Component::SafePointer<PrintPanel> safe(this);
            askFormat(std::function<void()>([safe] {
                if (safe != nullptr && safe->onEdit)
                    safe->onEdit(view::setPrintArmed({}, true));
            }));
            return;
        }
        onEdit(view::setPrintArmed({}, true));
    }

    void PrintPanel::chooseFormat(PrintService::FormatChoice choice, const std::function<void()>& then)
    {
        if (!processor.printService().setFormatChoice(choice))
        {
            setMessage("the answer could not be saved: " + processor.printService().settings().lastError(), Tone::Warning);
            messageUntil = juce::Time::getMillisecondCounter() + 8000;
            return;
        }
        refreshFormat();
        if (then)
            then();
    }

    // ---- drops ----

    bool PrintPanel::isInterestedInFileDrag(const juce::StringArray& files)
    {
        return files.size() == 1 && isPrintable(juce::File(files[0]));
    }

    void PrintPanel::fileDragEnter(const juce::StringArray&, int, int)
    {
        dropHighlight = true;
        repaint();
    }

    void PrintPanel::fileDragExit(const juce::StringArray&)
    {
        dropHighlight = false;
        repaint();
    }

    void PrintPanel::filesDropped(const juce::StringArray& files, int, int)
    {
        dropHighlight = false;
        repaint();
        if (!files.isEmpty())
            loadFile(juce::File(files[0]));
    }

    // ---- painting and layout ----

    juce::Rectangle<int> PrintPanel::dropZone() const
    {
        return {0, kArmRow + kRowGap, getWidth(), kDropHeight};
    }

    void PrintPanel::paint(juce::Graphics& g)
    {
        // The drop zone: a dashed hairline, silver with a wash while a file is held over the panel.
        const auto drop = dropZone().toFloat();
        if (dropHighlight)
        {
            g.setColour(ui::tokens::silver.withAlpha(0.16f));
            g.fillRoundedRectangle(drop, 12.0f);
        }
        const float dashes[] = {5.0f, 4.0f};
        g.setColour(dropHighlight ? ui::tokens::silver : ui::tokens::line);
        juce::Path outline;
        outline.addRoundedRectangle(drop.reduced(0.5f), 12.0f);
        juce::Path dashed;
        juce::PathStrokeType(1.0f).createDashedStroke(dashed, outline, dashes, 2);
        g.fillPath(dashed);
    }

    void PrintPanel::resized()
    {
        layoutRows();
    }

    void PrintPanel::setShownHeight(int height)
    {
        if (height == shownHeight)
            return;
        shownHeight = height;
        layoutRows();
    }

    void PrintPanel::layoutRows()
    {
        const int width = getWidth();

        // ---- the arm row: the pill as wide as its words with "armed" after them, so it keeps its width when it is
        // armed (as on the Speed tab); the project at the right, its field as wide as the name, and at its widest
        // while the name is typed; the sentence between.
        const juce::String words = arm.getButtonText().upToFirstOccurrenceOf("  armed", false, false) + "  armed";
        arm.setBounds(0, 2, std::min(width / 2, textWidth(ui::font(kArmFont, true), words) + 28), kArmRow - 4);
        const int projectWidth = projectTyped ? kProjectMax : juce::jlimit(kProjectMin, kProjectMax, project.fittedWidth());
        project.setValueWidth(projectWidth);
        project.setBounds(width - projectWidth, 3, projectWidth, kArmRow - 6);
        const int captionWidth = widthFor(projectCaption);
        projectCaption.setBounds(project.getX() - 4 - captionWidth, 0, captionWidth, kArmRow);
        const int sentenceLeft = arm.getRight() + 10;
        sentence.setBounds(sentenceLeft, 0, std::max(0, projectCaption.getX() - 8 - sentenceLeft), kArmRow);

        // ---- the drop zone: what it takes and Browse, or the loaded file's line and Browse; PRINT at its right ----
        const juce::Rectangle<int> zone = dropZone();
        const int pillTop = zone.getY() + (kDropHeight - kDropPill) / 2;
        const int textLeft = zone.getX() + kDropPad;
        printButton.setBounds(zone.getRight() - 8 - kPrintWidth, pillTop, kPrintWidth, kDropPill);
        if (fileLoaded())
        {
            browseButton.setBounds(printButton.getX() - 8 - kBrowseWidth, pillTop, kBrowseWidth, kDropPill);
            source.setBounds(textLeft, pillTop, std::max(0, browseButton.getX() - 10 - textLeft), kDropPill);
            // The name is cut in its middle when the line is wider than its place; what follows the name stays. The
            // tooltip is then the whole name, the file's path otherwise.
            const juce::Font font = source.getFont();
            const float room = static_cast<float>(source.getWidth()) - widthOf(font, sourceLead + sourceRest) - 1.0f;
            const juce::String cut = cutInTheMiddle(font, sourceName, room);
            setLabel(source, sourceLead + cut + sourceRest);
            source.setTooltip(cut != sourceName ? sourceName : sourcePath);
        }
        else
        {
            const int most = printButton.getX() - 16 - kBrowseWidth - textLeft;
            dropText.setBounds(textLeft, pillTop, std::max(0, std::min(widthFor(dropText), most)), kDropPill);
            browseButton.setBounds(dropText.getRight() + 8, pillTop, kBrowseWidth, kDropPill);
        }
        int y = zone.getBottom() + kRowGap;

        // ---- the file's key with LOCK and which key names the prints; under them the tempo suggestions. Both start
        // on the panel's left edge. Each line takes room only while it says something, so a file that is not analysed
        // leaves its room to the list; while the analysis runs the tempos' line keeps its room, so nothing moves when
        // the suggestions come ----
        const bool keyRow = fileLoaded() && (keyLine.getText().isNotEmpty() || keyNote.getText().isNotEmpty());
        const bool temposRow = fileLoaded() && (tempos.getText().isNotEmpty() || analysing);
        keyLine.setBounds({});
        lock.setBounds({});
        keyNote.setBounds({});
        tempos.setBounds({});
        if (keyRow)
        {
            const bool locks = lock.isVisible();
            const int keyMost = width - (locks ? 8 + kLockWidth : 0) - 8;
            keyLine.setBounds(0, y, std::max(0, std::min(widthFor(keyLine), keyMost)), kKeyRow);
            int x = keyLine.getRight() + 8;
            if (locks)
            {
                lock.setBounds(x, y, kLockWidth, kKeyRow);
                x = lock.getRight() + 8;
            }
            keyNote.setBounds(x, y, std::max(0, width - x), kKeyRow);
            keyNote.setTooltip(widthFor(keyNote) > keyNote.getWidth() ? keyNote.getText() : juce::String());
            y += kKeyRow;
        }
        if (temposRow)
        {
            tempos.setBounds(0, y, width, kTemposRow);
            tempos.setTooltip(widthFor(tempos) > tempos.getWidth() ? tempos.getText() : juce::String());
            y += kTemposRow;
        }
        if (keyRow || temposRow)
            y += kRowGap;

        // ---- "PRINT at" the total, "and" the further speeds; Cancel while a print runs; what the print says ----
        printAt.setBounds(0, y, widthFor(printAt), kPrintAtRow);
        total.setBounds(printAt.getRight() + 2, y, widthFor(total), kPrintAtRow);
        andCaption.setBounds(total.getRight() + 6, y, widthFor(andCaption), kPrintAtRow);
        speeds.setBounds(andCaption.getRight() + 4, y + 1, kSpeedsWidth, kPrintAtRow - 2);
        int x = speeds.getRight() + 10;
        if (cancelButton.isVisible())
        {
            cancelButton.setBounds(x, y + 2, kCancelWidth, kPrintAtRow - 4);
            x = cancelButton.getRight() + 10;
        }
        message.setBounds(x, y, std::max(0, width - x), kPrintAtRow);
        message.setTooltip(widthOf(message.getFont(), message.getText()) > static_cast<float>(message.getWidth()) ? message.getText()
                                                                                                                   : juce::String());
        y += kPrintAtRow + kTilesGap;

        // ---- the tiles have what is left, down to the last two lines (layoutTiles). Those end over the window's
        // footer: in as much of the panel as shows, but never so high that the list has less than its least room ----
        const int least = y + kLeastTiles + kLastGap + 2 * kLastLine + kBottomGap;
        const int height = shownHeight < 0 ? getHeight() : juce::jlimit(std::min(least, getHeight()), getHeight(), shownHeight);
        const int lastTop = height - kBottomGap - 2 * kLastLine;
        tilesTop = y;
        tilesRoom = std::max(0, lastTop - kLastGap - y);

        // ---- the pre-fader line; the folder with its size, and at its right what a crash left in it ----
        preFader.setBounds(0, lastTop, width, kLastLine);
        const int folderTop = lastTop + kLastLine;
        const int partialsWidth = partials.getText().isEmpty() ? 0 : std::min(widthFor(partials), std::max(0, width - kFolderLeast));
        partials.setBounds(width - partialsWidth, folderTop, partialsWidth, kLastLine);
        folder.setBounds(0, folderTop, std::max(0, width - partialsWidth - (partialsWidth > 0 ? 12 : 0)), kLastLine);
        // The folder's path is cut in its middle when the line is wider than its place; the tooltip has it whole.
        {
            const juce::Font font = folder.getFont();
            const juce::String lead("folder ");
            const juce::String rest = "   " + folderSize;
            const float room = static_cast<float>(folder.getWidth()) - widthOf(font, lead + rest) - 1.0f;
            setLabel(folder, lead + cutInTheMiddle(font, folderPath, room) + rest);
        }

        layoutTiles();
    }

    void PrintPanel::layoutTiles()
    {
        // One tile under the other. A list that fits its room has it all. A longer one scrolls in a window as high as
        // the tiles that fit the room whole, so none is cut at the window's edge; with no room for one tile there is
        // no window. The tiles of a list that scrolls keep clear of the scroll bar.
        const int contentHeight = tilesShown > 0 ? tilesShown * kTilePitch - kTilesGap : 0;
        const bool scrolls = contentHeight > tilesRoom;
        const int whole = (tilesRoom + kTilesGap) / kTilePitch;
        tilesViewport.setBounds(0, tilesTop, getWidth(), scrolls ? std::max(0, whole * kTilePitch - kTilesGap) : tilesRoom);
        const int width = std::max(0, tilesViewport.getWidth() - (scrolls ? kScrollBar + 4 : 0));
        tileList.setSize(width, contentHeight);
        for (int i = 0; i < tilesShown; ++i)
            tiles[i]->setBounds(0, i * (PrintTile::kHeight + kTilesGap), width, PrintTile::kHeight);
    }
}
