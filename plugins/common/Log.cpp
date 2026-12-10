#include "common/Log.h"

#include <algorithm>
#include <memory>
#include <mutex>
#include <process.h>
#include <utility>

#ifndef SPOOL_FILE_LOGGER
 #define SPOOL_FILE_LOGGER 0
#endif

namespace spool::common
{
    namespace
    {
        // The plugin's name as a file-name prefix: "Spool Deck (dev)" gives "spool-deck-dev".
        juce::String pluginSlug()
        {
           #ifdef JucePlugin_Name
            const juce::String name = JucePlugin_Name;
           #else
            const juce::String name = "spool";
           #endif
            juce::String slug;
            bool dash = false;
            const juce::String lower = name.toLowerCase();
            for (auto p = lower.getCharPointer(); !p.isEmpty(); ++p)
            {
                const juce::juce_wchar c = *p;
                if (juce::CharacterFunctions::isLetterOrDigit(c))
                {
                    slug << juce::String::charToString(c);
                    dash = false;
                }
                else if (!dash && slug.isNotEmpty())
                {
                    slug << "-";
                    dash = true;
                }
            }
            return slug.trimCharactersAtEnd("-");
        }

       #if SPOOL_FILE_LOGGER
        // JUCE's logger while file logging is on: JUCE's assertions and DBG lines go through Log::write.
        class JuceLogger final : public juce::Logger
        {
        public:
            void logMessage(const juce::String& message) override { Log::write(message); }
        };
       #endif

        // Everything the log owns, alive while at least one Log::Use exists.
        struct State
        {
            juce::String slug = pluginSlug();
            std::unique_ptr<juce::FileOutputStream> stream;
            juce::File file;
            std::int64_t bytes = 0;
            int filesOpened = 0;
            bool failed = false;           // the folder or a file could not be made: debugger output only
            std::unique_ptr<juce::Logger> logger;
        };

        std::mutex& logMutex()
        {
            static std::mutex mutex;
            return mutex;
        }

        int users = 0;            // guarded by logMutex()
        State* state = nullptr;   // guarded by logMutex(); exists while users > 0

        // A line written while this thread is already inside write() (an assertion raised by the file code itself)
        // goes to the debugger output only, so the mutex is never taken twice.
        thread_local bool insideWrite = false;

       #if SPOOL_FILE_LOGGER
        // Keeps at most kMaxFiles - 1 of this plugin's files, oldest first out, so the new one makes kMaxFiles.
        void pruneFolder(const juce::File& folder, const juce::String& slug)
        {
            auto files = folder.findChildFiles(juce::File::findFiles, false, slug + "-*.log");
            std::sort(files.begin(), files.end(), [](const juce::File& a, const juce::File& b) {
                return a.getLastModificationTime() < b.getLastModificationTime();
            });
            const int excess = files.size() - (Log::kMaxFiles - 1);
            for (int i = 0; i < excess; ++i)
                files.getReference(i).deleteFile(); // a file another process holds open stays; nothing else to do
        }

        bool openFile(State& s)
        {
            const juce::File folder = Log::folder();
            if (!folder.createDirectory().wasOk())
                return false;
            pruneFolder(folder, s.slug);

            const juce::String stem = s.slug + "-" + juce::Time::getCurrentTime().formatted("%Y%m%d-%H%M%S") + "-p"
                                      + juce::String(_getpid());
            juce::File file = folder.getChildFile(stem + (s.filesOpened > 0 ? "-" + juce::String(s.filesOpened) : juce::String()) + ".log");
            for (int n = s.filesOpened + 1; file.exists(); ++n)
                file = folder.getChildFile(stem + "-" + juce::String(n) + ".log");

            auto stream = std::make_unique<juce::FileOutputStream>(file);
            if (!stream->openedOk())
                return false;
            s.stream = std::move(stream);
            s.file = file;
            s.bytes = 0;
            ++s.filesOpened;
            return true;
        }
       #endif

        void appendToFile([[maybe_unused]] const juce::String& line)
        {
           #if SPOOL_FILE_LOGGER
            const std::lock_guard<std::mutex> lock(logMutex());
            if (state == nullptr || state->failed)
                return;
            if (state->stream == nullptr && !openFile(*state))
            {
                state->failed = true;
                return;
            }
            const juce::String text = line + "\n";
            const auto bytes = static_cast<std::int64_t>(text.getNumBytesAsUTF8());
            state->stream->writeText(text, false, false, nullptr);
            state->stream->flush();
            state->bytes += bytes;
            if (state->bytes >= Log::kMaxFileBytes)
                state->stream.reset(); // the next line opens a new file
           #endif
        }
    }

    void Log::write(const juce::String& text)
    {
        const auto now = juce::Time::getCurrentTime();
        const auto thread = static_cast<juce::int64>(reinterpret_cast<juce::pointer_sized_int>(juce::Thread::getCurrentThreadId()));
        const juce::String line = now.formatted("%Y-%m-%d %H:%M:%S.") + juce::String(now.getMilliseconds()).paddedLeft('0', 3)
                                  + " [" + juce::String(thread) + "] " + text;
        juce::Logger::outputDebugString(line);
        if (insideWrite)
            return;
        insideWrite = true;
        appendToFile(line);
        insideWrite = false;
    }

    Log::Use::Use()
    {
        const std::lock_guard<std::mutex> lock(logMutex());
        if (users++ > 0)
            return;
        state = new State();
       #if SPOOL_FILE_LOGGER
        state->logger = std::make_unique<JuceLogger>();
        juce::Logger::setCurrentLogger(state->logger.get());
       #endif
    }

    Log::Use::~Use()
    {
        State* last = nullptr;
        {
            const std::lock_guard<std::mutex> lock(logMutex());
            if (--users > 0)
                return;
            last = std::exchange(state, nullptr);
        }
        if (last != nullptr && last->logger != nullptr && juce::Logger::getCurrentLogger() == last->logger.get())
            juce::Logger::setCurrentLogger(nullptr);
        delete last; // closes the file
    }

    juce::File Log::folder()
    {
        const juce::String override = juce::SystemStats::getEnvironmentVariable(kFolderVariable, {});
        if (juce::File::isAbsolutePath(override))
            return juce::File(override);
        return juce::File::getSpecialLocation(juce::File::windowsLocalAppData).getChildFile("Spool").getChildFile("logs");
    }

    juce::File Log::currentFile()
    {
        const std::lock_guard<std::mutex> lock(logMutex());
        return state != nullptr && state->stream != nullptr ? state->file : juce::File();
    }
}
