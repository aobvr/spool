#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include <array>
#include <memory>

namespace spool::probe
{
    class Processor;

    // The probe's window: the five test controls, what the probe sees now, where it logs, a drop
    // zone that logs whatever FL or Explorer drops on it, and a tile that drags a test WAV out to
    // FL's Playlist (M16). Every drop and drag is logged.
    class Editor final : public juce::AudioProcessorEditor,
                         public juce::FileDragAndDropTarget,
                         public juce::TextDragAndDropTarget,
                         private juce::Timer
    {
    public:
        explicit Editor (Processor& processor);
        ~Editor() override;

        void paint (juce::Graphics& g) override;
        void resized() override;

        bool isInterestedInFileDrag (const juce::StringArray& files) override;
        void fileDragEnter (const juce::StringArray& files, int x, int y) override;
        void fileDragExit (const juce::StringArray& files) override;
        void filesDropped (const juce::StringArray& files, int x, int y) override;

        bool isInterestedInTextDrag (const juce::String& text) override;
        void textDragEnter (const juce::String& text, int x, int y) override;
        void textDragExit (const juce::String& text) override;
        void textDropped (const juce::String& text, int x, int y) override;

    private:
        class DragTile;

        void timerCallback() override;
        void logDrop (const char* type, const juce::StringArray& items, int x, int y);

        Processor& probe;

        struct Row
        {
            juce::Label label;
            juce::ComboBox box;
            std::unique_ptr<juce::ComboBoxParameterAttachment> attachment;
        };

        std::array<Row, 5> rows;
        juce::Label title, status, logPath, dropText;
        juce::TextButton openFolder { "Open log folder" };
        std::unique_ptr<DragTile> dragTile;
        juce::Rectangle<int> dropZone;
        bool dragHovering = false;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Editor)
    };
}
