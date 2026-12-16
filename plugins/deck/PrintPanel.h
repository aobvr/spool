#pragma once

#include "DeckViewModel.h"
#include "PrintService.h"

#include "common/StripControls.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace spool::deck
{
    class Processor;

    // A finished print as a tile that can be dragged out of the window, to FL's Playlist for example (6.8.5,
    // measure M16). The drag is the operating system's file drag; Show and Copy path are the fallbacks.
    class DragTile final : public juce::Component,
                           public juce::SettableTooltipClient
    {
    public:
        DragTile();

        void setFile(const juce::File& file);
        [[nodiscard]] const juce::File& file() const noexcept { return target; }

        void paint(juce::Graphics& g) override;
        void mouseDown(const juce::MouseEvent& e) override;
        void mouseDrag(const juce::MouseEvent& e) override;

    private:
        juce::File target;
        bool dragStarted = false;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(DragTile)
    };

    // The window on the Print tab's list of tiles. A notch of the mouse wheel moves the list by one tile, so the
    // tiles in the window stay whole; a touchpad's fine scrolling and the scroll bar move it freely.
    class TilesWindow final : public juce::Viewport
    {
    public:
        TilesWindow() = default;

        // A tile and the gap under it, in px: what one notch moves. 0: as any viewport.
        void setPitch(int pixels) noexcept { pitch = pixels; }

        void mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) override;

    private:
        int pitch = 0;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(TilesWindow)
    };

    // A print in the Print tab's list (docs/design/deck-layout.md): a wash panel with the print's name, its length
    // and peak under it, and a row with the drag tile, Show and Copy path, and after them a note (the rule applied to
    // the print, or what the export's print has to say) on one line or two. The three buttons are there while the
    // print is a file on disk. A name wider than the tile is cut in its middle, and its tooltip is then the whole
    // name; so is a file's name in the line under it, where the length and the peak after the name stay whole. Every
    // tile is as tall as the others, so the list keeps still while a print runs.
    class PrintTile final : public juce::Component
    {
    public:
        static constexpr int kHeight = 74;

        struct Content
        {
            juce::String name;          // the file's name, or what the job is ("110.000 BPM (-417.51 c)")
            juce::Colour nameColour;
            juce::String namePath;      // the name's tooltip while the name shows whole: the file's path, or nothing
            juce::String detail;
            juce::String detailName;    // a file's name that `detail` starts with (the export's print left incomplete:
                                        // "name (1:05.600, peak -3.2 dBFS)"): what is cut when the line is too long
            juce::Colour detailColour;
            juce::String note;
            juce::String noteTooltip;
            juce::File file;            // the print on disk; none: nothing to drag, show or copy

            bool operator==(const Content& other) const
            {
                return name == other.name && nameColour == other.nameColour && namePath == other.namePath && detail == other.detail
                       && detailName == other.detailName && detailColour == other.detailColour && note == other.note
                       && noteTooltip == other.noteTooltip && file == other.file;
            }
        };

        PrintTile();

        void setContent(const Content& content);
        [[nodiscard]] const Content& content() const noexcept { return shown; }

        void paint(juce::Graphics& g) override;
        void resized() override;

    private:
        void layout();

        Content shown;
        juce::Label name;
        juce::Label detail;
        juce::Label note;
        DragTile drag;
        juce::TextButton show{"Show"};
        juce::TextButton copy{"Copy path"};

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PrintTile)
    };

    // The Print tab of the Deck's window (DESIGN 6.8.2 to 6.8.5, 8.7, 9.2 to 9.7; docs/design/deck-layout.md; PLAN
    // T1.10, T3.07), from the top:
    //   - PRINT ON EXPORT with its target, armed silver (6.8.3 step 1; the format is asked first if it never was),
    //     what an export will write beside it, and the project name at the right;
    //   - the drop zone with Browse and PRINT: a WAV, AIFF, FLAC or MP3 is loaded into the panel, and the zone then
    //     shows the file's line: its name, length, rate and true peak;
    //   - with a file: its detected key with LOCK and which key names the prints, and its tempo suggestions (T3.06),
    //     each line taking room only while it says something;
    //   - "PRINT at" the strip's total, and the further speeds ("140 and 110"), Cancel and the progress while a
    //     print runs;
    //   - the tiles, in a list that scrolls: the last export's print first (its state and file, PRINT INCOMPLETE in
    //     the warning colour, its notes), then one tile per print of the last PRINT, the newest first, with its
    //     length, its peak beside the source's true peak and the rule applied to it. A tile shows whole or not at
    //     all: the list's window is as high as the tiles that fit its room, and is not there when not one fits;
    //   - the pre-fader line, always (the export print is taken before the Master's fader, EQ and pan);
    //   - the folder with its size, and prints left incomplete by a crash (6.8.1).
    // The last two lines stay in view: while the window's footer covers the panel's bottom (setShownHeight) the list
    // of tiles gives up the room.
    // The export role (MASTER, EFFECT) and the print format ("prints for", asked once) are the panel's controls too,
    // but not its children: the window places them on its Settings tab (roleControl, formatControl).
    //
    // Message thread only. The Print service does the work on its own thread; the panel polls it from the window's
    // timer (refresh). The file chooser is owned here and cancelled with the panel; its callback holds a SafePointer.
    class PrintPanel final : public juce::Component,
                             public juce::FileDragAndDropTarget
    {
    public:
        // The least height at which every row fits and the list of tiles keeps its least room. The window gives the
        // panel its whole tab.
        static constexpr int kMinHeight = 240;

        // How much of the panel's height shows, from its top: the window's footer covers the rest while it has more to
        // say than its status row. The rows are laid out in that much, so the pre-fader line and the folder end over
        // the footer and the list of tiles has as much less room; the panel's own bounds stay. The list's room is not
        // made smaller than kLeastTiles (no tile fits it then, and the list is not there): a footer too tall for that
        // covers the last lines. Negative (the default): the whole panel shows.
        static constexpr int kLeastTiles = 40;
        void setShownHeight(int height);

        // What the panel shows of the Print service: the loaded file, the jobs of the last PRINT, and its progress.
        struct ServiceState
        {
            PrintService::SourceInfo source;
            std::vector<PrintService::PrintResult> results;
            PrintService::Progress progress;
            bool busy = false;
        };

        PrintPanel(Processor& processor, common::ui::QuestionBox& question);
        ~PrintPanel() override;

        // From the window's timer: the Deck's view, and the service's state when it changed.
        void refresh(const view::View& v, const view::Inputs& in);

        // The drop zone and Browse (6.8.2): the file is decoded on the print thread and loaded into the panel.
        void loadFile(const juce::File& file);
        void browse();
        // PRINT: asks the format first if it has never been answered (6.8.5).
        void startPrint();
        // "prints for: ...": asks the format question again; `then` runs once it is answered (PRINT, or arming).
        void askFormat(bool thenPrint);
        void askFormat(std::function<void()> then);
        // PRINT ON EXPORT (6.8.3 step 1): arms or disarms the export print; arming asks the format first if it was never
        // answered (T3.05: an export never asks during a render).
        void pressArm();

        // juce::FileDragAndDropTarget
        bool isInterestedInFileDrag(const juce::StringArray& files) override;
        void fileDragEnter(const juce::StringArray& files, int x, int y) override;
        void fileDragExit(const juce::StringArray& files) override;
        void filesDropped(const juce::StringArray& files, int x, int y) override;

        void paint(juce::Graphics& g) override;
        void resized() override;

        // The export role and the print format: the panel's controls, added and placed by the window on Settings.
        [[nodiscard]] common::ui::ChoiceButtons& roleControl() noexcept { return role; }
        [[nodiscard]] juce::TextButton& formatControl() noexcept { return format; }
        // The list of tiles: the export's print first, then the prints, the newest first.
        [[nodiscard]] juce::Viewport& tilesView() noexcept { return tilesViewport; }
        [[nodiscard]] int tileCount() const noexcept { return tilesShown; }
        // The dashed zone a file is dropped on, in the panel.
        [[nodiscard]] juce::Rectangle<int> dropZone() const;

        // For the window's tests and snapshots.
        [[nodiscard]] juce::String messageText() const { return message.getText(); }
        [[nodiscard]] juce::String formatText() const { return format.getButtonText(); }
        [[nodiscard]] juce::TextButton& armButton() noexcept { return arm; }
        [[nodiscard]] juce::TextButton& lockButton() noexcept { return lock; }
        [[nodiscard]] juce::String keyText() const { return keyLine.getText(); }
        // Every line of the export's tile, whole, one per line.
        [[nodiscard]] juce::String exportTileText() const;
        [[nodiscard]] juce::String preFaderText() const { return preFader.getText(); }
        void setFolderForDisplay(const juce::File& folder);
        // Shows this in place of what the Print service has, until the service next changes (as Editor::showInputs
        // shows a state without reading the processor).
        void showService(const ServiceState& state);

        // The audio files the panel takes.
        [[nodiscard]] static bool isPrintable(const juce::File& file);

        std::function<void(const view::Edit&)> onEdit;  // role, project and speeds go through the view-model

    private:
        void applyService();
        void refreshFolder(const juce::File& folderNow);
        void refreshFormat();
        void setMessage(const juce::String& text, common::strip::Tone tone);
        void chooseFormat(PrintService::FormatChoice choice, const std::function<void()>& then);
        void updateTiles();
        void layoutRows();
        void layoutTiles();
        // Whether the Print service has a file: loading, loaded, or failed to load.
        [[nodiscard]] bool fileLoaded() const noexcept;

        Processor& processor;
        common::ui::QuestionBox& question;

        // On Settings (not children of the panel).
        common::ui::ChoiceButtons role{{"MASTER", "EFFECT"}, 12.5f};
        juce::TextButton format;

        // The arm row.
        juce::TextButton arm;
        juce::Label sentence;
        common::ui::Caption projectCaption{"Project", 10.5f, true};
        common::ui::ValueField project;
        int projectFitted = -1;     // the width the project's name asked for at the last refresh
        bool projectTyped = false;  // the name is being typed: its field is at its widest

        // The drop zone.
        juce::Label dropText;
        juce::TextButton browseButton{"Browse"};
        juce::Label source;
        juce::TextButton printButton{"PRINT"};

        // The file's analysis (T3.06): its key with LOCK, which key names the prints, the tempo suggestions.
        juce::Label keyLine;
        juce::TextButton lock{"LOCK"};
        bool lockWanted = false;  // a key was detected: LOCK shows while the file's lines do
        juce::Label keyNote;
        juce::Label tempos;
        bool analysing = false;   // the file's analysis runs: the tempos' line keeps its room for what is to come

        // "PRINT at".
        common::ui::Caption printAt{"PRINT at", 10.5f, true};
        juce::Label total;
        common::ui::Caption andCaption{"and"};
        common::ui::ValueField speeds;
        juce::TextButton cancelButton{"Cancel"};
        juce::Label message;

        // The tiles: a list in a window that scrolls. The tiles are made as the list grows and kept.
        TilesWindow tilesViewport;
        juce::Component tileList;
        juce::OwnedArray<PrintTile> tiles;
        int tilesShown = 0;
        int tilesTop = 0;                     // where the list starts, and the room it has down to the last lines
        int tilesRoom = 0;
        int shownHeight = -1;                 // setShownHeight
        std::vector<view::Line> exportLines;  // the export's tile, as the view-model made it
        juce::File exportFile;                // the export's print, if it has a file
        bool exportWritten = false;           // the export is over and left its print: a file to drag, show and copy
        // What the list was made of, to tell another list (which shows from its top) from the same one changing: the
        // jobs' speeds, the export's tile and its file, and whether a print was running.
        std::vector<double> listedJobs;
        bool listedExport = false;
        juce::File listedExportFile;
        bool listedBusy = false;

        // The last two lines.
        juce::Label preFader;
        juce::Label folder;
        juce::Label partials;
        bool armed = false;

        std::unique_ptr<juce::FileChooser> chooser;
        ServiceState service;                // what is shown of the Print service
        std::uint64_t lastChange = ~std::uint64_t{0};
        double shownSourceBpm = -1.0;        // the tempo the jobs' names were made with
        juce::String sourceLead;             // the loaded file's line: what is before its name, the name, what follows
        juce::String sourceName;
        juce::String sourceRest;
        juce::String sourcePath;
        juce::String folderPath;             // the folder's line: the path, then its size
        juce::String folderSize;
        std::optional<PrintService::FormatChoice> knownFormat;
        bool formatRead = false;
        juce::File shownFolder;
        juce::File currentFolder;
        juce::File scannedFolder;
        juce::String lastFolderKey{"-"};
        juce::uint32 nextFolderCheck = 0;
        juce::uint32 nextFolderScan = 0;
        int lastDoneCount = -1;
        bool dropHighlight = false;
        juce::uint32 messageUntil = 0;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PrintPanel)
    };
}
