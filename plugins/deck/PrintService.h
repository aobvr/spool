#pragma once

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
    // The Deck's Print service (DESIGN 6.8.1, 6.8.2, 6.8.5, 6.12), MS1's file print:
    //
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
    // Threads (6.11). Every call comes from the message thread (the window, the processor's message-thread code);
    // the audio thread never touches the service in MS1. The one worker, the print thread, is started on first use
    // and joined in the destructor. Destroying the service mid-print stops the job within one piece of audio (a few
    // milliseconds) and leaves its .partial.wav, as a crash would: it is listed as incomplete at the next load. The
    // window learns of progress by polling (changeCount(), progress()); nothing is posted to the message thread.
    //
    // The constructor writes nothing and starts nothing (11.4 rule 8: scanners create plugins only to read them).
    class PrintService
    {
    public:
        struct Config
        {
            juce::File settingsFile = common::SettingsStore::defaultFile();
            juce::String settingsMutexName = common::SettingsStore::kMutexName;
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
            juce::File file;                    // the print (Done), or its partial (Cancelled with the partial kept)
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

        explicit PrintService(Config config = {});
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

        // Increases whenever the source, the results or the progress change: the window's 30 Hz timer compares it.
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

        common::SettingsStore settings_;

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
        std::thread thread_;         // the print thread: started on first use, joined in the destructor

        std::atomic<bool> cancel_{false};       // the running job stops at its next piece
        std::atomic<bool> keepPartial_{false};  // destruction: the partial stays, as after a crash
        std::atomic<std::uint64_t> changes_{0};

       #if SPOOL_TEST_FEATURES
        bool testRequestStarted_ = false;
       #endif
    };
}
