#include "Editor.h"

#include "Processor.h"
#include "support/ProbeWriter.h"

#include <string>

namespace spool::probe
{
    namespace
    {
        std::string jsonList (const juce::StringArray& items)
        {
            std::string s = "[";

            for (int i = 0; i < items.size(); ++i)
            {
                if (i > 0)
                    s += ',';

                ProbeWriter::appendJsonString (s, items[i].toStdString());
            }

            s += ']';
            return s;
        }

        juce::String fromPath (const std::filesystem::path& path)
        {
            return juce::String (path.wstring().c_str());
        }
    }

    //==============================================================================================
    // The drag tile: drags the probe's test WAV out of the window, as the Deck's print tile will
    // (DESIGN 6.8.5, M16). The file is written on the first drag, never earlier.

    class Editor::DragTile final : public juce::Component
    {
    public:
        explicit DragTile (Processor& p) : probe (p) {}

        void paint (juce::Graphics& g) override
        {
            g.setColour (juce::Colour (0xff2b3f5c));
            g.fillRoundedRectangle (getLocalBounds().toFloat().reduced (1.0f), 6.0f);
            g.setColour (juce::Colours::white);
            g.drawFittedText ("Drag me to FL's Playlist\n(test WAV, 2 bars at 140 BPM)", getLocalBounds().reduced (6),
                              juce::Justification::centred, 2);
        }

        void mouseDrag (const juce::MouseEvent& e) override
        {
            if (dragging || e.getDistanceFromDragStart() < 6)
                return;

            dragging = true;
            const auto file = fromPath (probe.dragTestFile());

            std::string fields = "\"file\":";
            ProbeWriter::appendJsonString (fields, file.toStdString());

            juce::Component::SafePointer<DragTile> safe (this);
            const auto started = juce::DragAndDropContainer::performExternalDragDropOfFiles (
                juce::StringArray { file }, false, this,
                [safe, fields]
                {
                    if (auto* tile = safe.getComponent())
                    {
                        tile->dragging = false;
                        tile->probe.logText ("dragEnd", fields);
                    }
                });

            probe.logText ("dragStart", fields + ",\"ok\":" + (started ? "1" : "0"));

            if (! started)
                dragging = false;
        }

        void mouseUp (const juce::MouseEvent&) override
        {
            dragging = false;
        }

    private:
        Processor& probe;
        bool dragging = false;
    };

    //==============================================================================================

    Editor::Editor (Processor& p)
        : AudioProcessorEditor (p), probe (p)
    {
        static constexpr const char* names[] = { "Latency", "Tail", "Signal", "Capture", "Tag" };

        for (int i = 0; i < (int) rows.size(); ++i)
        {
            auto& row = rows[(std::size_t) i];
            row.label.setText (names[i], juce::dontSendNotification);
            addAndMakeVisible (row.label);

            auto& parameter = probe.control (i);
            row.box.addItemList (parameter.getAllValueStrings(), 1);
            addAndMakeVisible (row.box);
            row.attachment = std::make_unique<juce::ComboBoxParameterAttachment> (parameter, row.box);
        }

        title.setText (juce::String (JucePlugin_Name) + "   instance " + juce::String (probe.instanceNumber()),
                       juce::dontSendNotification);
        title.setFont (juce::FontOptions (17.0f, juce::Font::bold));
        addAndMakeVisible (title);

        status.setJustificationType (juce::Justification::topLeft);
        status.setFont (juce::FontOptions (13.0f));
        addAndMakeVisible (status);

        logPath.setFont (juce::FontOptions (12.0f));
        logPath.setJustificationType (juce::Justification::topLeft);
        addAndMakeVisible (logPath);

        openFolder.onClick = [this]
        {
            const juce::File folder (fromPath (probe.log().directory()));
            folder.createDirectory();
            folder.startAsProcess();
        };
        addAndMakeVisible (openFolder);

        dropText.setJustificationType (juce::Justification::centred);
        dropText.setText ("Drop a file or text here", juce::dontSendNotification);
        dropText.setInterceptsMouseClicks (false, false);
        addAndMakeVisible (dropText);

        dragTile = std::make_unique<DragTile> (probe);
        addAndMakeVisible (*dragTile);

        setSize (600, 440);
        probe.logText ("editorOpen", {});
        timerCallback();
        startTimerHz (10);
    }

    Editor::~Editor()
    {
        stopTimer();
        probe.logText ("editorClose", {});
    }

    void Editor::paint (juce::Graphics& g)
    {
        g.fillAll (juce::Colour (0xff15181d));

        g.setColour (dragHovering ? juce::Colour (0xff3d7a4a) : juce::Colour (0xff2a2f37));
        g.fillRoundedRectangle (dropZone.toFloat(), 6.0f);
        g.setColour (juce::Colour (0xff8892a0));
        g.drawRoundedRectangle (dropZone.toFloat().reduced (0.5f), 6.0f, 1.0f);
    }

    void Editor::resized()
    {
        auto area = getLocalBounds().reduced (12);

        title.setBounds (area.removeFromTop (26));
        area.removeFromTop (6);

        for (auto& row : rows)
        {
            auto line = area.removeFromTop (26);
            row.label.setBounds (line.removeFromLeft (90));
            row.box.setBounds (line.removeFromLeft (220).reduced (0, 2));
            area.removeFromTop (2);
        }

        area.removeFromTop (8);
        status.setBounds (area.removeFromTop (84));

        auto pathLine = area.removeFromTop (40);
        openFolder.setBounds (pathLine.removeFromRight (130).reduced (0, 6));
        logPath.setBounds (pathLine);

        area.removeFromTop (8);
        auto bottom = area.removeFromTop (std::min (area.getHeight(), 90));
        dropZone = bottom.removeFromLeft (bottom.getWidth() / 2 - 6);
        dropText.setBounds (dropZone.reduced (6));
        bottom.removeFromLeft (12);
        dragTile->setBounds (bottom);
    }

    void Editor::timerCallback()
    {
        const auto& s = probe.status();
        const auto& log = probe.log();

        juce::String text;
        text << (s.playing.load() ? "PLAYING" : "stopped");

        if (s.positionValid.load())
            text << "   ppq " << juce::String (s.ppq.load(), 4);

        text << "   " << juce::String (s.bpm.load(), 3) << " BPM"
             << (s.offline.load() ? "   OFFLINE (render)" : "") << "\n"
             << "last block " << s.lastBlockSize.load() << " smp on thread " << (juce::int64) s.lastThread.load()
             << ", blocks " << (juce::int64) s.blocks.load() << "\n"
             << "latency reported and applied: " << probe.appliedLatencySamples() << " smp"
             << ",  clicks found in the input: " << s.clicksFound.load()
             << (s.capturing.load() ? ",  CAPTURING" : "") << "\n"
             << "log lines " << (juce::int64) log.linesWritten() << ",  events lost " << (juce::int64) log.eventsLost();

        status.setText (text, juce::dontSendNotification);

        const auto path = log.logPath();
        logPath.setText (path.empty() ? "Log: not opened yet (opens at first use)"
                                      : "Log: " + juce::String::fromUTF8 (path.c_str()),
                         juce::dontSendNotification);
    }

    //==============================================================================================
    // Drops (M16): anything FL's Browser or Explorer drops on the window is logged.

    void Editor::logDrop (const char* type, const juce::StringArray& items, int x, int y)
    {
        std::string fields = "\"items\":" + jsonList (items)
                           + ",\"x\":" + std::to_string (x) + ",\"y\":" + std::to_string (y);
        probe.logText (type, fields);
    }

    bool Editor::isInterestedInFileDrag (const juce::StringArray&)
    {
        return true;
    }

    void Editor::fileDragEnter (const juce::StringArray& files, int x, int y)
    {
        dragHovering = true;
        repaint();
        logDrop ("fileDragEnter", files, x, y);
    }

    void Editor::fileDragExit (const juce::StringArray&)
    {
        dragHovering = false;
        repaint();
    }

    void Editor::filesDropped (const juce::StringArray& files, int x, int y)
    {
        dragHovering = false;
        repaint();
        logDrop ("filesDropped", files, x, y);
        dropText.setText ("Dropped: " + files.joinIntoString ("\n"), juce::dontSendNotification);
    }

    bool Editor::isInterestedInTextDrag (const juce::String&)
    {
        return true;
    }

    void Editor::textDragEnter (const juce::String& text, int x, int y)
    {
        dragHovering = true;
        repaint();
        logDrop ("textDragEnter", juce::StringArray { text }, x, y);
    }

    void Editor::textDragExit (const juce::String&)
    {
        dragHovering = false;
        repaint();
    }

    void Editor::textDropped (const juce::String& text, int x, int y)
    {
        dragHovering = false;
        repaint();
        logDrop ("textDropped", juce::StringArray { text }, x, y);
        dropText.setText ("Dropped text: " + text, juce::dontSendNotification);
    }
}
