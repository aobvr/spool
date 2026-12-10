#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace spool::probe::win32
{
    // Facts about the process and its threads and windows, read for the probe's log (DESIGN 13.2,
    // Appendix B M1 and M28). Nothing here sends a window message or waits on another thread, so
    // the writer thread can call it while the host's main thread is busy or blocked.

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
        bool visible = false;
    };

    // The visible, titled top-level windows of this process, in z-order, at most maxCount.
    std::vector<WindowInfo> topLevelWindows (std::size_t maxCount);

    // The local time and UTC time now, as ISO 8601 text with milliseconds.
    std::string localTimeText();
    std::string utcTimeText();

    // UTF-16 to UTF-8.
    std::string toUtf8 (const std::wstring& text);
}
