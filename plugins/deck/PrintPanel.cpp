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

        void styleLabel(juce::Label& label, float height, juce::Colour colour, bool bold = false)
        {
            label.setFont(ui::font(height, bold));
            label.setColour(juce::Label::textColourId, colour);
            label.setJustificationType(juce::Justification::centredLeft);
            label.setMinimumHorizontalScale(0.8f);
        }

        void setLabel(juce::Label& label, const juce::String& text)
        {
            if (label.getText() != text)
                label.setText(text, juce::dontSendNotification);
        }
    }

    // ---- DragTile ----

    DragTile::DragTile()
    {
        setMouseCursor(juce::MouseCursor::DraggingHandCursor);
        setTooltip("Drag the print to FL's Playlist, a sampler or Explorer");
    }

    void DragTile::setFile(const juce::File& file)
    {
        target = file;
        setVisible(file != juce::File());
        repaint();
    }

    void DragTile::paint(juce::Graphics& g)
    {
        const auto area = getLocalBounds().toFloat().reduced(1.0f);
        g.setColour(ui::palette::accent.withAlpha(0.18f));
        g.fillRoundedRectangle(area, 4.0f);
        g.setColour(ui::palette::accent);
        g.drawRoundedRectangle(area, 4.0f, 1.0f);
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

    // ---- PrintPanel ----

    PrintPanel::PrintPanel(Processor& processorIn, ui::QuestionBox& questionIn)
        : processor(processorIn),
          question(questionIn)
    {
        addAndMakeVisible(title);
        addAndMakeVisible(roleCaption);
        role.setTooltipAt(0, "MASTER: FL's export is the original, the held speed ignored (6.8.4)");
        role.setTooltipAt(1, "EFFECT: FL's export gets what TAPE plays, for a Deck on a bus");
        addAndMakeVisible(role);
        addAndMakeVisible(projectCaption);
        project.setValueWidth(170);
        project.setFontHeight(14.0f);
        project.setPlaceholder("untitled");
        project.setTooltip("The project's name, for the prints' names and folder");
        addAndMakeVisible(project);
        addAndMakeVisible(formatCaption);
        format.getProperties().set("fontHeight", 13.0f);
        format.setTooltip("What prints are for: change it here");
        format.onClick = [this] { askFormat(false); };
        addAndMakeVisible(format);

        styleLabel(dropText, 13.5f, ui::palette::dim);
        dropText.setText("drop a WAV, AIFF, FLAC or MP3 here, or", juce::dontSendNotification);
        dropText.setInterceptsMouseClicks(false, false);
        addAndMakeVisible(dropText);
        browseButton.getProperties().set("fontHeight", 13.5f);
        browseButton.onClick = [this] { browse(); };
        addAndMakeVisible(browseButton);
        styleLabel(source, 14.0f, ui::palette::text);
        source.setInterceptsMouseClicks(false, false);
        addAndMakeVisible(source);

        addAndMakeVisible(printAt);
        styleLabel(total, 14.0f, ui::palette::accent, true);
        total.setInterceptsMouseClicks(false, false);
        addAndMakeVisible(total);
        addAndMakeVisible(andCaption);
        speeds.setValueWidth(176);
        speeds.setFontHeight(13.5f);
        speeds.setPlaceholder("further speeds: 110, -1 st");
        speeds.setTooltip("Further speeds to print: result BPMs (\"140 and 110\") or totals (\"+1 st\", \"-5 %\")");
        addAndMakeVisible(speeds);
        printButton.getProperties().set("fontHeight", 14.0f);
        printButton.setColour(juce::TextButton::buttonColourId, ui::palette::accent.withAlpha(0.35f));
        printButton.onClick = [this] { startPrint(); };
        addAndMakeVisible(printButton);
        cancelButton.getProperties().set("fontHeight", 13.0f);
        cancelButton.onClick = [this] { processor.printService().cancel(); };
        addChildComponent(cancelButton);
        styleLabel(message, 13.5f, ui::palette::dim);
        addAndMakeVisible(message);

        for (auto& tile : tiles)
        {
            styleLabel(tile.name, 13.5f, ui::palette::text, true);
            styleLabel(tile.detail, 13.0f, ui::palette::dim);
            styleLabel(tile.note, 12.5f, ui::palette::dim);
            tile.show.getProperties().set("fontHeight", 12.5f);
            tile.copy.getProperties().set("fontHeight", 12.5f);
            tile.show.setTooltip("Show in Explorer");
            tile.copy.setTooltip("Copy the file's path");
            auto* t = &tile;
            tile.show.onClick = [t] {
                if (t->file.existsAsFile())
                    t->file.revealToUser();
            };
            tile.copy.onClick = [t] { juce::SystemClipboard::copyTextToClipboard(t->file.getFullPathName()); };
            addChildComponent(tile.name);
            addChildComponent(tile.detail);
            addChildComponent(tile.note);
            addChildComponent(tile.drag);
            addChildComponent(tile.show);
            addChildComponent(tile.copy);
        }
        styleLabel(folder, 12.5f, ui::palette::dim);
        addAndMakeVisible(folder);
        styleLabel(partials, 12.5f, ui::palette::warning);
        partials.setJustificationType(juce::Justification::centredRight);
        addAndMakeVisible(partials);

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
    }

    bool PrintPanel::isPrintable(const juce::File& file)
    {
        return file.hasFileExtension("wav;wave;aif;aiff;aifc;flac;mp3");
    }

    // ---- refreshing ----

    void PrintPanel::refresh(const view::View& v, const view::Inputs& in)
    {
        role.setSelected(v.exportRole == ExportRole::Effect ? 1 : 0);
        project.setText(fromStd(v.project));
        speeds.setText(fromStd(v.printSpeeds));
        setLabel(total, fromStd(v.printTotal));
        if (!formatRead)
            refreshFormat();

        const std::uint64_t change = processor.printService().changeCount();
        if (change != lastChange)
        {
            lastChange = change;
            refreshService(in);
        }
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
            setLabel(message, {});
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

    void PrintPanel::refreshService(const view::Inputs& in)
    {
        auto& service = processor.printService();
        const PrintService::SourceInfo info = service.source();
        switch (info.state)
        {
        case PrintService::SourceInfo::State::None:
            setLabel(source, "no file loaded");
            source.setColour(juce::Label::textColourId, ui::palette::faint);
            break;
        case PrintService::SourceInfo::State::Loading:
            setLabel(source, "loading " + info.file.getFileName() + " ...");
            source.setColour(juce::Label::textColourId, ui::palette::dim);
            break;
        case PrintService::SourceInfo::State::Ready:
            setLabel(source, info.file.getFileName() + "   " + fromStd(view::lengthText(info.seconds())) + "   "
                                 + rateText(info.sampleRate) + " " + channelsText(info.channels) + "   true peak "
                                 + fromStd(view::dbfsText(info.truePeak)));
            source.setColour(juce::Label::textColourId, ui::palette::text);
            break;
        case PrintService::SourceInfo::State::Failed:
            setLabel(source, info.file.getFileName() + ": " + info.message);
            source.setColour(juce::Label::textColourId, ui::palette::warning);
            break;
        }

        const bool busy = service.busy();
        printButton.setEnabled(info.state == PrintService::SourceInfo::State::Ready && !busy);
        cancelButton.setVisible(busy);
        const double sourceBpm = view::sourceBpm(in);

        const auto results = service.results();
        const auto progress = service.progress();
        if (busy && progress.job >= 0 && progress.total > 0)
        {
            const int percent = static_cast<int>(100 * progress.done / std::max<std::int64_t>(1, progress.total));
            setMessage(juce::String(progress.dryRun ? "measuring the peak for 24-bit: " : "printing: ") + juce::String(percent) + " %  ("
                           + juce::String(progress.job + 1) + " of " + juce::String(static_cast<int>(results.size())) + ")",
                       Tone::Accent);
            messageUntil = 0;
        }
        else if (busy)
        {
            setMessage("loading ...", Tone::Dim);
            messageUntil = 0;
        }

        // One tile per job of the last PRINT, the first three.
        int done = 0;
        juce::String lastNote;
        for (std::size_t i = 0; i < tiles.size(); ++i)
        {
            Tile& tile = tiles[i];
            const bool shown = i < results.size();
            for (juce::Component* c : {static_cast<juce::Component*>(&tile.name), static_cast<juce::Component*>(&tile.detail)})
                c->setVisible(shown);
            if (!shown)
            {
                tile.drag.setFile({});
                tile.show.setVisible(false);
                tile.copy.setVisible(false);
                tile.file = juce::File();
                continue;
            }
            const auto& r = results[i];
            juce::String name;
            juce::String detail;
            juce::Colour colour = ui::palette::text;
            switch (r.status)
            {
            case PrintService::PrintResult::Status::Queued:
                name = speedText(r.cents, sourceBpm);
                detail = "queued";
                colour = ui::palette::dim;
                break;
            case PrintService::PrintResult::Status::Running:
                name = speedText(r.cents, sourceBpm);
                detail = "printing ...";
                colour = ui::palette::accent;
                break;
            case PrintService::PrintResult::Status::Done:
            {
                ++done;
                name = r.file.getFileName();
                // 6.8.5: the print's peak beside the source's own true peak, so overs already in the master show as such.
                const juce::String sourcePeak = fromStd(view::dbfsText(r.sourceTruePeak)).upToFirstOccurrenceOf(" dBFS", false, false);
                detail = fromStd(view::lengthText(r.sampleRate > 0 ? static_cast<double>(r.frames) / r.sampleRate : -1.0)) + "   peak "
                         + fromStd(view::dbfsText(r.peak)) + " (source " + sourcePeak + ")";
                break;
            }
            case PrintService::PrintResult::Status::Refused:
                name = speedText(r.cents, sourceBpm);
                detail = r.message;
                colour = ui::palette::warning;
                break;
            case PrintService::PrintResult::Status::Failed:
                name = speedText(r.cents, sourceBpm);
                detail = "failed: " + r.message;
                colour = ui::palette::warning;
                break;
            case PrintService::PrintResult::Status::Cancelled:
                name = speedText(r.cents, sourceBpm);
                detail = "cancelled";
                colour = ui::palette::dim;
                break;
            }
            if (r.note.isNotEmpty())
                lastNote = r.note;
            setLabel(tile.name, name);
            tile.name.setColour(juce::Label::textColourId, colour);
            tile.name.setTooltip(r.file != juce::File() ? r.file.getFullPathName() : juce::String());
            setLabel(tile.detail, detail);
            tile.detail.setTooltip(r.note);
            const bool done1 = r.status == PrintService::PrintResult::Status::Done && r.file.existsAsFile();
            tile.file = done1 ? r.file : juce::File();
            tile.drag.setFile(tile.file);
            tile.show.setVisible(done1);
            tile.copy.setVisible(done1);
        }
        tiles[0].note.setVisible(lastNote.isNotEmpty());
        setLabel(tiles[0].note, lastNote);
        if (!busy && !results.empty() && messageUntil == 0)
            setMessage(done > 0 ? juce::String(done) + (done == 1 ? " print" : " prints") + " written" : juce::String(), Tone::Dim);

        if (done != lastDoneCount)
        {
            lastDoneCount = done;
            nextFolderScan = 0;  // the folder changed
        }
        resized();
    }

    void PrintPanel::refreshFolder(const juce::File& folderNow)
    {
        nextFolderScan = juce::Time::getMillisecondCounter() + 5000;
        scannedFolder = folderNow;
        const std::uint64_t bytes = folderNow.isDirectory() ? PrintService::folderBytes(folderNow) : 0;
        setLabel(folder, "folder " + folderNow.getFullPathName() + "   " + fromStd(view::bytesText(bytes)));
        folder.setTooltip(folderNow.getFullPathName());

        const auto incomplete = PrintService::partialPrints(folderNow);
        juce::String text;
        if (!incomplete.empty())
        {
            const auto& first = incomplete.front();
            text = "incomplete: " + fromStd(print::utf8FromPath(first.path.filename())) + " " + fromStd(view::lengthText(first.seconds()));
            if (incomplete.size() > 1)
                text += " and " + juce::String(static_cast<int>(incomplete.size() - 1)) + " more";
        }
        setLabel(partials, text);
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
        auto& service = processor.printService();
        const PrintService::StartResult start = service.print(processor.makePrintRequest());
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
        // 6.8.5: asked once, with the overs rule for 24-bit; the answer lives in the settings file.
        juce::Component::SafePointer<PrintPanel> safe(this);
        question.ask("PRINT", PrintService::kFormatQuestion,
                     {PrintService::kFormatInt24Answer, PrintService::kFormatFloatAnswer}, [safe, thenPrint](int answer) {
                         if (safe == nullptr || answer < 0)
                             return;
                         if (answer == 1)
                         {
                             safe->chooseFormat({print::SampleFormat::Float32, print::OversRule::Float}, thenPrint);
                             return;
                         }
                         safe->question.ask("PRINT: 24-bit", PrintService::kOversQuestion,
                                            {PrintService::kOversTrimAnswer, PrintService::kOversFloatAnswer},
                                            [safe, thenPrint](int overs) {
                                                if (safe == nullptr || overs < 0)
                                                    return;
                                                safe->chooseFormat({print::SampleFormat::Int24,
                                                                    overs == 0 ? print::OversRule::Trim : print::OversRule::Float},
                                                                   thenPrint);
                                            });
                     });
    }

    void PrintPanel::chooseFormat(PrintService::FormatChoice choice, bool thenPrint)
    {
        if (!processor.printService().setFormatChoice(choice))
        {
            setMessage("the answer could not be saved: " + processor.printService().settings().lastError(), Tone::Warning);
            messageUntil = juce::Time::getMillisecondCounter() + 8000;
            return;
        }
        refreshFormat();
        if (thenPrint)
            startPrint();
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

    juce::Rectangle<int> PrintPanel::dropArea() const
    {
        return {10, 34, getWidth() - 20, 36};
    }

    void PrintPanel::paint(juce::Graphics& g)
    {
        const auto area = getLocalBounds().toFloat();
        g.setColour(ui::palette::panel);
        g.fillRoundedRectangle(area, 6.0f);
        g.setColour(ui::palette::panelEdge);
        g.drawRoundedRectangle(area.reduced(0.5f), 6.0f, 1.0f);

        const auto drop = dropArea().toFloat();
        g.setColour(dropHighlight ? ui::palette::accent.withAlpha(0.18f) : ui::palette::background.withAlpha(0.6f));
        g.fillRoundedRectangle(drop, 4.0f);
        const float dashes[] = {5.0f, 4.0f};
        g.setColour(dropHighlight ? ui::palette::accent : ui::palette::fieldEdge);
        juce::Path outline;
        outline.addRoundedRectangle(drop.reduced(0.5f), 4.0f);
        juce::Path dashed;
        juce::PathStrokeType(1.0f).createDashedStroke(dashed, outline, dashes, 2);
        g.fillPath(dashed);
    }

    void PrintPanel::resized()
    {
        auto area = getLocalBounds().reduced(10, 6);

        auto row = area.removeFromTop(24);
        title.setBounds(row.removeFromLeft(52));
        roleCaption.setBounds(row.removeFromLeft(74));
        role.setBounds(row.removeFromLeft(156));
        row.removeFromLeft(18);
        projectCaption.setBounds(row.removeFromLeft(52));
        project.setBounds(row.removeFromLeft(170));
        row.removeFromLeft(18);
        formatCaption.setBounds(row.removeFromLeft(66));
        format.setBounds(row.removeFromLeft(std::min(row.getWidth(), 330)));

        area.removeFromTop(4);
        auto drop = dropArea().reduced(10, 4);
        area.removeFromTop(dropArea().getHeight());
        dropText.setBounds(drop.removeFromLeft(250));
        browseButton.setBounds(drop.removeFromLeft(76).reduced(0, 2));
        drop.removeFromLeft(18);
        source.setBounds(drop);

        area.removeFromTop(6);
        row = area.removeFromTop(28);
        printAt.setBounds(row.removeFromLeft(60));
        total.setBounds(row.removeFromLeft(200));
        andCaption.setBounds(row.removeFromLeft(30));
        speeds.setBounds(row.removeFromLeft(176));
        row.removeFromLeft(10);
        printButton.setBounds(row.removeFromLeft(90).reduced(0, 1));
        row.removeFromLeft(6);
        cancelButton.setBounds(row.removeFromLeft(70).reduced(0, 2));
        row.removeFromLeft(10);
        message.setBounds(row);

        area.removeFromTop(6);
        for (auto& tile : tiles)
        {
            row = area.removeFromTop(24);
            tile.copy.setBounds(row.removeFromRight(78).reduced(0, 1));
            row.removeFromRight(4);
            tile.show.setBounds(row.removeFromRight(54).reduced(0, 1));
            row.removeFromRight(4);
            tile.drag.setBounds(row.removeFromRight(80).reduced(0, 1));
            row.removeFromRight(10);
            tile.detail.setBounds(row.removeFromRight(300));
            tile.name.setBounds(row);
        }
        tiles[0].note.setBounds(area.removeFromTop(18));
        tiles[1].note.setBounds({});
        tiles[2].note.setBounds({});
        row = area.removeFromTop(20);
        partials.setBounds(row.removeFromRight(360));
        folder.setBounds(row);
    }
}
