#include "AnalysisService.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>

namespace spool::deck
{
    namespace
    {
        constexpr std::uint32_t kMaxSampleRate = 768000;

        // WAV, AIFF, FLAC and MP3: the formats the Print panel takes (6.8.2).
        void registerFormats(juce::AudioFormatManager& formats)
        {
            formats.registerFormat(new juce::WavAudioFormat(), true);
            formats.registerFormat(new juce::AiffAudioFormat(), false);
            formats.registerFormat(new juce::FlacAudioFormat(), false);
            formats.registerFormat(new juce::MP3AudioFormat(), false);
        }

        std::filesystem::path toPath(const juce::File& file)
        {
            return std::filesystem::path(file.getFullPathName().toWideCharPointer());
        }
    }

    // The file being analysed, owned by the worker.
    struct AnalysisService::FileJob
    {
        FileResult result;
        std::unique_ptr<juce::AudioFormatReader> reader;
        std::unique_ptr<analysis::KeyAnalyzer> analyzer;
        int channels = 0;
        std::int64_t at = 0;
        std::vector<std::vector<float>> buffers;
        std::vector<float*> pointers;
    };

    AnalysisService::AnalysisService() = default;

    AnalysisService::~AnalysisService()
    {
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            stopping_ = true;
            fileRequest_.reset();
            captureItems_.clear();
            captureOpen_ = false;
        }
        wake_.notify_all();
        if (thread_.joinable())
            thread_.join();
    }

    void AnalysisService::ensureThread()
    {
        if (!thread_.joinable() && !stopping_)
            thread_ = std::thread([this] { threadMain(); });
    }

    // ---- files ----

    void AnalysisService::analyseFile(const juce::File& file)
    {
        const std::int64_t size = file.getSize();
        const std::int64_t modified = file.getLastModificationTime().toMilliseconds();
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            if (stopping_)
                return;
            FileResult running;
            running.state = FileResult::State::Running;
            running.file = file;
            running.id = ++nextId_;
            running.fileSize = size;
            running.fileModifiedMs = modified;
            fileResult_ = running;
            fileRequest_ = FileRequest{running.id, file, size, modified};
            followed_ = file;
            followedSize_ = size;
            followedModified_ = modified;
            workerIdle_ = false;
            ensureThread();
        }
        touch();
        wake_.notify_all();
    }

    bool AnalysisService::follow(const juce::File& file)
    {
        if (file == juce::File())
            return false;
        const std::int64_t size = file.getSize();
        const std::int64_t modified = file.getLastModificationTime().toMilliseconds();
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            if (file == followed_ && size == followedSize_ && modified == followedModified_)
                return false;
        }
        analyseFile(file);
        return true;
    }

    AnalysisService::FileResult AnalysisService::fileResult() const
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        return fileResult_;
    }

    AnalysisService::FileResult AnalysisService::resultFor(const juce::File& file) const
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        if (file != juce::File() && fileResult_.file == file)
            return fileResult_;
        FileResult none;
        none.file = file;
        return none;
    }

    std::optional<analysis::KeyResult> AnalysisService::keyFor(const juce::File& file) const
    {
        const FileResult r = resultFor(file);
        if (r.state != FileResult::State::Done || !r.key.valid)
            return std::nullopt;
        // The key is for the file as it was analysed; one exported over it since waits for its own analysis.
        if (file.getSize() != r.fileSize || file.getLastModificationTime().toMilliseconds() != r.fileModifiedMs)
            return std::nullopt;
        return r.key;
    }

    void AnalysisService::publishFile(const FileResult& result)
    {
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            if (fileResult_.id != result.id)
                return;  // a later file replaced it
            fileResult_ = result;
        }
        touch();
        wake_.notify_all();
    }

    std::unique_ptr<AnalysisService::FileJob> AnalysisService::openJob(const FileRequest& request, juce::AudioFormatManager& formats)
    {
        auto job = std::make_unique<FileJob>();
        FileResult& r = job->result;
        r.state = FileResult::State::Failed;
        r.file = request.file;
        r.id = request.id;
        r.fileSize = request.size;
        r.fileModifiedMs = request.modifiedMs;

        if (!request.file.existsAsFile())
        {
            r.message = "the file does not exist";
            publishFile(r);
            return nullptr;
        }
        job->reader.reset(formats.createReaderFor(request.file));
        if (job->reader == nullptr)
        {
            r.message = "not a WAV, AIFF, FLAC or MP3 file that can be read";
            publishFile(r);
            return nullptr;
        }
        const double rate = job->reader->sampleRate;
        const double whole = std::round(rate);
        job->channels = static_cast<int>(job->reader->numChannels);
        if (!(whole >= 1.0 && whole <= kMaxSampleRate) || std::abs(rate - whole) > 1e-6)
            r.message = "unsupported sample rate: " + juce::String(rate) + " Hz";
        else if (job->channels < 1)
            r.message = "the file has no channels";
        else if (job->reader->lengthInSamples <= 0)
            r.message = "the file has no audio";
        if (r.message.isNotEmpty())
        {
            publishFile(r);
            return nullptr;
        }

        r.state = FileResult::State::Running;
        r.sampleRate = static_cast<std::uint32_t>(whole);
        r.frames = job->reader->lengthInSamples;
        // 9.6: the tempo helpers need no audio.
        r.metadataBpm = analysis::tempoMetadata(toPath(request.file));
        r.fileNameBpm = analysis::fileNameTempo(request.file.getFileName().toStdString());
        r.loopTempos = analysis::loopTempos(r.frames, whole);

        job->analyzer = std::make_unique<analysis::KeyAnalyzer>(whole);
        job->buffers.assign(static_cast<std::size_t>(job->channels), std::vector<float>(static_cast<std::size_t>(kPieceFrames)));
        for (auto& b : job->buffers)
            job->pointers.push_back(b.data());
        return job;
    }

    bool AnalysisService::runPiece(FileJob& job)
    {
        FileResult& r = job.result;
        const int count = static_cast<int>(std::min<std::int64_t>(kPieceFrames, r.frames - job.at));
        if (count > 0)
        {
            if (!job.reader->read(job.pointers.data(), job.channels, job.at, count))
            {
                r.state = FileResult::State::Failed;
                r.message = "the file could not be decoded at frame " + juce::String(job.at);
                publishFile(r);
                return false;
            }
            job.analyzer->push(job.pointers.data(), job.channels, static_cast<std::size_t>(count));
            job.at += count;
        }
        if (job.at < r.frames)
            return true;
        r.key = job.analyzer->result();
        r.state = FileResult::State::Done;
       #if SPOOL_TEST_FEATURES
        pauseAtFilePublishForTest();
       #endif
        publishFile(r);
       #if SPOOL_TEST_FEATURES
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            ++filePublishes_;
        }
        wake_.notify_all();
       #endif
        return false;
    }

    // ---- export captures ----

    std::uint64_t AnalysisService::beginCapture(double sampleRate)
    {
        std::uint64_t id = 0;
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            if (stopping_)
                return 0;
            if (captureOpen_)
                captureItems_.push_back({CaptureItem::Kind::Cancel, captureId_, 0.0, {}});
            id = ++nextId_;
            captureOpen_ = true;
            captureId_ = id;
            captureRate_ = std::isfinite(sampleRate) && sampleRate > 0.0 ? sampleRate : 48000.0;
            captureItems_.push_back({CaptureItem::Kind::Begin, id, captureRate_, {}});
            captureResult_ = {};
            captureResult_.state = CaptureResult::State::Running;
            captureResult_.id = id;
            captureResult_.sampleRate = captureRate_;
            workerIdle_ = false;
            ensureThread();
        }
        touch();
        wake_.notify_all();
        return id;
    }

    void AnalysisService::pushCapture(const float* const* channels, int numChannels, int frames)
    {
        if (frames <= 0)
            return;
        // The copy, mixed to mono as the analysis mixes a file, is made before the lock is taken.
        std::vector<float> mono(static_cast<std::size_t>(frames));
        analysis::mixToMono(channels, numChannels, mono.size(), mono.data());
        bool queued = false;
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            if (!captureOpen_ || stopping_)
                return;
            const auto backlog = static_cast<std::int64_t>(kCaptureBacklogSeconds * captureRate_);
            if (captureQueuedFrames_ + frames > backlog)
            {
                captureResult_.framesDropped += frames;
            }
            else
            {
                captureItems_.push_back({CaptureItem::Kind::Frames, captureId_, 0.0, std::move(mono)});
                captureQueuedFrames_ += frames;
                captureResult_.framesQueued += frames;
                workerIdle_ = false;
                queued = true;
            }
        }
        if (queued)
            wake_.notify_all();
    }

    void AnalysisService::endCapture()
    {
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            if (!captureOpen_ || stopping_)
                return;
            captureOpen_ = false;
            captureItems_.push_back({CaptureItem::Kind::End, captureId_, 0.0, {}});
            workerIdle_ = false;
        }
        wake_.notify_all();
    }

    void AnalysisService::cancelCapture()
    {
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            if (!captureOpen_ || stopping_)
                return;
            captureOpen_ = false;
            captureItems_.push_back({CaptureItem::Kind::Cancel, captureId_, 0.0, {}});
            captureResult_ = {};
            workerIdle_ = false;
        }
        touch();
        wake_.notify_all();
    }

    AnalysisService::CaptureResult AnalysisService::captureResult() const
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        return captureResult_;
    }

    bool AnalysisService::waitForCapture(std::uint64_t id, int timeoutMs) const
    {
        std::unique_lock<std::mutex> lock(mutex_);
        wake_.wait_for(lock, std::chrono::milliseconds(std::max(0, timeoutMs)), [this, id] {
            return stopping_ || captureResult_.id != id || captureResult_.state == CaptureResult::State::Done;
        });
        return captureResult_.id == id && captureResult_.state == CaptureResult::State::Done;
    }

    // ---- the worker ----

    bool AnalysisService::waitUntilIdle(int timeoutMs) const
    {
        std::unique_lock<std::mutex> lock(mutex_);
        return wake_.wait_for(lock, std::chrono::milliseconds(std::max(0, timeoutMs)),
                              [this] { return workerIdle_ && captureItems_.empty() && !fileRequest_.has_value(); });
    }

   #if SPOOL_TEST_FEATURES
    void AnalysisService::holdWorkerForTest(bool hold)
    {
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            held_ = hold;
        }
        wake_.notify_all();
    }

    void AnalysisService::pauseBeforeFilePublishForTest(bool pause)
    {
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            publishPause_ = pause;
        }
        wake_.notify_all();
    }

    bool AnalysisService::waitForFilePublishPauseForTest(int timeoutMs) const
    {
        std::unique_lock<std::mutex> lock(mutex_);
        return wake_.wait_for(lock, std::chrono::milliseconds(timeoutMs), [this] { return publishPaused_; });
    }

    std::uint64_t AnalysisService::filePublishesForTest() const
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        return filePublishes_;
    }

    void AnalysisService::pauseAtFilePublishForTest()
    {
        std::unique_lock<std::mutex> lock(mutex_);
        if (!publishPause_)
            return;
        publishPaused_ = true;
        wake_.notify_all();
        wake_.wait(lock, [this] { return !publishPause_ || stopping_; });
        publishPaused_ = false;
    }
   #endif

    void AnalysisService::threadMain()
    {
        juce::Thread::setCurrentThreadName("Spool analysis");
        juce::AudioFormatManager formats;
        registerFormats(formats);

        std::unique_ptr<FileJob> job;
        std::unique_ptr<analysis::KeyAnalyzer> capture;
        std::uint64_t captureId = 0;

        for (;;)
        {
            std::deque<CaptureItem> items;
            std::optional<FileRequest> request;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                const auto ready = [&] {
                    if (stopping_)
                        return true;
                   #if SPOOL_TEST_FEATURES
                    if (held_)
                        return false;
                   #endif
                    return !captureItems_.empty() || fileRequest_.has_value() || job != nullptr;
                };
                if (!ready())
                {
                    workerIdle_ = captureItems_.empty() && !fileRequest_.has_value() && job == nullptr;
                    wake_.notify_all();
                    wake_.wait(lock, ready);
                }
                if (stopping_)
                    return;
                workerIdle_ = false;
                items.swap(captureItems_);
                captureQueuedFrames_ = 0;
                request = std::move(fileRequest_);
                fileRequest_.reset();
            }

            // A capture's pieces first, so a file being analysed never holds an export capture back. Nothing thrown here
            // may end the worker: the capture then ends without a key.
            try
            {
                runCaptureItems(items, capture, captureId);
            }
            catch (...)
            {
                capture.reset();
                {
                    const std::lock_guard<std::mutex> lock(mutex_);
                    if (captureResult_.id == captureId && captureResult_.state == CaptureResult::State::Running)
                        captureResult_.state = CaptureResult::State::Done;
                }
                touch();
                wake_.notify_all();
            }

            // Then one piece of the file; a new file replaces the one under way. Nothing thrown here may end the
            // worker: the file fails with the reason instead.
            try
            {
                if (request.has_value())
                    job = openJob(*request, formats);
                if (job != nullptr && !runPiece(*job))
                    job.reset();
            }
            catch (const std::exception& e)
            {
                failJob(job, request, juce::String("unexpected error: ") + e.what());
            }
            catch (...)
            {
                failJob(job, request, "unexpected error");
            }
        }
    }

    void AnalysisService::runCaptureItems(std::deque<CaptureItem>& items, std::unique_ptr<analysis::KeyAnalyzer>& capture,
                                          std::uint64_t& captureId)
    {
        for (CaptureItem& item : items)
        {
            switch (item.kind)
            {
            case CaptureItem::Kind::Begin:
                captureId = item.id;
                capture = std::make_unique<analysis::KeyAnalyzer>(item.sampleRate);
                break;
            case CaptureItem::Kind::Frames:
                if (capture != nullptr && item.id == captureId)
                    capture->push(std::span<const float>(item.mono));
                break;
            case CaptureItem::Kind::End:
                if (capture != nullptr && item.id == captureId)
                {
                    const analysis::KeyResult key = capture->result();
                    capture.reset();
                    {
                        const std::lock_guard<std::mutex> lock(mutex_);
                        if (captureResult_.id == item.id)
                        {
                            captureResult_.key = key;
                            captureResult_.state = CaptureResult::State::Done;
                        }
                    }
                    touch();
                    wake_.notify_all();
                }
                break;
            case CaptureItem::Kind::Cancel:
                if (item.id == captureId)
                    capture.reset();
                break;
            }
        }
    }

    void AnalysisService::failJob(std::unique_ptr<FileJob>& job, const std::optional<FileRequest>& request, const juce::String& message)
    {
        // The newest file is the one that failed: a request taken this round, else the job under way.
        FileResult failed;
        if (job != nullptr && (!request.has_value() || job->result.id == request->id))
            failed = job->result;
        else if (request.has_value())
        {
            failed.file = request->file;
            failed.id = request->id;
        }
        else
            return;
        failed.state = FileResult::State::Failed;
        failed.message = message;
        job.reset();
        publishFile(failed);
    }
}
