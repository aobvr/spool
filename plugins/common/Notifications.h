#pragma once

#include <juce_core/juce_core.h>

namespace spool::common
{
    // What the plugins tell the user outside the strip's own numbers (DESIGN 6.8.4, 8.8).
    //
    // MS1 has two parts of it:
    //   - the session-wide "a render notification has been seen" flag of 6.8.4. FL tells a plugin that it is
    //     exporting only through the wrapper option "Notify about rendering mode". Until any Spool Deck in this
    //     process has seen that offline flag, TAPE with a speed shows the standing export warning; the first
    //     notified render clears it for the rest of the session. The flag lives in the module, so "the session" is
    //     the time the module stays loaded (FL unloads a module when its last instance goes; the warning then shows
    //     again until the next notified render, which errs on the side of saying it);
    //   - the texts of the standing line and the sticky notes that belong to exports, so the Deck's window (T1.10)
    //     and its tests use the same words.
    //
    // The Windows notifications of 8.8 (RENDER INCOMPLETE, PRINT INCOMPLETE, MISSING and FAILED Hosts, shown with
    // Shell_NotifyIcon from a hidden message-only window the module owns) are MS3's. show() is their stub: it logs.
    namespace notifications
    {
        // Any thread, the audio thread included (an atomic).
        void markRenderNotificationSeen() noexcept;
        [[nodiscard]] bool renderNotificationSeen() noexcept;

        // MS3: a Windows notification. MS1: the text is logged. Not for the audio thread.
        void show(const juce::String& title, const juce::String& text);

        // 6.8.4: the standing line in TAPE with a speed, until a notified render. "Notify about rendering mode" is on
        // by default for a new VST3 in FL 26.2 (measure M7), so the line asks to check that it is still ticked.
        inline constexpr const char* kStandingExportWarning =
            "FL has not yet told Spool when it exports. Switch to THRU before exporting, or check that Notify about "
            "rendering mode is still ticked in the wrapper (FL's default).";

        // 6.8.4: while TAPE has a speed (the window fills in the BPM).
        inline constexpr const char* kExportLineFormat = "Export: FL's file is the %s BPM original. Spool writes the %s BPM print if armed.";

        // 6.8.4: the speed moved during playback without a gesture in the window, MASTER role.
        inline constexpr const char* kAutomatedSpeedLine =
            "Automated speed is heard live but is not rendered into FL's file in MASTER role. For moves that should "
            "be in the song use Stop, Dip and Bend, or switch to EFFECT role.";

        // 6.8.4 and 8.8, sticky after the render they describe.
        inline constexpr const char* kSpeedNotRenderedNote = "Speed automation was not rendered (MASTER role)";
        inline constexpr const char* kLateRenderDetectionNote =
            "This export was recognised only from its speed, 2 s in: up to 2 s of TAPE output may be at the start of "
            "FL's file. Tick Notify about rendering mode in the wrapper.";
    }
}
