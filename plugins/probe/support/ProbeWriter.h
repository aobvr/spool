#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_set>
#include <vector>

#include "EventQueue.h"
#include "ProbeEvent.h"
#include "WavFile.h"

namespace spool::probe
{
    struct ParamInfo
    {
        std::string id;
        std::string name;
        std::uint32_t vstId = 0;   // the VST3 ParamID JUCE gives the parameter
        int steps = 0;             // the number of choices, 0 for a continuous parameter
    };

    // Who is logging: written at the top of each log file.
    struct ProbeIdentity
    {
        bool isInstrument = false;
        int instance = 0;              // counts the module's instances from 1
        std::string pluginName;        // "Spool Probe Effect (dev)"
        std::string pluginVersion;
        std::string juceVersion;
        std::string hostDescription;   // JUCE's PluginHostType
        std::vector<ParamInfo> params;
    };

    // The log of one probe instance (DESIGN 13.2, PLAN T1.13).
    //
    // Records are pushed from any thread into a lock-free queue; the writer's own thread turns them
    // into JSON lines in <directory>\<yyyymmdd-hhmmss>-p<pid>-<kind>-<instance>.jsonl. The audio
    // thread never touches the file, never allocates and never waits: a full queue drops the record
    // and the loss is logged.
    //
    // No file is created until the instance is used: a host scanner that only creates and destroys
    // the plugin leaves nothing on disk (DESIGN 11.4 rule 8). The thread is owned by this object and
    // joined by its destructor, after a last drain (DESIGN 6.11).
    //
    // Line format: one JSON object per line. Every line has "t" (nowNs()), "e" (the event), "tid"
    // and "msg" (1 on JUCE's message thread). tools\probe-report.py reads these files.
    class ProbeWriter
    {
    public:
        // 65536 records (about 8 MB): a burst of 20,000 tiny blocks from Steinberg's validator, far
        // faster than any FL render, fits even while the writer is busy.
        static constexpr std::size_t queueCapacity = std::size_t { 1 } << 16;
        static constexpr std::size_t captureFifoFloats = std::size_t { 1 } << 21; // 21.8 s of stereo at 48 kHz (10.9 s at 96 kHz)
        static constexpr std::uint64_t rotateBytes = std::uint64_t { 256 } << 20;
        static constexpr int formatVersion = 1;

        // The records one pass of the writer handles before it does its periodic work (flushes,
        // header updates), so that work goes on during a flood.
        static constexpr int drainBudget = 20000;

        ProbeWriter (ProbeIdentity identity, std::filesystem::path directory);
        ~ProbeWriter();

        // For the tests: a writer without a thread of its own. Each drainOnce() is one pass of the
        // writer thread's loop over the queue, so a test decides exactly which records a pass
        // finds; the destructor finishes the log on the calling thread.
        struct WithoutThread {};
        ProbeWriter (ProbeIdentity identity, std::filesystem::path directory, WithoutThread);

        // Without a thread only (it does nothing for a writer that has one): true if the pass
        // stopped at drainBudget with records still waiting.
        bool drainOnce();

        ProbeWriter (const ProbeWriter&) = delete;
        ProbeWriter& operator= (const ProbeWriter&) = delete;

        // Any thread, the audio thread included.
        bool push (const Event& event) noexcept;

        // Not on the audio thread. Adds a line of type `type` with the extra JSON members `fields`
        // (already formatted, without braces, for example "\"name\":\"Insert 1\""), stamped now
        // with the calling thread.
        void pushText (std::string_view type, std::string_view fields, bool onMessageThread);

        // The capture FIFO: made by the first call (prepareToPlay), then never moved or freed
        // until the destructor, so the audio thread can use it without a lock.
        void ensureCaptureFifo();
        AudioFifo* captureFifo() const noexcept { return fifo.load (std::memory_order_acquire); }

        // For the probe's window.
        std::uint64_t linesWritten() const noexcept { return written.load (std::memory_order_relaxed); }
        std::uint64_t eventsLost() const noexcept { return lost.load (std::memory_order_relaxed); }
        std::string logPath() const;
        const std::filesystem::path& directory() const noexcept { return dir; }

        // JSON helpers, public for the tests.
        static void appendJsonString (std::string& out, std::string_view text);
        static void appendNumber (std::string& out, double value);
        static void appendNumber (std::string& out, float value);
        static void appendInteger (std::string& out, std::int64_t value);
        static const char* eventName (EventType type) noexcept;

        // One event as a JSON line, without the newline. perBlock marks a setNonRealtime call JUCE
        // made for a block (only written when it switched the mode).
        std::string formatEvent (const Event& event, bool perBlock = false) const;

    private:
        void run();
        void loop();
        bool drain();   // true if it stopped at its budget with records still waiting
        void handle (const Event& event);
        void handleBlock (const Event& event);
        void releaseHeldNonRealtime (std::int64_t olderThan);
        void startCapture (const Event& event);
        void stopCapture (const Event& event);
        void moveCapturedFrames (std::int64_t totalPushed);
        void periodic (bool force);
        void finish();

        void openLog();
        void writeHeader();
        void writeLine (std::string line);
        void flushOut();
        void describeThread (std::uint32_t tid);
        void snapshotWindows (bool force);
        std::string lineStart (std::int64_t t, std::string_view type, std::uint32_t tid, bool messageThread) const;

        const ProbeIdentity identity;
        const std::filesystem::path dir;

        EventQueue<Event> queue { queueCapacity };
        std::atomic<std::uint64_t> lost { 0 };
        std::atomic<std::uint64_t> written { 0 };
        std::atomic<AudioFifo*> fifo { nullptr };
        std::unique_ptr<AudioFifo> fifoStorage;
        std::mutex fifoMutex;

        std::mutex textMutex;
        std::vector<std::string> textLines;

        mutable std::mutex pathMutex;
        std::string pathText;

        std::mutex wakeMutex;
        std::condition_variable wake;
        bool stopRequested = false;

        // Writer thread only from here on.
        std::FILE* file = nullptr;
        bool opened = false;
        bool openFailed = false;
        std::string stem;
        int part = 1;
        std::uint64_t fileBytes = 0;
        std::string out;
        std::vector<std::string> preOpenLines;
        std::vector<std::uint32_t> preOpenThreads;
        std::unordered_set<std::uint32_t> describedThreads;
        std::vector<Event> heldNonRealtime;
        std::uint64_t perBlockNonRealtime = 0;
        std::uint64_t reportedLost = 0;
        std::uint64_t eventCount = 0;
        std::int64_t lastFlush = 0;
        std::int64_t lastWindows = 0;
        std::string lastWindowsText;

        struct Capture
        {
            bool open = false;
            std::uint32_t id = 0;
            std::int64_t startSample = 0;
            std::filesystem::path path;
            WavWriter wav;
            std::int64_t lastHeaderUpdate = 0;
        };

        Capture capture;
        std::int64_t captureFramesPopped = 0;
        std::vector<float> scratch;

        std::thread thread;
    };
}
