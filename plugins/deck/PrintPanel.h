#pragma once

#include "DeckViewModel.h"
#include "PrintService.h"

#include "common/StripControls.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>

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

    // The PRINT panel of the Deck's window (DESIGN 6.8.2 to 6.8.5, 8.7, 9.2 to 9.7; PLAN T1.10, T3.07):
    //   - the export role (MASTER, EFFECT); PRINT ON EXPORT with its target, armed silver (6.8.3 step 1; the format is
    //     asked first if it never was); the project name; and the print format ("prints for"), asked once;
    //   - the drop zone and Browse: a WAV, AIFF, FLAC or MP3 is loaded into the panel, which shows its length, rate
    //     and true peak, then its detected key with LOCK, which key names the prints, and its tempo suggestions (T3.06);
    //   - PRINT at the strip's total, and the further speeds ("140 and 110");
    //   - one tile per print with its length, its peak beside the source's true peak, the rule applied to it, a drag
    //     tile, Show and Copy path;
    //   - the last export's print as a tile: its state and file, PRINT INCOMPLETE in the warning colour, its notes;
    //   - the pre-fader line, always (the export print is taken before the Master's fader, EQ and pan);
    //   - the folder with its size, and prints left incomplete by a crash (6.8.1).
    //
    // Message thread only. The Print service does the work on its own thread; the panel polls it from the window's
    // timer (refresh). The file chooser is owned here and cancelled with the panel; its callback holds a SafePointer.
    class PrintPanel final : public juce::Component,
                             public juce::FileDragAndDropTarget
    {
    public:
        // The panel's height in the window: its rows, three tiles, the rule note, the export tile (three lines), the
        // pre-fader line and the folder line.
        static constexpr int kHeight = 320;
        static constexpr int kExportLines = 3;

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

        // For the window's tests.
        [[nodiscard]] juce::String messageText() const { return message.getText(); }
        [[nodiscard]] juce::String formatText() const { return format.getButtonText(); }
        [[nodiscard]] juce::TextButton& armButton() noexcept { return arm; }
        [[nodiscard]] juce::TextButton& lockButton() noexcept { return lock; }
        [[nodiscard]] juce::String keyText() const { return keyLine.getText(); }
        [[nodiscard]] juce::String exportTileText() const;
        [[nodiscard]] juce::String preFaderText() const { return preFader.getText(); }
        void setFolderForDisplay(const juce::File& folder);

        // The audio files the panel takes.
        [[nodiscard]] static bool isPrintable(const juce::File& file);

        std::function<void(const view::Edit&)> onEdit;  // role, project and speeds go through the view-model

    private:
        struct Tile
        {
            juce::Label name;
            juce::Label detail;
            juce::Label note;
            DragTile drag;
            juce::TextButton show{"Show"};
            juce::TextButton copy{"Copy path"};
            juce::File file;
        };

        void refreshService(const view::Inputs& in);
        void refreshFolder(const juce::File& folderNow);
        void refreshFormat();
        void setMessage(const juce::String& text, common::strip::Tone tone);
        void chooseFormat(PrintService::FormatChoice choice, const std::function<void()>& then);
        [[nodiscard]] juce::Rectangle<int> dropArea() const;

        Processor& processor;
        common::ui::QuestionBox& question;

        common::ui::Caption title{"PRINT", 13.0f, true};
        common::ui::Caption roleCaption{"role"};
        common::ui::ChoiceButtons role{{"MASTER", "EFFECT"}};
        common::ui::Caption projectCaption{"project"};
        common::ui::ValueField project;
        common::ui::Caption formatCaption{"prints for"};
        juce::TextButton format;
        juce::TextButton arm;

        juce::Label dropText;
        juce::TextButton browseButton{"Browse"};
        juce::Label source;

        // The file's analysis (T3.06): its key with LOCK, which key names the prints, the tempo suggestions.
        juce::Label keyLine;
        juce::TextButton lock{"LOCK"};
        juce::Label keyNote;
        juce::Label tempos;

        common::ui::Caption printAt{"PRINT at"};
        juce::Label total;
        common::ui::Caption andCaption{"and"};
        common::ui::ValueField speeds;
        juce::TextButton printButton{"PRINT"};
        juce::TextButton cancelButton{"Cancel"};
        juce::Label message;

        std::array<Tile, 3> tiles;
        std::array<juce::Label, kExportLines> exportTile;
        juce::Label preFader;
        juce::Label folder;
        juce::Label partials;
        bool armed = false;

        std::unique_ptr<juce::FileChooser> chooser;
        std::uint64_t lastChange = ~std::uint64_t{0};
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
