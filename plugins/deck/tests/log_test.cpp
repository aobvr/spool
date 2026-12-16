// The plugins' log off the message thread (plugins/common/Log.h; DESIGN 6.11, 7.8, 11.3), label "deck".
//
// In the development identity JUCE's assertions reach the log through its logger on whatever thread raises them, the
// audio thread included. A line from any thread but the message thread must take no lock, allocate nothing and write
// no file there: it goes to the debugger output (where the fake host counts JUCE's assertions) and into a fixed
// queue, which the message thread drains into the file, the Deck's 30 Hz timer among others. A full queue drops lines,
// counts them, and the next drain says how many.
//
// Development builds only (the file logger, the allocation counter and the test hooks): release builds compile none
// of it.

#include "Processor.h"
#include "deck_test_support.h"

#include "common/AllocationCounter.h"
#include "common/Log.h"

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <thread>

#if !JUCE_WINDOWS
#include <cstdlib>
#include <ctime>
#include <future>
#include <string>

#include <fcntl.h>
#include <unistd.h>
#endif

TEST_CASE("log: without SPOOL_LOG_DIR the folder is the system's place for an application's logs", "[deck][log]")
{
    // ctest points SPOOL_LOG_DIR at the build tree; without it the log goes to %LOCALAPPDATA%\Spool\logs on Windows and
    // to ~/Library/Logs/Spool on macOS, where Console.app lists it. Only the path is read: nothing is written there.
    const juce::String previous = juce::SystemStats::getEnvironmentVariable(spool::common::Log::kFolderVariable, {});
    spool::test::deck::setTestEnvironment(spool::common::Log::kFolderVariable, {});
    const juce::File folder = spool::common::Log::folder();
    spool::test::deck::setTestEnvironment(spool::common::Log::kFolderVariable, previous);
    INFO(folder.getFullPathName());
   #if JUCE_WINDOWS
    CHECK(folder == juce::File::getSpecialLocation(juce::File::windowsLocalAppData).getChildFile("Spool").getChildFile("logs"));
   #elif JUCE_MAC
    CHECK(folder == juce::File::getSpecialLocation(juce::File::userHomeDirectory).getChildFile("Library/Logs/Spool"));
   #endif
}

#if SPOOL_TEST_FEATURES && SPOOL_FILE_LOGGER

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter();

using spool::common::Log;
using spool::test::deck::LogFolder;

namespace
{
    juce::int64 thisThread()
    {
        return static_cast<juce::int64>(reinterpret_cast<juce::pointer_sized_int>(juce::Thread::getCurrentThreadId()));
    }

    // Runs `work` on a thread of its own while this thread holds the mutex every file write takes. True if it ended
    // without waiting for that mutex (within 5 s; the mutex is let go either way, and the thread joined).
    template <typename Work>
    bool runWhileFileLockHeld(Work&& work)
    {
        std::atomic<bool> done{false};
        auto held = Log::holdLockForTest();
        std::thread other([&] {
            work();
            done.store(true);
        });
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (!done.load() && std::chrono::steady_clock::now() < until)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        const bool withoutWaiting = done.load();
        held.unlock();
        other.join();
        return withoutWaiting;
    }

    int occurrences(const juce::String& text, const juce::String& part)
    {
        int count = 0;
        for (int at = text.indexOf(part); at >= 0; at = text.indexOf(at + part.length(), part))
            ++count;
        return count;
    }

   #if !JUCE_WINDOWS
    // The time zone (TZ) of this process for one test, put back after it; tzset has the C library read it again.
    class TimeZone
    {
    public:
        explicit TimeZone(const char* zone)
        {
            const char* was = std::getenv("TZ");
            hadOne = was != nullptr;
            previous = was != nullptr ? was : "";
            setenv("TZ", zone, 1);
            tzset();
        }

        ~TimeZone()
        {
            if (hadOne)
                setenv("TZ", previous.c_str(), 1);
            else
                unsetenv("TZ");
            tzset();
        }

        TimeZone(const TimeZone&) = delete;
        TimeZone& operator=(const TimeZone&) = delete;

    private:
        bool hadOne = false;
        std::string previous;
    };
   #endif
}

TEST_CASE("log: a line from another thread takes no lock, allocates nothing and writes no file; the drain writes it",
          "[deck][log]")
{
    const juce::ScopedJuceInitialiser_GUI juceRuntime; // this thread is JUCE's message thread
    REQUIRE(juce::MessageManager::existsAndIsCurrentThread());
    const LogFolder logs("log-queue");
    const Log::Use use;

    // The message thread's first line makes the file, in this test's folder.
    Log::write("log test: the message thread's line");
    const juce::File file = Log::currentFile();
    REQUIRE(file.existsAsFile());
    REQUIRE(file.getParentDirectory() == logs.folder);
    const juce::int64 sizeBefore = file.getSize();
    const Log::QueueCounts before = Log::queueCounts();

    // Another thread logs twice, once directly and once through JUCE's logger (as JUCE's assertions do), while this
    // thread holds the file's mutex: it must not wait for it, and must not allocate.
    const juce::String direct = "log test: a line from another thread";
    const juce::String throughJuce = "log test: JUCE's logger on another thread";
    std::uint64_t allocations = ~std::uint64_t{0};
    juce::int64 otherThread = 0;
    const bool withoutWaiting = runWhileFileLockHeld([&] {
        otherThread = thisThread();
        const std::uint64_t counted = spool::common::countedAllocations();
        {
            const spool::common::AllocationScope counting;
            Log::write(direct);
            juce::Logger::writeToLog(throughJuce);
        }
        allocations = spool::common::countedAllocations() - counted;
    });
    CHECK(withoutWaiting);
    if (spool::common::allocationCounterBuilt())
        CHECK(allocations == 0);
    else
        WARN("this build has no allocation counter (SPOOL_TEST_FEATURES is off)");

    // Nothing reached the file from that thread: both lines wait in the queue.
    CHECK(file.getSize() == sizeBefore);
    CHECK_FALSE(file.loadFileAsString().contains(direct));
    CHECK(Log::queueCounts().queued == before.queued + 2);
    CHECK(Log::queueCounts().dropped == before.dropped);

    // The message thread's drain writes them, in order, stamped with the other thread's id.
    CHECK(Log::drain() == 2);
    const juce::String written = file.loadFileAsString();
    const juce::String tag = "[" + juce::String(otherThread) + "] ";
    CHECK(written.contains(tag + direct + "\n"));
    CHECK(written.contains(tag + throughJuce + "\n"));
    CHECK(written.indexOf(direct) < written.indexOf(throughJuce));
    CHECK(Log::queueCounts().drained == before.drained + 2);
    CHECK(Log::drain() == 0);

    // A line longer than the queue's slots is cut at a character boundary and says so.
    juce::String longLine = "log test: long ";
    while (longLine.getNumBytesAsUTF8() < 2 * static_cast<std::size_t>(Log::kQueueLineBytes))
        longLine << juce::String::fromUTF8("\xc3\xa9t\xc3\xa9 "); // two-byte characters, so a cut could split one
    std::thread([&] { Log::write(longLine); }).join();
    CHECK(Log::drain() == 1);
    const juce::StringArray lines = juce::StringArray::fromLines(file.loadFileAsString());
    const juce::String* cut = nullptr;
    for (const auto& line : lines)
        if (line.contains("log test: long "))
            cut = &line;
    REQUIRE(cut != nullptr);
    CHECK(cut->endsWith("..."));
    CHECK(cut->getNumBytesAsUTF8() <= static_cast<std::size_t>(Log::kQueueLineBytes));
    CHECK(juce::CharPointer_UTF8::isValidString(cut->toRawUTF8(), static_cast<int>(cut->getNumBytesAsUTF8())));
}

TEST_CASE("log: a line from another thread is stamped with the local time", "[deck][log]")
{
    // On Windows that stamp is GetLocalTime's. On macOS it is the realtime clock plus the local time's offset from UTC,
    // which the threads that may take a lock read and the others only use: here under a zone 5:30 ahead of UTC with no
    // summer time, so an offset left out, taken twice or counted in the wrong unit shows, on a Mac that runs on UTC too.
   #if !JUCE_WINDOWS
    const TimeZone zone("Asia/Kolkata");
    REQUIRE(juce::Time::getCurrentTime().getUTCOffsetSeconds() == 5 * 3600 + 30 * 60);
   #endif
    const juce::ScopedJuceInitialiser_GUI juceRuntime;
    const LogFolder logs("log-local-time");
    const Log::Use use;
    Log::write("log test: the message thread's line");
    const juce::File file = Log::currentFile();
    REQUIRE(file.getParentDirectory() == logs.folder);

    const juce::String text = "log test: the local time on another thread";
    const juce::int64 before = juce::Time::currentTimeMillis();
    std::thread([&] { Log::write(text); }).join();
    const juce::int64 after = juce::Time::currentTimeMillis();
    REQUIRE(Log::drain() == 1);

    // "yyyy-mm-dd hh:mm:ss.mmm [thread] text", read back as a local time: between the times read around the write.
    // Both come from the same realtime clock, so the bounds hold to the millisecond; 100 ms is left for a clock step.
    juce::String line;
    for (const auto& written : juce::StringArray::fromLines(file.loadFileAsString()))
        if (written.endsWith(text))
            line = written;
    REQUIRE(line.isNotEmpty());
    INFO(line.toStdString());
    const juce::String shape = "0000-00-00 00:00:00.000 "; // 0 for a digit
    bool shaped = line.length() > shape.length();
    for (int i = 0; shaped && i < shape.length(); ++i)
        shaped = shape[i] == '0' ? juce::CharacterFunctions::isDigit(line[i]) : line[i] == shape[i];
    REQUIRE(shaped);
    const auto field = [&line](int from, int to) { return line.substring(from, to).getIntValue(); };
    const juce::Time stamped(field(0, 4), field(5, 7) - 1, field(8, 10), field(11, 13), field(14, 16), field(17, 19),
                             field(20, 23), true);
    CAPTURE(before, stamped.toMilliseconds(), after);
    CHECK(stamped.toMilliseconds() >= before - 100);
    CHECK(stamped.toMilliseconds() <= after + 100);
}

TEST_CASE("log: a full queue drops lines and counts them, and the drain says how many", "[deck][log]")
{
    const juce::ScopedJuceInitialiser_GUI juceRuntime;
    const LogFolder logs("log-overflow");
    const Log::Use use;
    Log::write("log test: the message thread's line");
    const juce::File file = Log::currentFile();
    REQUIRE(file.getParentDirectory() == logs.folder);
    Log::drain();
    const Log::QueueCounts before = Log::queueCounts();

    // More lines than the queue holds, with no drain in between (this thread, the only one that drains, waits).
    constexpr int kExtra = 7;
    std::thread([] {
        for (int i = 0; i < Log::kQueueLines + kExtra; ++i)
            Log::write("log test: flood " + juce::String(i) + ".");
    }).join();
    const Log::QueueCounts after = Log::queueCounts();
    CHECK(after.queued - before.queued == static_cast<std::uint64_t>(Log::kQueueLines));
    CHECK(after.dropped - before.dropped == static_cast<std::uint64_t>(kExtra));

    // The drain writes the lines the queue kept, the oldest first, and how many it dropped.
    CHECK(Log::drain() == Log::kQueueLines);
    const juce::String written = file.loadFileAsString();
    CHECK(occurrences(written, "log test: flood ") == Log::kQueueLines);
    CHECK(written.contains("log test: flood 0."));
    CHECK(written.contains("log test: flood " + juce::String(Log::kQueueLines - 1) + "."));
    CHECK_FALSE(written.contains("log test: flood " + juce::String(Log::kQueueLines) + "."));
    CHECK(written.contains(juce::String(kExtra) + " lines from other threads were not logged (the log's queue was full)"));

    // The queue works on after an overflow, and the count starts again.
    std::thread([] { Log::write("log test: after the flood"); }).join();
    CHECK(Log::drain() == 1);
    CHECK(file.loadFileAsString().contains("log test: after the flood"));
    CHECK(occurrences(file.loadFileAsString(), "were not logged") == 1);
}

TEST_CASE("processor: its 30 Hz timer writes the lines other threads logged", "[deck][log][processor]")
{
    const juce::ScopedJuceInitialiser_GUI juceRuntime;
    const LogFolder logs("log-timer");
    std::unique_ptr<juce::AudioProcessor> created(createPluginFilter());
    auto* p = dynamic_cast<spool::deck::Processor*>(created.get());
    REQUIRE(p != nullptr);
    p->prepareToPlay(48000.0, 512); // logs on this, the message thread: the file
    const juce::File file = Log::currentFile();
    REQUIRE(file.getParentDirectory() == logs.folder);
    p->runTimerForTest();

    // A line from the host's audio thread (as a JUCE assertion there would be): queued, not written.
    const juce::String text = "log test: a line from the audio thread";
    std::thread([&] { juce::Logger::writeToLog(text); }).join();
    CHECK_FALSE(file.loadFileAsString().contains(text));

    // The timer's next round writes it.
    p->runTimerForTest();
    CHECK(file.loadFileAsString().contains(text));
    p->releaseResources();
}

TEST_CASE("log: opening a file prunes the folder by times read once and keeps the newest", "[deck][log]")
{
    // Other processes write and delete log files in the same folder while one prunes it (the fake host's scenarios run
    // side by side under ctest). A sort whose comparison read the times again could see one change half-way through,
    // which std::sort does not allow: fake-host runs crashed there (8 of 180 runs sharing a folder, T3.08). Each time is
    // read once, before the sort.
    const juce::ScopedJuceInitialiser_GUI juceRuntime;
    const juce::File dir = spool::test::deck::freshDirectory("log-prune");
    constexpr int kFiles = 40;
    const juce::Time base(2026, 11, 12, 10, 0);
    for (int i = 0; i < kFiles; ++i)
    {
        // Made in an order unlike their times: file i is i minutes newer than the base.
        const int n = (i * 17) % kFiles;
        const juce::File f = dir.getChildFile("spool-prune-test-" + juce::String(n).paddedLeft('0', 2) + ".log");
        REQUIRE(f.replaceWithText("line"));
        REQUIRE(f.setLastModificationTime(base + juce::RelativeTime::minutes(n)));
    }
    const juce::File other = dir.getChildFile("other-plugin-01.log");
    REQUIRE(other.replaceWithText("line"));

    CHECK(Log::pruneFolderForTest(dir, "spool-prune-test") == kFiles);

    // The newest kMaxFiles - 1 stay, and another plugin's file.
    std::vector<juce::String> left;
    for (const juce::File& f : spool::test::deck::filesIn(dir))
        left.push_back(f.getFileName());
    std::vector<juce::String> expected{"other-plugin-01.log"};
    for (int n = kFiles - (Log::kMaxFiles - 1); n < kFiles; ++n)
        expected.push_back("spool-prune-test-" + juce::String(n) + ".log");
    CHECK(left == expected);
}

#endif

#if !JUCE_WINDOWS
TEST_CASE("log: a line from another thread never waits on a stderr nobody reads", "[deck][log]")
{
    // Off Windows a line from any thread but the message thread goes to stderr, and that thread may be the audio
    // thread. A host's stderr can be a pipe nobody reads: here a pipe filled to the last byte stands in for stderr, and
    // another thread logs more lines than the pipe could ever take. Each call returns at once; none waits for a reader.
    int ends[2] = {-1, -1};
    REQUIRE(::pipe(ends) == 0);
    const int flags = ::fcntl(ends[1], F_GETFL);
    REQUIRE(::fcntl(ends[1], F_SETFL, flags | O_NONBLOCK) == 0);
    char block[512] = {};
    while (::write(ends[1], block, sizeof block) > 0)
    {
    }
    while (::write(ends[1], block, 1) > 0)
    {
    }
    REQUIRE(::fcntl(ends[1], F_SETFL, flags) == 0); // blocking again, as a launcher's pipe is

    std::fflush(stderr);
    const int savedStderr = ::dup(STDERR_FILENO);
    REQUIRE(savedStderr >= 0);
    REQUIRE(::dup2(ends[1], STDERR_FILENO) == STDERR_FILENO);
    auto logging = std::async(std::launch::async, [] {
        for (int i = 0; i < 200; ++i)
            spool::common::Log::write("log test: a line for a stderr nobody reads " + juce::String(i));
    });
    const bool returned = logging.wait_for(std::chrono::seconds(10)) == std::future_status::ready;
    if (!returned)
    {
        // A write is stuck: read the pipe until the thread gets out, so the test fails instead of hanging.
        REQUIRE(::fcntl(ends[0], F_SETFL, ::fcntl(ends[0], F_GETFL) | O_NONBLOCK) == 0);
        while (logging.wait_for(std::chrono::milliseconds(10)) != std::future_status::ready)
            while (::read(ends[0], block, sizeof block) > 0)
            {
            }
    }
    REQUIRE(::dup2(savedStderr, STDERR_FILENO) == STDERR_FILENO);
    ::close(savedStderr);
    ::close(ends[0]);
    ::close(ends[1]);
    CHECK(returned);
}
#endif
