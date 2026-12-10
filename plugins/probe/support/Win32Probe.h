#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace spool::probe::win32
{
    // Facts about the process and its threads and windows, read for the probe's log (DESIGN 13.2,
    // Appendix B M1 and M28). Nothing here waits on another thread, so the writer thread can call
    // it while the host's main thread is busy or blocked. Only ownTopLevelWindowTitles() sends a
    // window message, and only to windows of the calling thread.

    std::uint32_t processId() noexcept;

    // The host's executable, as UTF-8.
    std::string executablePath();

    // Where the probe writes: %SPOOL_PROBE_DIR% if set (the tests point it into the build tree),
    // otherwise %LOCALAPPDATA%\Spool\probe (DESIGN 11.3).
    std::filesystem::path probeDirectory();

    struct ThreadInfo
    {
        std::string description;   // GetThreadDescription, empty if the thread has none
        int priority = 0;          // GetThreadPriority
        bool found = false;        // the thread could be opened
    };

    ThreadInfo describeThread (std::uint32_t threadId);

    struct WindowInfo
    {
        std::uint64_t handle = 0;
        std::uint32_t threadId = 0; // the thread that owns the window: a host's main thread owns its main window
        std::string className;
        std::string title;          // read with InternalGetWindowText, which sends no message
                                    // (ownTopLevelWindowTitles() compares it with GetWindowText)
        bool visible = false;
    };

    // The visible, titled top-level windows of this process, in z-order, at most maxCount.
    std::vector<WindowInfo> topLevelWindows (std::size_t maxCount);

    // A window's title read both ways (M28, PLAN T1.13 step 7).
    struct WindowTitles
    {
        std::uint64_t handle = 0;
        std::string className;
        std::string stored;      // InternalGetWindowText: the text Windows keeps; no message sent
        std::string answered;    // GetWindowTextW: sends WM_GETTEXT, which the window procedure may answer itself
    };

    // The visible top-level windows of this process that the CALLING thread owns, at most
    // maxCount, each with its title read both ways; windows with neither title are left out. A
    // plugin reading the host's main window title on its message thread calls GetWindowText;
    // called on that thread (FL's main thread in FL, M1), this shows whether that gives the title
    // the snapshots read. GetWindowTextW on another thread's window would wait for that thread,
    // so other threads' windows are never asked.
    std::vector<WindowTitles> ownTopLevelWindowTitles (std::size_t maxCount);

    // The local time and UTC time now, as ISO 8601 text with milliseconds.
    std::string localTimeText();
    std::string utcTimeText();

    // UTF-16 to UTF-8.
    std::string toUtf8 (const std::wstring& text);
}
