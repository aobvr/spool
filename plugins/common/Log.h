#pragma once

#include <juce_core/juce_core.h>

#include <cstdint>
#include <mutex>

namespace spool::common
{
    // The plugins' log (DESIGN 11.3: %LOCALAPPDATA%\Spool\logs, on macOS ~/Library/Logs/Spool; five files of 1 MB,
    // written off the audio thread).
    //
    // Every line goes to the debugger output (OutputDebugString; on macOS stderr, where JUCE's Logger writes too), where
    // DebugView and the fake host see it. In builds
    // with SPOOL_FILE_LOGGER=1 (the development identity) the line also goes to a file, and the log is installed as
    // JUCE's logger, so JUCE's assertions (JUCE_LOG_ASSERTIONS) land in the file and still reach the debugger output:
    // the fake host counts them there.
    //
    // Files: <folder>\<plugin>-<yyyymmdd-hhmmss>-p<pid>.log, one per module per process, a new one after 1 MB, and
    // never more than five in the folder (the oldest of this plugin's go first). <folder> is %SPOOL_LOG_DIR% when that
    // is set (tests point it at the build tree), else %LOCALAPPDATA%\Spool\logs (~/Library/Logs/Spool on macOS). The
    // file is created by the first line
    // written, never before. Nothing is written while a plugin is constructed (11.4 rule 8): the processor logs nothing
    // in its constructor. It does log from its first host call that changes something, not only from prepareToPlay:
    // setStateInformation, updateTrackProperties (its first call, then each change of the name or colour) and the
    // window's setMode, resumeTape and applySettings each log a line, so a host that restores a state at load makes the
    // file before it activates the plugin.
    //
    // Threads (6.11, 7.8). write() may be called from any thread, the audio thread included (JUCE's assertions arrive
    // there through its logger):
    //   - on the message thread, the line goes to the debugger output and to the file, after any lines other threads
    //     queued, under a mutex;
    //   - on any other thread, write() takes no lock, allocates nothing and touches no file. The line, cut to
    //     kQueueLineBytes (on macOS one byte less, so the line and its newline make one atomic write(2) to stderr),
    //     goes to the debugger output (OutputDebugStringA) and into a fixed queue of kQueueLines lines
    //     that drain() empties into the file on the message thread. A full queue drops the line and counts it; the
    //     next drain writes how many were dropped. (OutputDebugString is the system's: it raises an exception that a
    //     debugger or the fake host may catch, and when DebugView listens it takes the system's DBWin mutex.)
    // The processors' 30 Hz timers call drain(), and the last Use drains before it closes the file.
    class Log
    {
    public:
        // One line. Adds the time and the thread id; the text should not end in a newline.
        static void write(const juce::String& line);

        // Writes the lines other threads queued into the file, then a line saying how many were dropped, if any.
        // Any thread but the audio thread (it takes the mutex and writes the file); the processors' timers call it on
        // the message thread. Returns the number of queued lines taken out (written unless there is no file).
        static int drain();

        // Each plugin instance holds one Use for its lifetime. The first one installs the JUCE logger (file builds);
        // the last one drains the queue, removes the logger and closes the file, so nothing JUCE owns outlives the
        // instances (JUCE's leak detector runs when the module unloads).
        class Use
        {
        public:
            Use();
            ~Use();
            Use(const Use&) = delete;
            Use& operator=(const Use&) = delete;
        };

        // The folder the file goes to (whether or not file logging is built in).
        [[nodiscard]] static juce::File folder();

        // The current file, or an empty File before the first line or without file logging.
        [[nodiscard]] static juce::File currentFile();

        // What the queue did since the module was loaded: lines queued by threads other than the message thread,
        // lines a drain took out, and lines dropped because the queue was full. All 0 without file logging.
        struct QueueCounts
        {
            std::uint64_t queued = 0;
            std::uint64_t drained = 0;
            std::uint64_t dropped = 0;
        };
        [[nodiscard]] static QueueCounts queueCounts() noexcept;

       #if SPOOL_TEST_FEATURES
        // Tests only: holds the mutex every file write takes, so a test can show that a write from another thread
        // never waits for it.
        [[nodiscard]] static std::unique_lock<std::mutex> holdLockForTest();

        // Tests only: prunes `folder` of the files named <slug>-*.log as opening a new file does (the newest
        // kMaxFiles - 1 stay), and returns how many file times it read; -1 without file logging.
        static int pruneFolderForTest(const juce::File& folder, const juce::String& slug);
       #endif

        static constexpr std::int64_t kMaxFileBytes = 1024 * 1024;
        static constexpr int kMaxFiles = 5;
        static constexpr const char* kFolderVariable = "SPOOL_LOG_DIR";

        // The queue for lines from threads other than the message thread: kQueueLines lines of at most
        // kQueueLineBytes bytes each, the time and thread id included (about 135 kB, allocated with the module).
        static constexpr int kQueueLines = 256;
        static constexpr int kQueueLineBytes = 512;
    };
}
