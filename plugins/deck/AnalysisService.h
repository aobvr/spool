#pragma once

#include "spool_core/Analysis.h"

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
    // The Deck's key analysis on a worker (DESIGN 9.2, 9.3, 9.6, 9.7; PLAN T3.06):
    //
    //   - A file loaded into the Print panel: analyseFile() (or follow(), which the processor's timer calls with the
    //     panel's file) decodes it with JUCE's readers (WAV, AIFF, FLAC, MP3) a piece at a time, mixed to mono, through
    //     spool::analysis::KeyAnalyzer: the detected key with its runner-up and margin, and the tuning offset. With it
    //     the tempo helpers of 9.6 for naming: the file's tempo metadata, a tempo token in its name, and the exact-loop
    //     candidates from its length. A new file replaces the one being analysed.
    //   - An export capture (T3.05 feeds it): beginCapture(), then pushCapture() with each piece the print writer takes,
    //     then endCapture(). pushCapture() copies the piece, mixed to mono, and queues it: it never waits for the
    //     analysis, only for the queue's mutex, which the worker holds just long enough to swap the queue. If the worker
    //     falls more than kCaptureBacklogSeconds behind, pieces are dropped and counted rather than waited for; the key
    //     is then from the rest. The result is in captureResult() once the worker has analysed what was queued.
    //
    // The detected values are suggestions (9.2): a typed key always wins, and the window can lock a detected one into
    // the state.
    //
    // Threads (6.11). Nothing here is for the audio thread. The one worker is started on first use and joined in the
    // destructor, which stops a file analysis within one piece (milliseconds). Capture pieces are analysed between the
    // pieces of a file, so a file being analysed does not hold a capture back. The constructor starts nothing and
    // writes nothing (11.4 rule 8). The window learns of results by polling (changeCount(), fileResult()).
    class AnalysisService
    {
    public:
        // Frames decoded and analysed at a time: a few milliseconds of work.
        static constexpr int kPieceFrames = 65536;
        // How far a capture's queue may run ahead of the worker before pieces are dropped.
        static constexpr double kCaptureBacklogSeconds = 60.0;

        struct FileResult
        {
            enum class State
            {
                None,     // nothing asked for this file
                Running,
                Done,     // key.valid says whether a key was found
                Failed,   // message says why
            };

            State state = State::None;
            juce::File file;
            std::uint64_t id = 0;                         // increases with every analysis asked for
            analysis::KeyResult key;                      // the default profile's (EDMA)
            std::optional<double> metadataBpm;            // 9.6 item 2: the acid chunk, ID3 TBPM, FLAC's BPM
            std::optional<double> fileNameBpm;            // 9.6 item 2: "140bpm" in the name
            std::vector<analysis::LoopTempo> loopTempos;  // 9.6 item 3, from the length
            std::uint32_t sampleRate = 0;
            std::int64_t frames = 0;
            juce::String message;
            std::int64_t fileSize = -1;         // the file on disk when its analysis was asked for: a key is for that
            std::int64_t fileModifiedMs = 0;    // file only (keyFor)
        };

        struct CaptureResult
        {
            enum class State
            {
                None,
                Running,  // begun; its pieces are being analysed
                Done,     // ended and analysed
            };

            State state = State::None;
            std::uint64_t id = 0;
            double sampleRate = 0.0;
            analysis::KeyResult key;
            std::int64_t framesQueued = 0;   // frames pushed and kept
            std::int64_t framesDropped = 0;  // frames left out because the worker was kCaptureBacklogSeconds behind
        };

        AnalysisService();
        ~AnalysisService();

        AnalysisService(const AnalysisService&) = delete;
        AnalysisService& operator=(const AnalysisService&) = delete;

        // ---- files (message thread) ----

        // Analyses `file`, replacing any analysis under way.
        void analyseFile(const juce::File& file);

        // The Print panel's file as the processor's timer sees it: starts an analysis when the file is new, or is the
        // same file changed on disk (size or modification time) since its analysis was asked for. Nothing for an
        // empty juce::File. Returns true when it started one.
        bool follow(const juce::File& file);

        [[nodiscard]] FileResult fileResult() const;
        // The result when it is for `file`; otherwise State::None.
        [[nodiscard]] FileResult resultFor(const juce::File& file) const;
        // The detected key of `file`, when its analysis is done, found one, and the file on disk is still the one
        // analysed (the same size and modification time): a file exported over again has no key until it is analysed
        // again, so a print of the new audio is never named with the old key.
        [[nodiscard]] std::optional<analysis::KeyResult> keyFor(const juce::File& file) const;

        // ---- export captures (the print writer's thread, T3.05) ----

        // Starts a capture at a rate; a capture still open is abandoned. Returns its id.
        std::uint64_t beginCapture(double sampleRate);
        // A copy of a piece of captured frames (numChannels pointers; a null one counts as silence). Never waits for the
        // analysis. Ignored when no capture is open.
        void pushCapture(const float* const* channels, int numChannels, int frames);
        // Closes the capture: its result follows once the worker has analysed what was queued.
        void endCapture();
        // Drops the open capture, if any: no result follows.
        void cancelCapture();

        [[nodiscard]] CaptureResult captureResult() const;
        // Waits until capture `id` is Done, at most timeoutMs. True if it is.
        bool waitForCapture(std::uint64_t id, int timeoutMs) const;

        // ---- both ----

        // Waits until nothing is queued or running, at most timeoutMs. For tests.
        bool waitUntilIdle(int timeoutMs) const;
        // Increases whenever a result changes: the window's timer compares it.
        [[nodiscard]] std::uint64_t changeCount() const noexcept { return changes_.load(); }

       #if SPOOL_TEST_FEATURES
        // Holds the worker before its next piece of work while `hold` is true (development builds, for the tests that
        // show pushCapture() does not wait for the analysis).
        void holdWorkerForTest(bool hold);
        // Stops the worker just before it publishes a file's final result while `pause` is true, and says when it is
        // stopped there and how many final results it has passed on (development builds, for the test that a file's
        // result arriving after a later file was asked for leaves the later file's state alone).
        void pauseBeforeFilePublishForTest(bool pause);
        bool waitForFilePublishPauseForTest(int timeoutMs) const;
        [[nodiscard]] std::uint64_t filePublishesForTest() const;
       #endif

    private:
        struct FileRequest
        {
            std::uint64_t id = 0;
            juce::File file;
            std::int64_t size = -1;
            std::int64_t modifiedMs = 0;
        };

        struct CaptureItem
        {
            enum class Kind
            {
                Begin,
                Frames,
                End,
                Cancel,
            };

            Kind kind = Kind::Frames;
            std::uint64_t id = 0;
            double sampleRate = 0.0;
            std::vector<float> mono;
        };

        struct FileJob;

        void ensureThread();  // mutex_ held
        void threadMain();
        void runCaptureItems(std::deque<CaptureItem>& items, std::unique_ptr<analysis::KeyAnalyzer>& capture,
                             std::uint64_t& captureId);
        std::unique_ptr<FileJob> openJob(const FileRequest& request, juce::AudioFormatManager& formats);
        bool runPiece(FileJob& job);  // false when the job is finished (published)
        void failJob(std::unique_ptr<FileJob>& job, const std::optional<FileRequest>& request, const juce::String& message);
        void publishFile(const FileResult& result);
        void touch() noexcept { changes_.fetch_add(1); }

        mutable std::mutex mutex_;
        mutable std::condition_variable wake_;   // work arrived, or the worker went idle
        bool stopping_ = false;
        bool workerIdle_ = true;                 // the worker waits with nothing queued or running
        std::optional<FileRequest> fileRequest_;
        bool fileRunning_ = false;
        FileResult fileResult_;
        std::uint64_t nextId_ = 0;
        juce::File followed_;
        std::int64_t followedSize_ = -1;
        std::int64_t followedModified_ = 0;

        std::deque<CaptureItem> captureItems_;
        std::int64_t captureQueuedFrames_ = 0;   // frames in captureItems_
        bool captureOpen_ = false;
        std::uint64_t captureId_ = 0;
        double captureRate_ = 0.0;
        CaptureResult captureResult_;

        std::thread thread_;
        std::atomic<std::uint64_t> changes_{0};

       #if SPOOL_TEST_FEATURES
        void pauseAtFilePublishForTest();  // the worker, before publishFile() of a final result
        bool held_ = false;
        bool publishPause_ = false;
        bool publishPaused_ = false;
        std::uint64_t filePublishes_ = 0;
       #endif
    };
}
