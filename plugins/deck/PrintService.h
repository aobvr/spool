#pragma once

#include "AnalysisService.h"

#include "common/SettingsStore.h"

#include "spool_core/KeyMath.h"
#include "spool_core/PrintNames.h"
#include "spool_core/PrintWriter.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

namespace spool::deck
{
    // The Deck's Print service (DESIGN 6.8, 6.12): the file print of MS1 and the export sidecar of MS3.
    //
    // File print (6.8.2):
    //   1. loadSource(file): a dropped or browsed WAV, AIFF, FLAC or MP3 file is decoded on the print thread with
    //      JUCE's readers, once through, for the panel: length, sample rate, channels, sample peak and true peak.
    //      Nothing of the audio is kept; a print decodes the file again as it streams.
    //   2. print(request): one job per speed, in order. The first is the strip's current total; the rest are the
    //      further speeds ("140 and 110"). A speed of exactly 0 is refused with "nothing to print at 1.00x".
    //   3. Each job streams the file through the 128-tap resampler into <folder>\<project>\<name>.partial.wav and
    //      renames it when complete (print::PrintFile): never overwriting, named as in 6.8.5.
    //
    // The format is asked once per user, with the overs rule for 24-bit ("Prints are for: (rekordbox / XDJ-AZ:
    // 24-bit) (mixing: 32-bit float)"), and kept in settings.json. Until it is answered print() returns
    // NeedsFormatChoice and the window asks (kFormatQuestion and friends); setFormatChoice() stores the answer.
    // A 24-bit print first runs the resampler dry to find its exact peak, then applies the remembered rule: trim by
    // the overshoot (stated in the name) or write 32-bit float. Float prints keep overs as they are.
    //
    // The export sidecar (6.8.3, MS3). In an armed MASTER-role render the processor's audio thread hands the Deck's
    // main input to the capture (beginCapture, pushCapture, endCapture): a lock-free FIFO of 2 s that the capture
    // writer, a thread of its own, streams through the same resampler at the speed the render started with.
    //   - Back-pressure: in a render the audio thread waits while the FIFO is full (one of the two stated offline
    //     waits, 6.11), so no frame is dropped; only a writer that makes no progress for kWriterStallSeconds lets
    //     frames go, and the print is then PRINT INCOMPLETE.
    //   - The head (step 5): the frames before the render's musical start are dropped. Their number is the input
    //     presentation latency received last before the render (source 1, CaptureStart::presentationLatency), else
    //     the first frame of a playing block whose PPQ reaches the render's start within kStartTolerance beats
    //     (source 2: FL sends L - 429 samples of stopped blocks at the start's PPQ, then raises the playing flag two
    //     ticks early at a negative PPQ), else none, with "head not trimmed" on the tile. Never from sample values.
    //   - The end (step 6): the capture ends only when the processor says so (the host left offline mode, re-prepared,
    //     reset or released the Deck, or destroyed it). After kIdleSeconds without frames the writer finalises the
    //     print provisionally, so it can be found at once; if frames come again it is written again, longer.
    //   - The length check (step 6): each playing block's PPQ against the one before it. A jump, or frames the FIFO
    //     had to drop, make the print PRINT INCOMPLETE, with what is missing and where.
    //   - Renders shorter than 10 s after the head (a bounce of a clip or a pattern) are skipped: "short render
    //     skipped". Nothing is written to disk before 10 s have been captured.
    //   - The format is the user's (6.8.5). The writer streams 32-bit float into <stem>.partial.wav as it goes (what a
    //     crash leaves, listed as incomplete) and, at the end, writes the print from it: as it is, or as 24-bit by the
    //     rule decided from the whole print's exact extremes. The partial is then deleted.
    //   - Names (6.8.5): the project and folder from setExportSetup(), the BPM pair from the speed at the render's
    //     start, the typed key, else the key the analysis found in this capture if it is ready within kKeyWaitMs
    //     (9.7), else none (the tile shows it later).
    //
    // Threads (6.11). The file print's calls come from the message thread (the window, the processor's message-thread
    // code). The capture's beginCapture, pushCapture, noteSpeedMoved and endCapture are audio-thread calls: lock-free,
    // allocation-free, and waiting only in pushCapture, in a render, for room in the FIFO. prepareCapture() is for the
    // message thread at prepare. Two workers, the print thread (file prints) and the capture writer, are started on
    // first use and joined by shutdown() or the destructor. Both finish the print they are writing first (13.4 #12): a
    // file print being written is completed (its other speeds are dropped), and a capture is drained and finalised.
    // That join is bounded by the print's own length (a 3-minute file print takes about 1.3 to 1.6 s). The window
    // learns of progress by polling (changeCount(), progress(), exportResult()); nothing is posted to the message
    // thread.
    //
    // The constructor writes nothing and starts nothing (11.4 rule 8: scanners create plugins only to read them).
    class PrintService
    {
    public:
        struct Config
        {
            juce::File settingsFile = common::SettingsStore::defaultFile();
            juce::String settingsMutexName = common::SettingsStore::kMutexName;
            // The key analysis the capture writer feeds (9.7, T3.06). It must outlive this service.
            AnalysisService* analysis = nullptr;
        };

        // ---- 6.8.5: the format question, asked once ----

        static constexpr const char* kFormatQuestion = "Prints are for:";
        static constexpr const char* kFormatInt24Answer = "rekordbox / XDJ-AZ: 24-bit";
        static constexpr const char* kFormatFloatAnswer = "mixing: 32-bit float";
        static constexpr const char* kOversQuestion = "When a 24-bit print would clip:";
        static constexpr const char* kOversTrimAnswer = "trim by the overshoot, stated in the file name";
        static constexpr const char* kOversFloatAnswer = "write 32-bit float instead";

        // Settings keys (settings.json).
        static constexpr const char* kFormatKey = "printFormat";      // "int24" or "float32"
        static constexpr const char* kOversKey = "printOvers";        // "trim" or "float" (24-bit only)
        static constexpr const char* kPrintFolderKey = "printFolder"; // the default print folder, if set

        // 6.8.3 step 4: the Print panel always says this.
        static constexpr const char* kPreFaderLine =
            "The export print is taken before the Master's fader, EQ and pan: keep them neutral, or print FL's exported "
            "file.";

        struct FormatChoice
        {
            print::SampleFormat format = print::SampleFormat::Int24;
            print::OversRule overs = print::OversRule::Trim;  // 24-bit only
        };

        // ---- the source ----

        struct SourceInfo
        {
            enum class State
            {
                None,
                Loading,
                Ready,
                Failed,
            };

            State state = State::None;
            juce::File file;
            juce::String formatName;   // JUCE's name: "WAV file", "AIFF file", "FLAC file", "MP3 file"
            std::uint32_t sampleRate = 0;
            int channels = 0;
            int bitsPerSample = 0;
            std::int64_t frames = 0;
            double samplePeak = 0.0;   // linear
            double truePeak = 0.0;     // linear, 4x oversampled (spool::TruePeakMeter)
            juce::String message;      // why it failed

            [[nodiscard]] double seconds() const noexcept { return sampleRate > 0 ? static_cast<double>(frames) / sampleRate : 0.0; }
        };

        // ---- a print ----

        struct PrintRequest
        {
            std::vector<double> speedsCents;   // the strip's total first, then the further speeds
            juce::String project;              // the Deck's project name; empty: "untitled"
            juce::File folder;                 // the print folder; empty: defaultPrintFolder()
            bool besideSource = false;         // print beside the source file instead (6.8.2 step 4)
            double sourceBpm = 0.0;            // for the name's BPM pair; 0: none
            std::optional<keys::Key> sourceKey;// for the name's key
            double tuningCents = 0.0;          // the source's tuning offset d0
        };

        enum class StartStatus
        {
            Started,            // jobs queued (results() lists them, refused speeds included)
            NeedsFormatChoice,  // ask the format question first, then call print() again
            NoSource,           // nothing loaded
            SourceFailed,       // the loaded file could not be read
            NothingToPrint,     // every speed was refused (results() says why)
            Busy,               // a print is queued or running
        };

        struct StartResult
        {
            StartStatus status = StartStatus::Started;
            juce::String message;
            int queued = 0;
            int refused = 0;
        };

        struct PrintResult
        {
            enum class Status
            {
                Queued,
                Running,
                Done,
                Refused,
                Failed,
                Cancelled,
            };

            Status status = Status::Queued;
            double cents = 0.0;
            double ratio = 1.0;
            juce::File file;                    // the print (Done)
            std::int64_t frames = 0;
            std::uint32_t sampleRate = 0;
            print::SampleFormat format = print::SampleFormat::Float32;  // as written
            double peak = 0.0;                  // linear, as written (after a trim)
            double untrimmedPeak = 0.0;         // linear, the resample's own peak
            double sourceTruePeak = 0.0;        // linear, beside it on the tile (6.8.5)
            double sourceSamplePeak = 0.0;
            int trimTenthsDb = 0;               // the 24-bit trim applied, stated in the name
            double clipDb = 0.0;                // how far 24-bit would have clipped (0 if it fitted)
            juce::String note;                  // the rule applied and named ("24-bit would clip by 2.3 dB: ...")
            juce::String message;               // why it was refused or failed
        };

        struct Progress
        {
            int job = -1;             // index in results(); -1 when idle
            std::int64_t done = 0;    // frames of the current pass
            std::int64_t total = 0;
            bool dryRun = false;      // the 24-bit peak pass
        };

        // ---- 6.8.3: the export sidecar ----

        static constexpr double kFifoSeconds = 2.0;          // the capture FIFO (step 3)
        static constexpr double kIdleSeconds = 2.0;          // a provisional finalise after this long without frames
        static constexpr double kShortRenderSeconds = 10.0;  // shorter renders are skipped (step 1)
        static constexpr double kStartTolerance = 1e-6;      // beats: a block's PPQ "reaches" the start (source 2)
        static constexpr double kJumpSamples = 1.0;          // a playing block's PPQ off by more than this is a jump
        static constexpr double kWriterStallSeconds = 10.0;  // the audio thread stops waiting for a writer this stuck
        static constexpr double kHoldHeadSeconds = 60.0;     // undecided head kept in memory at most this long
        static constexpr int kKeyWaitMs = 2000;              // how long the name waits for the capture's key (9.7)

        // How the next export's print is named and filed (6.8.5, 6.14), as the Deck's state says. The processor sets it
        // on the message thread whenever the state changes; the writer takes the one in force when a capture begins.
        struct ExportSetup
        {
            juce::String project;               // the project field (or its prefill); empty: "untitled"
            juce::File folder;                  // the print folder; empty: defaultPrintFolder()
            std::optional<double> sourceBpm;    // SOURCE typed; nullopt: the host's tempo at the render's start
            std::optional<keys::Key> sourceKey; // the typed key; nullopt: the key detected in the capture, if in time
            double tuningCents = 0.0;           // the typed key's tuning
        };

        // What the audio thread knows when a render starts.
        struct CaptureStart
        {
            double sampleRate = 48000.0;
            int channels = 2;                       // 1 or 2
            double speedCents = 0.0;                // the speed at the render's start (step 7)
            double hostBpm = 0.0;                   // the host's tempo at the start; 0: none
            std::int64_t presentationLatency = -1;  // head trim source 1 (frames before the musical start), or -1
            std::uint64_t render = 0;               // the processor's render count, for the tile and the log
        };

        // One block of a capture: its frames' transport, as the host reported it at the block's first sample.
        struct CaptureBlock
        {
            int frames = 0;
            bool playing = false;
            bool hasPpq = false;
            double ppq = 0.0;
            double bpm = 0.0;           // 0: no tempo
            double beatsPerBar = 4.0;   // for "at bar X"
        };

        // Why an armed render made no print (the processor's audio thread decides; the tile says it).
        enum class SkipReason : int
        {
            None = 0,
            FoundLate,     // only detector 3 found the render, 2 s in: the head was not captured
            SpeedZero,     // the speed was 0 at the render's start: nothing to print at 1.00x
            NotReady,      // the capture FIFO was not allocated (armed after the last prepare) or still in use
            OutOfRange,    // the speed is beyond the print's range
        };

        enum class HeadSource
        {
            None,                 // no trim
            PresentationLatency,  // source 1
            Ppq,                  // source 2
        };

        // The last export's print, for the Print panel's tile (6.8.3, 6.8.5).
        struct ExportResult
        {
            enum class Status
            {
                None,        // no armed export since this Deck was made
                Capturing,   // a render is being captured (provisional: a provisional print exists)
                Done,
                Incomplete,  // PRINT INCOMPLETE: frames missing (message says what and where)
                Skipped,     // no print: message says why ("short render skipped", ...)
                Failed,      // the file could not be written: message says why
            };

            Status status = Status::None;
            std::uint64_t render = 0;
            double cents = 0.0;
            double ratio = 1.0;
            juce::File file;                    // the print (Done, Incomplete; also a provisional one while Capturing)
            bool provisional = false;           // finalised after kIdleSeconds without frames; written again if they come
            std::int64_t frames = 0;            // the print's frames
            std::int64_t sourceFrames = 0;      // captured frames after the head
            std::uint32_t sampleRate = 0;
            int channels = 0;
            print::SampleFormat format = print::SampleFormat::Float32;  // as written
            double peak = 0.0;                  // linear, as written
            double untrimmedPeak = 0.0;
            int trimTenthsDb = 0;
            double clipDb = 0.0;
            HeadSource head = HeadSource::None;
            std::int64_t headFrames = 0;        // dropped before the musical start
            std::int64_t missingFrames = 0;     // the length check: frames the PPQ says are missing (or extra)
            std::int64_t droppedFrames = 0;     // frames the FIFO could not take
            std::uint64_t analysisId = 0;       // the key analysis of this capture (AnalysisService::captureResult)
            bool keyInName = false;             // the detected key named the print
            juce::StringArray notes;            // the tile's lines: the 24-bit rule, the head, a speed move, ...
            juce::String message;               // why it was skipped, failed or is incomplete
        };

        explicit PrintService(Config config);
        // The default Config. An overload rather than a default argument: clang needs Config's member initializers
        // before the class is complete, which a default argument "= {}" inside the class does not give it.
        PrintService() : PrintService(Config{}) {}
        ~PrintService();

        PrintService(const PrintService&) = delete;
        PrintService& operator=(const PrintService&) = delete;

        void loadSource(const juce::File& file);
        [[nodiscard]] SourceInfo source() const;

        // From settings.json; nothing until the question was answered (for 24-bit, both parts of it).
        [[nodiscard]] std::optional<FormatChoice> formatChoice() const;
        bool setFormatChoice(FormatChoice choice);

        StartResult print(const PrintRequest& request);

        // The last print()'s jobs, one per requested speed, in order.
        [[nodiscard]] std::vector<PrintResult> results() const;
        [[nodiscard]] Progress progress() const;
        [[nodiscard]] bool busy() const;

        // Stops the running print (its partial is deleted) and drops the queued ones; loads are kept.
        void cancel();

        // Waits until nothing is queued or running; false on the timeout. For tests and the test hook.
        bool waitUntilIdle(int timeoutMs) const;

        // Finishes the file print being written (dropping the rest of its speeds, any queued job and any load) and the
        // export capture being written, then joins both threads. Nothing starts after it. The destructor calls it; the
        // processor calls it first in its own destructor, while everything the writer may use is alive.
        void shutdown();

        // Increases whenever the source, the results, the progress or the export result change: the window's 30 Hz
        // timer compares it.
        [[nodiscard]] std::uint64_t changeCount() const noexcept { return changes_.load(); }

        // settings.json's printFolder, else Documents\Spool\Prints.
        [[nodiscard]] juce::File defaultPrintFolder() const;

        // Where a request's prints go: <folder or default>\<project>, or beside the source.
        [[nodiscard]] juce::File folderFor(const PrintRequest& request) const;

        // The prints that never finished in a folder (6.8.1), with their lengths.
        [[nodiscard]] static std::vector<print::PartialPrint> partialPrints(const juce::File& folder);

        // The bytes of every file under a folder (8.7's "folder ... 1.2 GB").
        [[nodiscard]] static std::uint64_t folderBytes(const juce::File& folder);

        // The tile's line for a result, e.g. "24-bit would clip by 2.3 dB: trimmed by 2.3 dB (in the name)".
        [[nodiscard]] static juce::String noteFor(const print::Int24Decision& decision, bool askedForInt24, double peak);

        [[nodiscard]] common::SettingsStore& settings() noexcept { return settings_; }

        // ---- the export sidecar (6.8.3) ----

        // Message thread, at prepare (the audio thread is not running): makes the capture FIFO for this rate when
        // `allocate` (the print is armed) and none big enough exists, and starts the capture writer. A capture still
        // being drained is waited for first (milliseconds: the FIFO holds 2 s).
        void prepareCapture(double sampleRate, bool allocate);
        // Message thread, any time (the audio thread may be running): makes the capture FIFO if there is none yet, so
        // a print armed after the last prepare still captures a render found without a new prepare (detector 2). It
        // never replaces a FIFO.
        void ensureCaptureFifo(double sampleRate);
        // Message thread: the names and folder for the next export (any time; the writer takes it at a capture's start).
        void setExportSetup(const ExportSetup& setup);
        [[nodiscard]] ExportSetup exportSetup() const;
        // The last export's print (any thread but the audio thread).
        [[nodiscard]] ExportResult exportResult() const;
        // Waits until no capture is being written; false on the timeout. For tests.
        bool waitForCaptureIdle(int timeoutMs) const;

        // Audio thread. A render that meets 6.8.3 step 2 starts: returns false (and records NotReady) when the FIFO is
        // missing or still in use. Waits a bounded time for a previous capture to be drained (a render only).
        bool beginCapture(const CaptureStart& start) noexcept;
        // Audio thread: the block's input frames, before anything changes them (channels[0], and channels[1] in stereo).
        // Waits while the FIFO is full (a render, 6.8.3 step 3).
        void pushCapture(const float* const* channels, const CaptureBlock& block) noexcept;
        // Audio thread: the speed moved during the capture at this PPQ (the first time counts, step 7).
        void noteSpeedMoved(double ppq, double beatsPerBar) noexcept;
        // Audio thread: the render ended (or was cut short); the writer drains the FIFO and finalises.
        void endCapture() noexcept;
        // Audio thread: an armed MASTER render that is not captured, and why.
        void skipCapture(SkipReason reason, std::uint64_t render) noexcept;
        // Audio thread: whether a capture is open (between beginCapture and endCapture).
        [[nodiscard]] bool capturing() const noexcept { return audio_.active; }

        // ---- 6.8.5: the project name from FL's main window title (FL 26.2 M28) ----

        // FL's main window (class TFruityLoopsMainForm) in this process: its title, read without sending it a message
        // (InternalGetWindowText, which never waits for a busy main thread). Empty when there is none. Message thread.
        // Windows only so far: on macOS it is always empty (and says so once in the log), so no name is prefilled.
        [[nodiscard]] static juce::String flMainWindowTitle();
        // The project's name in such a title: the text before " - FL Studio", without ".flp". Nothing for
        // "FL Studio 2026" (a project not saved yet), "Rendering: ..." or any other title.
        [[nodiscard]] static std::optional<juce::String> projectNameFromTitle(const juce::String& title);

       #if SPOOL_TEST_FEATURES
        // The fake host's hook for scenario 13.4 #13 (development builds only). The environment variable names a
        // request file of key=value lines:
        //     source=<file>  folder=<print folder>  project=<name>  sourceBpm=<bpm>  key=<typed key>  tuning=<cents>
        //     format=float32|int24  overs=trim|float  speeds=<cents>,<cents>,...  result=<file>
        // The service loads the source, prints every speed with the given format (the settings file is neither read
        // nor written) and then writes the result file atomically: a "spool-print-result 1" line, one "job" line per
        // speed with tab-separated key=value fields (index, status, cents, ratio, frames, rate, format, peak,
        // untrimmedPeak, sourceTruePeak, sourceSamplePeak, trimTenthsDb, clipDb, file, note, message), and an "end"
        // line. The processor calls startTestRequestFromEnvironment() once, from prepareToPlay.
        static constexpr const char* kTestRequestVariable = "SPOOL_TEST_PRINT";
        bool startTestRequest(const juce::File& requestFile);
        bool startTestRequestFromEnvironment();

        // The capture writer sleeps this long after each piece it takes from the FIFO (development builds, so the
        // tests can make the FIFO fill and show the back-pressure).
        void slowCaptureWriterForTest(int millisecondsPerPiece) noexcept { slowWriterMs_.store(millisecondsPerPiece); }
        // Times the audio thread waited for room in the FIFO, over this service's life.
        [[nodiscard]] std::uint64_t captureWaitsForTest() const noexcept { return fifoWaits_.load(); }
        // Holds the capture writer at the top of its loop, between two rounds, while `hold` is true and shutdown() has
        // not been asked for (development builds: the test that shutdown() drains what the FIFO still holds), and
        // waits until it is held there.
        void holdCaptureWriterForTest(bool hold);
        bool waitForCaptureWriterHeldForTest(int timeoutMs) const;
       #endif

    private:
        struct Job
        {
            enum class Kind
            {
                Load,
                Print,
                WriteResult,
            };

            Kind kind = Kind::Load;
            juce::File file;              // Load and Print: the source; WriteResult: the result file
            PrintRequest request;
            FormatChoice choice;
            juce::File folder;
            print::LocalTime time;
            std::vector<int> jobIndices;  // Print: the results() entries to run
        };

        StartResult startPrint(const PrintRequest& request, FormatChoice choice);
        void enqueue(Job job);
        void threadMain();
        void runLoad(const Job& job, juce::AudioFormatManager& formats);
        void runPrint(const Job& job, juce::AudioFormatManager& formats);
        void runOne(const Job& job, int index, const SourceInfo& source, juce::AudioFormatManager& formats);
        void failUnfinished(const Job& job, const juce::String& message);
        void writeResult(const juce::File& file) const;
        void setResult(int index, const PrintResult& result);
        void touch() noexcept { changes_.fetch_add(1); }

        // ---- the export capture ----
        struct CaptureFifo;
        class CaptureJob;
        enum CaptureState : int
        {
            kCaptureIdle = 0,     // no capture: the FIFO is free for the next one
            kCaptureRunning = 1,  // the audio thread writes, the writer reads
            kCaptureEnded = 2,    // the audio thread is done; the writer drains and then frees the FIFO
        };

        void captureMain();
        void startCaptureThreadLocked();       // mutex_ held
        void setExportResult(const ExportResult& result);
        [[nodiscard]] static double wallSeconds() noexcept;
        void signalData() noexcept;
        void signalSpace() noexcept;

        common::SettingsStore settings_;
        AnalysisService* analysis_ = nullptr;

        mutable std::mutex mutex_;
        mutable std::condition_variable changed_;   // the queue or the idle state changed
        std::deque<Job> queue_;
        bool running_ = false;       // a job is being run
        bool runningPrint_ = false;  // the job being run is a print
        bool printing_ = false;      // a Print job is queued or running (there is at most one)
        bool stopping_ = false;
        SourceInfo source_;
        std::vector<PrintResult> results_;
        Progress progress_;
        std::thread thread_;         // the print thread: started on first use, joined by shutdown()

        std::atomic<bool> cancel_{false};       // the running job stops at its next piece (a user cancel)
        std::atomic<bool> finishing_{false};    // shutdown: the running speed is completed, nothing after it starts
        std::atomic<std::uint64_t> changes_{0};

        // ---- the export capture: shared between the audio thread, the writer and the message thread ----
        ExportSetup exportSetup_;                       // mutex_
        ExportResult exportResult_;                     // mutex_
        bool captureStopping_ = false;                  // mutex_: shutdown asked the writer to finish
        bool captureBusy_ = false;                      // mutex_: the writer is writing a capture
        mutable std::condition_variable captureChanged_;// the writer went idle
        std::thread captureThread_;                     // the capture writer: started by prepareCapture

        std::unique_ptr<CaptureFifo> fifoOwner_;        // made by prepareCapture
        std::atomic<CaptureFifo*> fifo_{nullptr};
        void* dataEvent_ = nullptr;                     // auto-reset events (a Win32 HANDLE; on macOS a dispatch
                                                        // semaphore): frames arrived, room freed
        void* spaceEvent_ = nullptr;

        std::atomic<int> captureState_{kCaptureIdle};
        std::atomic<std::uint64_t> captureSeq_{0};      // increases at each beginCapture
        CaptureStart captureStart_;                     // written by beginCapture before captureState_ (release)
        std::atomic<std::int64_t> musicalStart_{-1};    // source 2: the capture frame of the musical start, or -1
        std::atomic<std::int64_t> firstPlayingFrame_{-1};
        std::atomic<std::int64_t> droppedFrames_{0};
        std::atomic<std::int64_t> missingFrames_{0};    // the sum of the jumps, in frames (signed)
        std::atomic<int> jumps_{0};
        std::atomic<double> firstJumpBar_{0.0};
        std::atomic<double> speedMovedBar_{0.0};        // 0: the speed did not move
        std::atomic<int> skipReason_{0};                // SkipReason of the last armed render that made no print
        std::atomic<std::uint64_t> skipRender_{0};
        std::atomic<std::uint64_t> skips_{0};
        std::atomic<double> writerHeartbeat_{0.0};      // the writer's last sign of progress (wall seconds)
        std::atomic<bool> writerAlive_{false};

        // The audio thread's own bookkeeping (only beginCapture, pushCapture and endCapture touch it).
        struct AudioSide
        {
            bool active = false;
            std::int64_t frames = 0;        // frames of this capture so far
            bool startKnown = false;        // the render's start PPQ
            double startPpq = 0.0;
            bool musicalFound = false;
            bool havePrevious = false;      // the previous block was playing with a PPQ and a tempo
            double previousPpq = 0.0;
            double previousBpm = 0.0;
            int previousFrames = 0;
            double sampleRate = 48000.0;
            int channels = 2;
        };
        AudioSide audio_;

        std::atomic<std::uint64_t> fifoWaits_{0};
        std::atomic<int> slowWriterMs_{0};

       #if SPOOL_TEST_FEATURES
        bool testRequestStarted_ = false;
        bool holdWriter_ = false;   // mutex_
        bool writerHeld_ = false;   // mutex_
       #endif
    };
}
