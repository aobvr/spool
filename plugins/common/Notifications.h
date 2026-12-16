#pragma once

#include <juce_core/juce_core.h>

namespace spool::common
{
    // What the plugins tell the user outside the strip's own numbers (DESIGN 6.8.4, 8.8).
    //
    //   - the session-wide "a render notification has been seen" flag of 6.8.4. FL tells a plugin that it is
    //     exporting only through the wrapper option "Notify about rendering mode". Until any Spool Deck in this
    //     process has seen that offline flag, TAPE with a speed shows the standing export warning; the first
    //     notified render clears it for the rest of the session. The flag lives in the module, so "the session" is
    //     the time the module stays loaded (FL unloads a module when its last instance goes; the warning then shows
    //     again until the next notified render, which errs on the side of saying it);
    //   - the texts of the standing line and the sticky notes that belong to exports, so the Deck's window and its
    //     tests use the same words;
    //   - the Windows notifications of 8.8 (T3.07). In FL a plugin's window is usually closed, so PRINT INCOMPLETE also
    //     raises a notification: Shell_NotifyIcon from a hidden message-only window the module owns. The icon is added
    //     for the notification and removed once it has been shown: when Windows says the balloon timed out, was
    //     clicked or was hidden, and after kRemoveAfterMs at the latest. Nothing is modal, no focus is taken and no
    //     sound is played. (RENDER INCOMPLETE and the Hosts' MISSING and FAILED are the Host's, parked with MS2.)
    namespace notifications
    {
        // Any thread, the audio thread included (an atomic).
        void markRenderNotificationSeen() noexcept;
        [[nodiscard]] bool renderNotificationSeen() noexcept;

        // A Windows notification, and a line in the log. Message thread only (the window and its icon belong to it);
        // from another thread the text is only logged.
        void show(const juce::String& title, const juce::String& text);

        // The notification's icon is removed after this at the latest, if Windows never says it was shown.
        inline constexpr int kRemoveAfterMs = 20000;

        // Where show() goes. Shell (a Windows notification) in a host. Log (the log only) in Spool's own test programs
        // and validators, whose runs must never put a notification on the desktop of a user making music: executables
        // named spool_*, FLFakeHost (OsxFLFakeHost on macOS), validator and pluginval. The environment variable
        // SPOOL_NOTIFICATIONS ("log" or "shell") overrides both. On macOS Shell is a log line too for now (show()).
        enum class Route
        {
            Shell,
            Log,
        };
        [[nodiscard]] Route route();
        // The rule itself, for the tests: the executable's file name and the variable's value.
        [[nodiscard]] Route routeFor(const juce::String& executableName, const juce::String& setting);

       #if SPOOL_TEST_FEATURES
        // ---- development builds, for the tests: nothing reaches the taskbar ----

        // Replaces Shell_NotifyIconW (message, NOTIFYICONDATAW*) for show() and the icon's removal, whatever route()
        // says; nullptr goes back to the real call.
        using ShellCall = int (*)(unsigned long message, void* data);
        void setShellForTest(ShellCall call);
        // The removal's time limit (kRemoveAfterMs unless set).
        void setRemoveAfterForTest(int milliseconds);
        // The hidden window (an HWND), or nullptr before the first notification and after JUCE's shutdown.
        [[nodiscard]] void* windowForTest();
        // Icons added and not yet removed.
        [[nodiscard]] int iconsShownForTest();
        // The callback message the shell sends the window (uCallbackMessage).
        [[nodiscard]] unsigned int callbackMessageForTest();
       #endif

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
