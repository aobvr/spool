#include "common/Log.h"

#include <juce_events/juce_events.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>

#if JUCE_WINDOWS
#include <process.h>

#ifndef WIN32_LEAN_AND_MEAN
 #define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
 #define NOMINMAX
#endif
#include <windows.h>
#else
#include <ctime>
#include <limits.h>
#include <poll.h>
#include <unistd.h>
#endif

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

        bool onMessageThread() noexcept
        {
            // JUCE 9: a static pointer and an atomic thread id, no lock.
            return juce::MessageManager::existsAndIsCurrentThread();
        }

        juce::int64 threadNumber() noexcept
        {
            return static_cast<juce::int64>(reinterpret_cast<juce::pointer_sized_int>(juce::Thread::getCurrentThreadId()));
        }

#if !JUCE_WINDOWS
        // The local time's offset from UTC in seconds, read with localtime_r on threads that may take a lock (Log::Use,
        // the message thread's lines, drain) and used without one by formatLine: localtime_r takes libc's time zone
        // lock, which the audio thread must never wait for. A change of the offset (summer time) is picked up by the
        // next message-thread line or drain, the 30 Hz timers' at the latest.
        std::atomic<long> utcOffsetSeconds{0};

        void refreshUtcOffset() noexcept
        {
            const std::time_t now = std::time(nullptr);
            std::tm local{};
            if (localtime_r(&now, &local) != nullptr)
                utcOffsetSeconds.store(local.tm_gmtoff, std::memory_order_relaxed);
        }

        // What GetLocalTime gives on Windows, from the realtime clock (clock_gettime: no lock, no allocation) and the
        // cached offset, by arithmetic alone (H. Hinnant's days-to-civil).
        struct LocalTime
        {
            std::uint64_t wYear = 0, wMonth = 0, wDay = 0, wHour = 0, wMinute = 0, wSecond = 0, wMilliseconds = 0;
        };

        LocalTime localTimeNow() noexcept
        {
            timespec ts{};
            clock_gettime(CLOCK_REALTIME, &ts);
            const long long local = static_cast<long long>(ts.tv_sec) + utcOffsetSeconds.load(std::memory_order_relaxed);
            long long days = local / 86400;
            long long seconds = local % 86400;
            if (seconds < 0)
            {
                seconds += 86400;
                --days;
            }
            const long long z = days + 719468;
            const long long era = (z >= 0 ? z : z - 146096) / 146097;
            const long long doe = z - era * 146097;
            const long long yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
            const long long doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
            const long long mp = (5 * doy + 2) / 153;
            const long long day = doy - (153 * mp + 2) / 5 + 1;
            const long long month = mp < 10 ? mp + 3 : mp - 9;
            const long long year = yoe + era * 400 + (month <= 2 ? 1 : 0);
            LocalTime t;
            t.wYear = static_cast<std::uint64_t>(year);
            t.wMonth = static_cast<std::uint64_t>(month);
            t.wDay = static_cast<std::uint64_t>(day);
            t.wHour = static_cast<std::uint64_t>(seconds / 3600);
            t.wMinute = static_cast<std::uint64_t>((seconds / 60) % 60);
            t.wSecond = static_cast<std::uint64_t>(seconds % 60);
            t.wMilliseconds = static_cast<std::uint64_t>(ts.tv_nsec / 1000000);
            return t;
        }
#endif

        // "yyyy-mm-dd hh:mm:ss.mmm [thread] " for the message thread's lines.
        juce::String stamp()
        {
            const auto now = juce::Time::getCurrentTime();
            return now.formatted("%Y-%m-%d %H:%M:%S.") + juce::String(now.getMilliseconds()).paddedLeft('0', 3) + " ["
                   + juce::String(threadNumber()) + "] ";
        }

        // The same line for any other thread, into `out` (at most `capacity` bytes, no terminator): a text that does not
        // fit is cut at a character boundary and ends in "...". Returns the length. No allocation and no lock:
        // GetLocalTime reads the system's shared time page, toRawUTF8 is the string's own storage (JUCE keeps UTF-8).
        // Elsewhere localTimeNow() does the same from the realtime clock.
        int formatLine(char* out, int capacity, const juce::String& text) noexcept
        {
           #if JUCE_WINDOWS
            SYSTEMTIME t{};
            GetLocalTime(&t);
           #else
            const LocalTime t = localTimeNow();
           #endif
            int used = 0;
            const auto put = [&](char c) noexcept {
                if (used < capacity)
                    out[used++] = c;
            };
            const auto number = [&](std::uint64_t value, int width) noexcept {
                char digits[20];
                int count = 0;
                do
                {
                    digits[count++] = static_cast<char>('0' + value % 10);
                    value /= 10;
                } while (value != 0 && count < 20);
                for (int i = count; i < width; ++i)
                    put('0');
                while (count > 0)
                    put(digits[--count]);
            };
            number(t.wYear, 4);
            put('-');
            number(t.wMonth, 2);
            put('-');
            number(t.wDay, 2);
            put(' ');
            number(t.wHour, 2);
            put(':');
            number(t.wMinute, 2);
            put(':');
            number(t.wSecond, 2);
            put('.');
            number(t.wMilliseconds, 3);
            put(' ');
            put('[');
            number(static_cast<std::uint64_t>(threadNumber()), 1);
            put(']');
            put(' ');

            const char* utf8 = text.toRawUTF8();
            const auto bytes = static_cast<int>(std::min<std::size_t>(text.getNumBytesAsUTF8(), 0x7fffffff));
            const int room = capacity - used;
            if (bytes <= room)
            {
                std::memcpy(out + used, utf8, static_cast<std::size_t>(bytes));
                return used + bytes;
            }
            int keep = std::max(0, room - 3);
            while (keep > 0 && (static_cast<unsigned char>(utf8[keep]) & 0xC0u) == 0x80u)
                --keep; // never half a character
            std::memcpy(out + used, utf8, static_cast<std::size_t>(keep));
            used += keep;
            put('.');
            put('.');
            put('.');
            return used;
        }

       #if SPOOL_FILE_LOGGER
        // JUCE's logger while file logging is on: JUCE's assertions (JUCE_LOG_ASSERTIONS) go through Log::write. DBG
        // does not: it calls Logger::outputDebugString directly, and NDEBUG builds compile it out.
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

        // A line written while this thread already holds logMutex() for the file (an assertion raised by the file code
        // itself) goes to the debugger output only, so the mutex is never taken twice.
        thread_local bool insideWrite = false;

        struct InsideWrite
        {
            InsideWrite() noexcept { insideWrite = true; }
            ~InsideWrite() { insideWrite = false; }
            InsideWrite(const InsideWrite&) = delete;
            InsideWrite& operator=(const InsideWrite&) = delete;
        };

       #if SPOOL_FILE_LOGGER
        // ---- the queue: lines from threads other than the message thread ----
        //
        // A bounded multi-producer queue with a sequence number per slot (D. Vyukov's): a writer claims a position with
        // one compare-exchange, copies its line into that position's slot and publishes it; it never waits, and when
        // the slot is still full from the last lap the line is dropped and counted. drain() takes lines out under
        // logMutex(), so one thread at a time reads. Static storage, zero-filled: zero is the empty queue, nothing is
        // allocated, and it exists before any plugin is constructed.
        struct QueuedLine
        {
            std::atomic<std::uint64_t> turn{0}; // the slot's sequence number less its index: 0 for "free, first lap"
            int length = 0;
            char text[Log::kQueueLineBytes]{};
        };

        struct LineQueue
        {
            std::array<QueuedLine, Log::kQueueLines> slots{};
            std::atomic<std::uint64_t> claimed{0}; // positions writers have taken
            std::uint64_t taken = 0;               // positions drains have emptied (logMutex() held)
            std::atomic<std::uint64_t> droppedSinceDrain{0};
            std::atomic<std::uint64_t> queued{0};
            std::atomic<std::uint64_t> drained{0};
            std::atomic<std::uint64_t> dropped{0};
        };

        static_assert((Log::kQueueLines & (Log::kQueueLines - 1)) == 0, "the queue's length is a power of two");
        static_assert(std::atomic<std::uint64_t>::is_always_lock_free, "the audio thread writes these");

        LineQueue lineQueue;

        constexpr std::uint64_t kSlotMask = static_cast<std::uint64_t>(Log::kQueueLines) - 1;

        bool pushLine(const char* text, int length) noexcept
        {
            std::uint64_t position = lineQueue.claimed.load(std::memory_order_relaxed);
            for (;;)
            {
                QueuedLine& slot = lineQueue.slots[static_cast<std::size_t>(position & kSlotMask)];
                const std::uint64_t sequence = slot.turn.load(std::memory_order_acquire) + (position & kSlotMask);
                const auto lead = static_cast<std::int64_t>(sequence - position);
                if (lead == 0)
                {
                    if (lineQueue.claimed.compare_exchange_weak(position, position + 1, std::memory_order_relaxed))
                    {
                        std::memcpy(slot.text, text, static_cast<std::size_t>(length));
                        slot.length = length;
                        slot.turn.store(position + 1 - (position & kSlotMask), std::memory_order_release);
                        return true;
                    }
                    // Another writer took it: `position` now holds the next free one.
                }
                else if (lead < 0)
                {
                    return false; // full: no drain has emptied this slot since its last line
                }
                else
                {
                    position = lineQueue.claimed.load(std::memory_order_relaxed);
                }
            }
        }

        // The oldest queued line, given to `use` and then freed; false when there is none (or its writer is still
        // copying it in: the next drain takes it). logMutex() held.
        template <typename Use>
        bool popLine(Use&& use)
        {
            const std::uint64_t position = lineQueue.taken;
            QueuedLine& slot = lineQueue.slots[static_cast<std::size_t>(position & kSlotMask)];
            const std::uint64_t sequence = slot.turn.load(std::memory_order_acquire) + (position & kSlotMask);
            if (static_cast<std::int64_t>(sequence - (position + 1)) < 0)
                return false;
            use(slot.text, slot.length);
            slot.turn.store(position + Log::kQueueLines - (position & kSlotMask), std::memory_order_release);
            lineQueue.taken = position + 1;
            return true;
        }

        // ---- the file (logMutex() held) ----

       #if SPOOL_TEST_FEATURES
        std::atomic<int> timeReadsForTest{0}; // the file times pruneFolder read (Log::pruneFolderForTest)
       #endif

        // Keeps at most kMaxFiles - 1 of this plugin's files, oldest first out, so the new one makes kMaxFiles.
        //
        // Each file's time is read once, before the sort. Other processes write and delete files in the same folder
        // meanwhile (ctest runs the fake host's scenarios side by side; two hosts may run the Deck at once), so a
        // comparison that read the times again could see one change half-way through the sort. std::sort does not
        // allow that, and the fake host's runs crashed here with an access violation (8 of 180 runs sharing a folder).
        void pruneFolder(const juce::File& folder, const juce::String& slug)
        {
            struct Dated
            {
                juce::int64 time = 0;
                juce::File file;
            };
            std::vector<Dated> files;
            for (const juce::File& file : folder.findChildFiles(juce::File::findFiles, false, slug + "-*.log"))
            {
               #if SPOOL_TEST_FEATURES
                timeReadsForTest.fetch_add(1, std::memory_order_relaxed);
               #endif
                files.push_back({file.getLastModificationTime().toMilliseconds(), file});
            }
            std::sort(files.begin(), files.end(), [](const Dated& a, const Dated& b) {
                return a.time != b.time ? a.time < b.time : a.file.getFullPathName() < b.file.getFullPathName();
            });
            const auto excess = static_cast<std::ptrdiff_t>(files.size()) - (Log::kMaxFiles - 1);
            for (std::ptrdiff_t i = 0; i < excess; ++i)
                files[static_cast<std::size_t>(i)].file.deleteFile(); // a file another process holds open stays
        }

        bool openFile(State& s)
        {
            const juce::File folder = Log::folder();
            if (!folder.createDirectory().wasOk())
                return false;
            pruneFolder(folder, s.slug);

           #if JUCE_WINDOWS
            const juce::String stem = s.slug + "-" + juce::Time::getCurrentTime().formatted("%Y%m%d-%H%M%S") + "-p"
                                      + juce::String(_getpid());
           #else
            const juce::String stem = s.slug + "-" + juce::Time::getCurrentTime().formatted("%Y%m%d-%H%M%S") + "-p"
                                      + juce::String(static_cast<int>(getpid()));
           #endif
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

        // One line and its newline into the file, opened at the first line and again after 1 MB.
        void appendLocked(const char* text, std::size_t bytes, bool flush)
        {
            if (state == nullptr || state->failed)
                return;
            if (state->stream == nullptr && !openFile(*state))
            {
                state->failed = true;
                return;
            }
            state->stream->write(text, bytes);
            state->stream->write("\n", 1);
            state->bytes += static_cast<std::int64_t>(bytes) + 1;
            if (flush || state->bytes >= Log::kMaxFileBytes)
                state->stream->flush();
            if (state->bytes >= Log::kMaxFileBytes)
                state->stream.reset(); // the next line opens a new file
        }

        // The queued lines into the file, oldest first, then how many were dropped, with one flush at the end. Returns
        // how many were taken out.
        int drainLocked()
        {
            int taken = 0;
            while (popLine([](const char* text, int length) { appendLocked(text, static_cast<std::size_t>(length), false); }))
                ++taken;
            lineQueue.drained.fetch_add(static_cast<std::uint64_t>(taken), std::memory_order_relaxed);
            const auto dropped = lineQueue.droppedSinceDrain.exchange(0, std::memory_order_relaxed);
            if (dropped > 0)
            {
                const juce::String line = stamp() + juce::String(static_cast<juce::int64>(dropped))
                                          + " lines from other threads were not logged (the log's queue was full)";
                juce::Logger::outputDebugString(line);
                appendLocked(line.toRawUTF8(), line.getNumBytesAsUTF8(), false);
            }
            if ((taken > 0 || dropped > 0) && state != nullptr && state->stream != nullptr)
                state->stream->flush();
            return taken;
        }
       #endif

       #if !JUCE_WINDOWS
        // One thread at a time writes a line from off the message thread to stderr; another that finds it busy skips
        // stderr for its line (a development build's file still gets it).
        std::atomic_flag stderrBusy = ATOMIC_FLAG_INIT;

        // Writes a line of at most PIPE_BUF bytes to stderr only when that cannot make this thread wait, and this may
        // be the audio thread. A host's stderr can be a pipe nobody reads (a launcher's) or a terminal held by flow
        // control, where a plain write(2) blocks until someone reads. poll() with no timeout says whether the write
        // would block: a file or /dev/null is always ready, and a pipe is ready while it has room for PIPE_BUF bytes,
        // so a line no longer than that goes in whole at once. When it is not ready the line is left out of stderr.
        void writeStderrWithoutWaiting(const char* line, std::size_t bytes) noexcept
        {
            if (stderrBusy.test_and_set(std::memory_order_acquire))
                return;
            pollfd ready{STDERR_FILENO, POLLOUT, 0};
            if (::poll(&ready, 1, 0) == 1 && (ready.revents & POLLOUT) != 0
                && (ready.revents & (POLLERR | POLLHUP | POLLNVAL)) == 0)
            {
                [[maybe_unused]] const auto wrote = ::write(STDERR_FILENO, line, bytes);
            }
            stderrBusy.clear(std::memory_order_release);
        }
       #endif

        // Any thread but the message thread: no lock, no allocation, no file.
        void writeFromAnotherThread(const juce::String& text) noexcept
        {
            char line[Log::kQueueLineBytes + 2];
           #if JUCE_WINDOWS
            const int length = formatLine(line, Log::kQueueLineBytes, text);
            line[length] = '\n';
            line[length + 1] = '\0';
            OutputDebugStringA(line);
           #else
            // The debugger output off Windows is stderr, where JUCE's own Logger::outputDebugString writes too: one
            // write(2) per line, so lines from different threads never interleave. A line with its newline is at most
            // PIPE_BUF bytes, which a pipe (the fake host's capture) takes whole.
            static_assert(Log::kQueueLineBytes <= PIPE_BUF, "a line and its newline fit one atomic pipe write");
            const int length = formatLine(line, Log::kQueueLineBytes - 1, text);
            line[length] = '\n';
            line[length + 1] = '\0';
            writeStderrWithoutWaiting(line, static_cast<std::size_t>(length) + 1);
           #endif
           #if SPOOL_FILE_LOGGER
            if (pushLine(line, length))
            {
                lineQueue.queued.fetch_add(1, std::memory_order_relaxed);
            }
            else
            {
                lineQueue.droppedSinceDrain.fetch_add(1, std::memory_order_relaxed);
                lineQueue.dropped.fetch_add(1, std::memory_order_relaxed);
            }
           #endif
        }
    }

    void Log::write(const juce::String& text)
    {
        if (!onMessageThread())
        {
            writeFromAnotherThread(text);
            return;
        }
       #if !JUCE_WINDOWS
        refreshUtcOffset();
       #endif
        const juce::String line = stamp() + text;
        juce::Logger::outputDebugString(line);
       #if SPOOL_FILE_LOGGER
        if (insideWrite)
            return;
        const InsideWrite inside;
        const std::lock_guard<std::mutex> lock(logMutex());
        drainLocked(); // the other threads' lines first, so the file keeps the order they came in
        appendLocked(line.toRawUTF8(), line.getNumBytesAsUTF8(), true);
       #endif
    }

    int Log::drain()
    {
       #if !JUCE_WINDOWS
        refreshUtcOffset();
       #endif
       #if SPOOL_FILE_LOGGER
        if (insideWrite)
            return 0; // asked from inside the file code itself: the next drain takes them
        const InsideWrite inside;
        const std::lock_guard<std::mutex> lock(logMutex());
        return drainLocked();
       #else
        return 0;
       #endif
    }

    Log::QueueCounts Log::queueCounts() noexcept
    {
       #if SPOOL_FILE_LOGGER
        return {lineQueue.queued.load(std::memory_order_relaxed), lineQueue.drained.load(std::memory_order_relaxed),
                lineQueue.dropped.load(std::memory_order_relaxed)};
       #else
        return {};
       #endif
    }

   #if SPOOL_TEST_FEATURES
    std::unique_lock<std::mutex> Log::holdLockForTest()
    {
        return std::unique_lock<std::mutex>(logMutex());
    }

    int Log::pruneFolderForTest(const juce::File& folder, const juce::String& slug)
    {
       #if SPOOL_FILE_LOGGER
        const std::lock_guard<std::mutex> lock(logMutex());
        const int before = timeReadsForTest.load(std::memory_order_relaxed);
        pruneFolder(folder, slug);
        return timeReadsForTest.load(std::memory_order_relaxed) - before;
       #else
        juce::ignoreUnused(folder, slug);
        return -1;
       #endif
    }
   #endif

    Log::Use::Use()
    {
       #if !JUCE_WINDOWS
        refreshUtcOffset();
       #endif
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
           #if SPOOL_FILE_LOGGER
            const InsideWrite inside;
           #endif
            const std::lock_guard<std::mutex> lock(logMutex());
            if (--users > 0)
                return;
           #if SPOOL_FILE_LOGGER
            drainLocked(); // what other threads left, before the file closes
           #endif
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
       #if JUCE_WINDOWS
        return juce::File::getSpecialLocation(juce::File::windowsLocalAppData).getChildFile("Spool").getChildFile("logs");
       #elif JUCE_MAC
        // ~/Library/Logs/Spool, where Console.app lists it (JUCE's user application data folder is ~/Library on macOS).
        return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory).getChildFile("Logs").getChildFile("Spool");
       #else
        return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory).getChildFile("Spool").getChildFile("logs");
       #endif
    }

    juce::File Log::currentFile()
    {
        const std::lock_guard<std::mutex> lock(logMutex());
        return state != nullptr && state->stream != nullptr ? state->file : juce::File();
    }
}
