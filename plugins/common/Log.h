#pragma once

#include <juce_core/juce_core.h>

namespace spool::common
{
    // The plugins' log (DESIGN 11.3: %LOCALAPPDATA%\Spool\logs, five files of 1 MB, written off the audio thread).
    //
    // Every line goes to the debugger output (OutputDebugString, through juce::Logger::outputDebugString), where
    // DebugView and the fake host see it. In builds with SPOOL_FILE_LOGGER=1 (the development identity) the line also
    // goes to a file, and the log is installed as JUCE's logger, so JUCE's assertions (JUCE_LOG_ASSERTIONS) land in
    // the file and still reach the debugger output: the fake host counts them there.
    //
    // Files: <folder>\<plugin>-<yyyymmdd-hhmmss>-p<pid>.log, one per module per process, a new one after 1 MB, and
    // never more than five in the folder (the oldest of this plugin's go first). <folder> is %SPOOL_LOG_DIR% when that
    // is set (tests point it at the build tree), else %LOCALAPPDATA%\Spool\logs. The file is created by the first line
    // written, never before: nothing is written while a plugin is constructed (11.4 rule 8), and the processor logs
    // nothing in its constructor.
    //
    // Threads. write() may be called from any thread but the audio thread; lines from several threads are serialised
    // under a mutex. The audio thread hands its events to the message thread, which logs them (6.11).
    class Log
    {
    public:
        // One line. Adds the time and the thread id; the text should not end in a newline.
        static void write(const juce::String& line);

        // Each plugin instance holds one Use for its lifetime. The first one installs the JUCE logger (file builds);
        // the last one removes it and closes the file, so nothing JUCE owns outlives the instances (JUCE's leak
        // detector runs when the module unloads).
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

        static constexpr std::int64_t kMaxFileBytes = 1024 * 1024;
        static constexpr int kMaxFiles = 5;
        static constexpr const char* kFolderVariable = "SPOOL_LOG_DIR";
    };
}
