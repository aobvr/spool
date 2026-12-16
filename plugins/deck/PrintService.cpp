#include "PrintService.h"

#include "spool_core/TruePeak.h"
#include "spool_core/Units.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <limits>

#if JUCE_WINDOWS
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include "common/Log.h"

#include <atomic>
#include <cerrno>
#include <string>

#include <dispatch/dispatch.h>
#include <fcntl.h>
#include <unistd.h>
#endif

namespace spool::deck
{
    namespace
    {
        // Frames decoded and resampled at a time: about a millisecond of work, so a cancel is answered within
        // milliseconds.
        constexpr int kPieceFrames = 65536;
        constexpr std::uint32_t kMaxSampleRate = 768000;

        // WAV, AIFF, FLAC and MP3 (6.8.2), and nothing else.
        void registerFormats(juce::AudioFormatManager& formats)
        {
            formats.registerFormat(new juce::WavAudioFormat(), true);
            formats.registerFormat(new juce::AiffAudioFormat(), false);
            formats.registerFormat(new juce::FlacAudioFormat(), false);
            formats.registerFormat(new juce::MP3AudioFormat(), false);
        }

#if JUCE_WINDOWS
        std::filesystem::path toPath(const juce::File& file)
        {
            return std::filesystem::path(file.getFullPathName().toWideCharPointer());
        }

        juce::File toFile(const std::filesystem::path& path)
        {
            return juce::File(juce::String(path.wstring().c_str()));
        }
#else
        // Paths are UTF-8 bytes off Windows: no wide strings, no locale.
        std::filesystem::path toPath(const juce::File& file)
        {
            return print::pathFromUtf8(file.getFullPathName().toStdString());
        }

        juce::File toFile(const std::filesystem::path& path)
        {
            return juce::File(juce::String::fromUTF8(print::utf8FromPath(path).c_str()));
        }
#endif

        // The capture's two auto-reset events: set from the audio thread (no lock, no allocation), waited on with a
        // timeout. A Win32 event on Windows; on macOS a dispatch semaphore, whose signal is an atomic increment that
        // only enters the kernel to wake a waiter. A semaphore counts every signal where the event keeps at most one,
        // so a waiter can wake once more than it needs to; the loops that wait check their state again anyway.
        void* makeEvent()
        {
#if JUCE_WINDOWS
            return CreateEventW(nullptr, FALSE, FALSE, nullptr);
#else
            return dispatch_semaphore_create(0);
#endif
        }

        void setEvent(void* event) noexcept
        {
#if JUCE_WINDOWS
            SetEvent(static_cast<HANDLE>(event));
#else
            dispatch_semaphore_signal(static_cast<dispatch_semaphore_t>(event));
#endif
        }

        void waitEvent(void* event, int milliseconds) noexcept
        {
#if JUCE_WINDOWS
            WaitForSingleObject(static_cast<HANDLE>(event), static_cast<DWORD>(milliseconds));
#else
            // NSEC_PER_MSEC is unsigned; dispatch_time takes a signed delta.
            const std::int64_t nanoseconds =
                static_cast<std::int64_t>(milliseconds) * static_cast<std::int64_t>(NSEC_PER_MSEC);
            dispatch_semaphore_wait(static_cast<dispatch_semaphore_t>(event), dispatch_time(DISPATCH_TIME_NOW, nanoseconds));
#endif
        }

        void closeEvent(void* event) noexcept
        {
#if JUCE_WINDOWS
            CloseHandle(static_cast<HANDLE>(event));
#else
            dispatch_release(static_cast<dispatch_semaphore_t>(event));
#endif
        }

        print::LocalTime localTimeNow()
        {
            const auto now = juce::Time::getCurrentTime();
            return {now.getYear(), now.getMonth() + 1, now.getDayOfMonth(), now.getHours(), now.getMinutes()};
        }

        juce::String tenthsText(int tenths)
        {
            return juce::String(tenths / 10) + "." + juce::String(tenths % 10);
        }

        juce::String dbfsText(double linear)
        {
            if (!(linear > 0.0))
                return "-inf dBFS";
            const double db = 20.0 * std::log10(linear);
            return (db > 0.0 ? "+" : "") + juce::String(db, 1) + " dBFS";
        }

        bool isMp3(const juce::File& file)
        {
            return file.hasFileExtension("mp3");
        }

        // Reads a whole source through a resampler into a sink, a piece at a time.
        enum class StreamOutcome
        {
            Done,
            Cancelled,
            OpenError,
            Changed,
            ReadError,
            WriteError,
        };

        juce::String describe(StreamOutcome outcome)
        {
            switch (outcome)
            {
            case StreamOutcome::OpenError: return "the file could not be opened again";
            case StreamOutcome::Changed: return "the file has changed since it was loaded: load it again";
            case StreamOutcome::ReadError: return "the file could not be decoded";
            default: return {};
            }
        }

        // ---- the export capture's helpers ----

#if JUCE_WINDOWS
        // An absolute path with the \\?\ prefix, so paths longer than MAX_PATH work (as PrintFile does).
        std::wstring win32Path(const std::filesystem::path& path)
        {
            std::error_code ec;
            std::filesystem::path full = std::filesystem::absolute(path, ec);
            if (ec)
                full = path;
            std::wstring w = full.lexically_normal().native();
            std::replace(w.begin(), w.end(), L'/', L'\\');
            if (w.rfind(L"\\\\?\\", 0) == 0)
                return w;
            if (w.rfind(L"\\\\", 0) == 0)
                return L"\\\\?\\UNC\\" + w.substr(2);
            return L"\\\\?\\" + w;
        }
#endif

        void put16(unsigned char* p, std::uint32_t v)
        {
            p[0] = static_cast<unsigned char>(v);
            p[1] = static_cast<unsigned char>(v >> 8);
        }

        void put32(unsigned char* p, std::uint32_t v)
        {
            for (int i = 0; i < 4; ++i)
                p[i] = static_cast<unsigned char>(v >> (8 * i));
        }

        // The capture's stream: the resample as 32-bit float in <stem>.partial.wav, appended as it comes and read back
        // when the print is written (6.8.3). Its header keeps placeholder sizes, as PrintFile's partials do, so a crash
        // leaves a partial the Print panel lists as incomplete (6.8.1). The header is PrintFile's float header: 58 bytes,
        // WAVE_FORMAT_IEEE_FLOAT with an 18-byte fmt chunk and a fact chunk.
        class StreamFile final : public print::FrameSink
        {
        public:
            static constexpr std::uint32_t kHeaderBytes = 58;

            ~StreamFile() override { remove(); }

            bool open(const std::filesystem::path& folder, const std::string& stemUtf8, std::uint32_t rate, int channels)
            {
                channels_ = channels;
                frameBytes_ = static_cast<std::size_t>(4 * channels);
                for (int n = 1; n <= print::PrintFile::kMaxCounter; ++n)
                {
                    const std::filesystem::path path = print::partialName(folder, stemUtf8, n);
#if JUCE_WINDOWS
                    const HANDLE h = CreateFileW(win32Path(path).c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                                                 CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
                    if (h != INVALID_HANDLE_VALUE)
                    {
                        handle_ = h;
                        path_ = path;
                        break;
                    }
                    const DWORD e = GetLastError();
                    if (e != ERROR_FILE_EXISTS && e != ERROR_ALREADY_EXISTS)
                    {
                        error = "could not create " + print::utf8FromPath(path) + " (error " + std::to_string(e) + ")";
                        return false;
                    }
#else
                    // O_EXCL: only a file that does not exist yet.
                    int fd = -1;
                    do
                        fd = ::open(path.c_str(), O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
                    while (fd < 0 && errno == EINTR);
                    if (fd >= 0)
                    {
                        fd_ = fd;
                        path_ = path;
                        break;
                    }
                    const int e = errno;
                    if (e != EEXIST)
                    {
                        error = "could not create " + print::utf8FromPath(path) + " (errno " + std::to_string(e) + ")";
                        return false;
                    }
#endif
                }
                if (!isOpen())
                {
                    error = "no free name for " + stemUtf8;
                    return false;
                }
                unsigned char header[kHeaderBytes] = {};
                const auto blockAlign = static_cast<std::uint32_t>(frameBytes_);
                std::memcpy(header, "RIFF", 4);
                std::memcpy(header + 8, "WAVE", 4);
                std::memcpy(header + 12, "fmt ", 4);
                put32(header + 16, 18);
                put16(header + 20, 3);  // WAVE_FORMAT_IEEE_FLOAT
                put16(header + 22, static_cast<std::uint32_t>(channels));
                put32(header + 24, rate);
                put32(header + 28, rate * blockAlign);
                put16(header + 32, blockAlign);
                put16(header + 34, 32);
                put16(header + 36, 0);  // cbSize
                std::memcpy(header + 38, "fact", 4);
                put32(header + 42, 4);
                std::memcpy(header + 50, "data", 4);
                buffer_.resize(std::size_t{1} << 20);
                std::memcpy(buffer_.data(), header, kHeaderBytes);
                fill_ = kHeaderBytes;
                return flush();
            }

            bool write(const float* const* ch, int frames) override
            {
                if (!isOpen())
                    return false;
                for (int n = 0; n < frames; ++n)
                {
                    if (fill_ + frameBytes_ > buffer_.size() && !flush())
                        return false;
                    for (int c = 0; c < channels_; ++c)
                    {
                        std::memcpy(buffer_.data() + fill_, &ch[c][n], 4);
                        fill_ += 4;
                    }
                }
                frames_ += frames;
                return true;
            }

            // The buffered bytes to the end of the file.
            bool flush()
            {
                if (!isOpen())
                    return false;
#if !JUCE_WINDOWS
                // Appended at the end the file has grown to; read() uses pread, which leaves no file position to restore.
                std::size_t at = 0;
                while (at < fill_)
                {
                    const auto chunk = std::min<std::size_t>(fill_ - at, std::size_t{1} << 30);
                    const ssize_t wrote = ::pwrite(fd_, buffer_.data() + at, chunk, static_cast<off_t>(end_));
                    if (wrote < 0 && errno == EINTR)
                        continue;
                    if (wrote <= 0)
                        return fail("could not write the capture's stream");
                    at += static_cast<std::size_t>(wrote);
                    end_ += static_cast<std::uint64_t>(wrote);
                }
                fill_ = 0;
                return true;
#else
                LARGE_INTEGER zero{};
                if (!SetFilePointerEx(handle_, zero, nullptr, FILE_END))
                    return fail("could not seek");
                std::size_t at = 0;
                while (at < fill_)
                {
                    DWORD wrote = 0;
                    const auto chunk = static_cast<DWORD>(std::min<std::size_t>(fill_ - at, std::size_t{1} << 30));
                    if (!WriteFile(handle_, buffer_.data() + at, chunk, &wrote, nullptr) || wrote == 0)
                        return fail("could not write the capture's stream");
                    at += wrote;
                }
                fill_ = 0;
                return true;
#endif
            }

            // Frames [from, from + count) of what was flushed, one array per channel.
            bool read(std::int64_t from, int count, float* const* out)
            {
                if (!isOpen() || count <= 0)
                    return count == 0;
#if !JUCE_WINDOWS
                const std::uint64_t offset = kHeaderBytes + static_cast<std::uint64_t>(from) * frameBytes_;
                readBuffer_.resize(static_cast<std::size_t>(count) * frameBytes_);
                std::size_t got = 0;
                while (got < readBuffer_.size())
                {
                    const ssize_t read = ::pread(fd_, readBuffer_.data() + got, readBuffer_.size() - got,
                                                 static_cast<off_t>(offset + got));
                    if (read < 0 && errno == EINTR)
                        continue;
                    if (read <= 0)
                        return fail("could not read the capture's stream back");
                    got += static_cast<std::size_t>(read);
                }
#else
                LARGE_INTEGER at{};
                at.QuadPart = static_cast<LONGLONG>(kHeaderBytes + static_cast<std::uint64_t>(from) * frameBytes_);
                if (!SetFilePointerEx(handle_, at, nullptr, FILE_BEGIN))
                    return fail("could not seek");
                readBuffer_.resize(static_cast<std::size_t>(count) * frameBytes_);
                std::size_t got = 0;
                while (got < readBuffer_.size())
                {
                    DWORD read = 0;
                    if (!ReadFile(handle_, readBuffer_.data() + got, static_cast<DWORD>(readBuffer_.size() - got), &read, nullptr)
                        || read == 0)
                        return fail("could not read the capture's stream back");
                    got += read;
                }
#endif
                const unsigned char* p = readBuffer_.data();
                for (int n = 0; n < count; ++n)
                    for (int c = 0; c < channels_; ++c)
                    {
                        std::memcpy(&out[c][n], p, 4);
                        p += 4;
                    }
                return true;
            }

            // Closes the file and deletes it.
            void remove()
            {
#if JUCE_WINDOWS
                if (handle_ != INVALID_HANDLE_VALUE)
                {
                    CloseHandle(handle_);
                    handle_ = INVALID_HANDLE_VALUE;
                    DeleteFileW(win32Path(path_).c_str());
                }
#else
                if (fd_ >= 0)
                {
                    ::close(fd_);
                    fd_ = -1;
                    ::unlink(path_.c_str());
                }
#endif
            }

#if JUCE_WINDOWS
            [[nodiscard]] bool isOpen() const noexcept { return handle_ != INVALID_HANDLE_VALUE; }
#else
            [[nodiscard]] bool isOpen() const noexcept { return fd_ >= 0; }
#endif
            [[nodiscard]] std::int64_t frames() const noexcept { return frames_; }
            [[nodiscard]] const std::filesystem::path& path() const noexcept { return path_; }

            std::string error;

        private:
            bool fail(const char* what)
            {
#if JUCE_WINDOWS
                if (error.empty())
                    error = std::string(what) + " (" + print::utf8FromPath(path_) + ", error " + std::to_string(GetLastError()) + ")";
#else
                if (error.empty())
                    error = std::string(what) + " (" + print::utf8FromPath(path_) + ", errno " + std::to_string(errno) + ")";
#endif
                return false;
            }

#if JUCE_WINDOWS
            HANDLE handle_ = INVALID_HANDLE_VALUE;
#else
            int fd_ = -1;
            std::uint64_t end_ = 0;  // the file's length: where the next flush writes
#endif
            std::filesystem::path path_;
            int channels_ = 2;
            std::size_t frameBytes_ = 8;
            std::vector<unsigned char> buffer_;
            std::vector<unsigned char> readBuffer_;
            std::size_t fill_ = 0;
            std::int64_t frames_ = 0;
        };

        // A sink that keeps what it is given (the resample's tail, a few thousand frames at most).
        class MemorySink final : public print::FrameSink
        {
        public:
            explicit MemorySink(int channels) : out(static_cast<std::size_t>(channels)) {}

            bool write(const float* const* ch, int frames) override
            {
                for (std::size_t c = 0; c < out.size(); ++c)
                    out[c].insert(out[c].end(), ch[c], ch[c] + frames);
                return true;
            }

            [[nodiscard]] int frames() const noexcept { return out.empty() ? 0 : static_cast<int>(out[0].size()); }

            std::vector<std::vector<float>> out;
        };

        juce::String secondsText(double seconds)
        {
            return juce::String(seconds, seconds < 10.0 ? 2 : 1);
        }

        juce::String barText(double bar)
        {
            return juce::String(static_cast<juce::int64>(std::floor(bar)));
        }
    }

    // ---- the capture FIFO (6.8.3 step 3): one writer (the audio thread), one reader (the capture writer) ----

    struct PrintService::CaptureFifo
    {
        CaptureFifo(int capacity, double rate) : fifo(capacity), sampleRate(rate)
        {
            for (auto& d : data)
                d.assign(static_cast<std::size_t>(capacity), 0.0f);
        }

        juce::AbstractFifo fifo;
        std::vector<float> data[2];
        double sampleRate;
    };

    // ---- one capture, on the writer's thread ----

    class PrintService::CaptureJob
    {
    public:
        struct AudioFacts
        {
            std::int64_t missing = 0;
            int jumps = 0;
            double firstJumpBar = 0.0;
            std::int64_t dropped = 0;
            double speedMovedBar = 0.0;
            std::int64_t firstPlaying = -1;
            std::int64_t musicalStart = -1;  // source 2's answer, for comparison with source 1
        };

        CaptureJob(PrintService& service, const CaptureStart& start, const ExportSetup& setup,
                   std::optional<FormatChoice> choice, const juce::File& defaultFolder)
            : service_(service), start_(start), setup_(setup), choice_(choice),
              rate_(static_cast<std::uint32_t>(std::llround(start.sampleRate))), channels_(start.channels == 1 ? 1 : 2),
              time_(localTimeNow())
        {
            const juce::File root = setup_.folder == juce::File() ? defaultFolder : setup_.folder;
            folder_ = root.getChildFile(juce::String::fromUTF8(print::safeName(setup_.project.toStdString()).c_str()));
            result_.status = ExportResult::Status::Capturing;
            result_.render = start_.render;
            result_.cents = start_.speedCents;
            result_.ratio = units::ratioFromCents(start_.speedCents);
            result_.sampleRate = rate_;
            result_.channels = channels_;
            if (print::checkRate(result_.ratio) != print::RateCheck::Ok)
            {
                // The processor checks the speed first; a rate the print cannot take is skipped here too.
                skipped_ = true;
                result_.status = ExportResult::Status::Skipped;
                result_.message = "out of range: prints take -2400 to +2400 c";
            }
            if (start_.presentationLatency >= 0)
                decideHead(HeadSource::PresentationLatency, start_.presentationLatency);
            if (!skipped_ && service_.analysis_ != nullptr)
                result_.analysisId = service_.analysis_->beginCapture(start_.sampleRate);
            publish();
        }

        // Frames taken from the FIFO, in order.
        void take(const float* const* ch, int frames)
        {
            if (frames <= 0)
                return;
            if (provisional_)
                reopen();
            for (int c = 0; c < channels_; ++c)
                held_[c].insert(held_[c].end(), ch[c], ch[c] + frames);
            captured_ += frames;
            framesSinceWrite_ += frames;
            advance();
        }

        // kIdleSeconds without frames while the render is open: the print so far, provisionally (step 6).
        void idle()
        {
            if (provisional_ || failed_ || skipped_ || !stream_ || framesSinceWrite_ == 0)
                return;
            if (writePrint(true))
                framesSinceWrite_ = 0;
        }

        // The render ended (or the Deck is going away): what is held, then the print.
        void finish(const AudioFacts& facts, bool cutShort)
        {
            facts_ = facts;
            if (!headDecided_)
            {
                decideHead(HeadSource::None, 0);
                advance();
            }
            if (skipped_ || failed_)
            {
                cancelAnalysis();
                publish();
                return;
            }
            if (!stream_)
            {
                // Under 10 s after the head: a bounce of a clip or a pattern (step 1). Nothing was written.
                skipped_ = true;
                cancelAnalysis();
                result_.status = ExportResult::Status::Skipped;
                result_.sourceFrames = printableHeld();
                result_.message = "short render skipped";
                publish();
                return;
            }
            cutShort_ = cutShort;
            if (service_.analysis_ != nullptr && result_.analysisId != 0)
                service_.analysis_->endCapture();
            if (provisional_ && framesSinceWrite_ == 0)
            {
                // The provisional print is the whole render: it stays as it is.
                provisional_ = false;
                stream_->remove();
                stream_.reset();
                result_.provisional = false;
                applyLengthCheck();
                publish();
                return;
            }
            if (provisional_)
                reopen();
            writePrint(false);
            stream_.reset();
        }

        [[nodiscard]] const ExportResult& result() const noexcept { return result_; }

    private:
        void decideHead(HeadSource source, std::int64_t frames)
        {
            headDecided_ = true;
            result_.head = source;
            result_.headFrames = std::max<std::int64_t>(0, frames);
        }

        std::int64_t heldFrames() const noexcept
        {
            return static_cast<std::int64_t>(held_[0].size()) - heldOffset_;
        }

        // Frames held after the head (what the print takes, once 10 s of it have come).
        std::int64_t printableHeld() const noexcept
        {
            const std::int64_t first = captured_ - heldFrames();  // the capture frame of the first held frame
            return std::max<std::int64_t>(0, captured_ - std::max(first, result_.headFrames));
        }

        void advance()
        {
            if (skipped_ || failed_)
            {
                dropHeld();
                return;
            }
            if (!headDecided_)
            {
                const std::int64_t found = service_.musicalStart_.load(std::memory_order_acquire);
                if (found >= 0)
                    decideHead(HeadSource::Ppq, found);
                else if (heldFrames() > static_cast<std::int64_t>(kHoldHeadSeconds * rate_))
                    decideHead(HeadSource::None, 0);
                else
                    return;
            }

            // The head is dropped (step 5).
            const std::int64_t first = captured_ - heldFrames();
            if (first < result_.headFrames)
                heldOffset_ += static_cast<std::size_t>(std::min<std::int64_t>(result_.headFrames - first, heldFrames()));

            if (!stream_)
            {
                // Nothing is written before 10 s of the render have come (a short render is skipped, step 1).
                if (heldFrames() < static_cast<std::int64_t>(kShortRenderSeconds * rate_))
                    return;
                if (!openStream())
                    return;
            }
            feed();
        }

        bool openStream()
        {
            if (!folder_.isDirectory() && !folder_.createDirectory().wasOk())
                return fail("could not create the folder " + folder_.getFullPathName());
            print::NameFields fields = nameFields();
            stream_ = std::make_unique<StreamFile>();
            if (!stream_->open(toPath(folder_), print::fileStem(fields), rate_, channels_))
            {
                const juce::String why = juce::String::fromUTF8(stream_->error.c_str());
                stream_.reset();
                return fail(why);
            }
            resampler_ = std::make_unique<print::Resampler>(result_.ratio, channels_);
            return true;
        }

        // The held frames after the head into the resample (and the key analysis, 9.7).
        void feed()
        {
            const std::int64_t count = heldFrames();
            if (count <= 0)
                return;
            const float* from[2] = {held_[0].data() + heldOffset_, held_[channels_ - 1].data() + heldOffset_};
            for (std::int64_t at = 0; at < count; at += kPieceFrames)
            {
                const int n = static_cast<int>(std::min<std::int64_t>(kPieceFrames, count - at));
                const float* piece[2] = {from[0] + at, from[1] + at};
                if (!resampler_->push(piece, n, *stream_))
                {
                    fail(juce::String::fromUTF8(stream_->error.c_str()));
                    break;
                }
                if (service_.analysis_ != nullptr && result_.analysisId != 0)
                    service_.analysis_->pushCapture(piece, channels_, n);
                result_.sourceFrames += n;
                service_.writerHeartbeat_.store(wallSeconds(), std::memory_order_relaxed);
            }
            dropHeld();
        }

        void dropHeld()
        {
            for (auto& h : held_)
                h.clear();
            heldOffset_ = 0;
        }

        print::NameFields nameFields() const
        {
            print::NameFields fields;
            fields.project = setup_.project.toStdString();
            fields.time = time_;
            fields.speedCents = start_.speedCents;
            fields.sourceBpm = setup_.sourceBpm.value_or(start_.hostBpm);
            fields.sourceKey = setup_.sourceKey;
            fields.tuningCents = setup_.tuningCents;
            return fields;
        }

        // The print from the stream and the resample's tail (step 6; 6.8.5's format rule from the whole print).
        bool writePrint(bool provisional)
        {
            if (!stream_->flush())
                return fail(juce::String::fromUTF8(stream_->error.c_str()));

            print::Resampler tail = *resampler_;  // the end, as if the render stopped here
            MemorySink tailFrames(channels_);
            tail.finish(tailFrames);

            ExportResult r = result_;
            r.notes.clear();
            print::Int24Decision decision;
            decision.format = print::SampleFormat::Float32;
            const bool askedForInt24 = choice_.has_value() && choice_->format == print::SampleFormat::Int24;
            if (askedForInt24)
                decision = print::decideInt24(tail.maxSample(), tail.minSample(), choice_->overs);
            const std::int64_t frames = stream_->frames() + tailFrames.frames();
            if (!print::fitsInWav(frames, decision.format, channels_))
                return fail("the print would be longer than a WAV file can hold (4 GiB)");

            print::NameFields fields = nameFields();
            fields.trimTenthsDb = decision.format == print::SampleFormat::Int24 ? decision.trimTenthsDb : 0;
            // Without a typed key the capture's own key names the print when its analysis is ready in time (9.7).
            if (!provisional && !fields.sourceKey.has_value() && service_.analysis_ != nullptr && result_.analysisId != 0
                && service_.analysis_->waitForCapture(result_.analysisId, kKeyWaitMs))
            {
                const auto analysed = service_.analysis_->captureResult();
                if (analysed.id == result_.analysisId && analysed.key.valid)
                {
                    fields.sourceKey = analysed.key.best.key;
                    fields.tuningCents = analysed.key.tuning.appliedCents();
                    r.keyInName = true;
                }
            }

            print::PrintFile out;
            if (!out.open(toPath(folder_), print::fileStem(fields), {rate_, channels_, decision.format, decision.gain}))
                return fail(juce::String::fromUTF8(out.error().c_str()));
            std::vector<float> buffers[2];
            for (int c = 0; c < channels_; ++c)
                buffers[c].resize(kPieceFrames);
            float* into[2] = {buffers[0].data(), buffers[channels_ - 1].data()};
            const std::int64_t streamed = stream_->frames();
            for (std::int64_t at = 0; at < streamed; at += kPieceFrames)
            {
                const int n = static_cast<int>(std::min<std::int64_t>(kPieceFrames, streamed - at));
                const float* const piece[2] = {buffers[0].data(), buffers[channels_ - 1].data()};
                if (!stream_->read(at, n, into) || !out.write(piece, n))
                {
                    out.discard();
                    return fail(stream_->error.empty() ? juce::String::fromUTF8(out.error().c_str())
                                                       : juce::String::fromUTF8(stream_->error.c_str()));
                }
                service_.writerHeartbeat_.store(wallSeconds(), std::memory_order_relaxed);
            }
            if (tailFrames.frames() > 0)
            {
                const float* const piece[2] = {tailFrames.out[0].data(), tailFrames.out[static_cast<std::size_t>(channels_ - 1)].data()};
                if (!out.write(piece, tailFrames.frames()))
                {
                    out.discard();
                    return fail(juce::String::fromUTF8(out.error().c_str()));
                }
            }
            if (!out.finish())
                return fail(juce::String::fromUTF8(out.error().c_str()));

            r.file = toFile(out.finalPath());
            r.frames = out.framesWritten();
            r.provisional = provisional;
            r.format = decision.format;
            r.untrimmedPeak = tail.peak();
            r.peak = decision.format == print::SampleFormat::Int24 ? tail.peak() * decision.gain : tail.peak();
            r.trimTenthsDb = fields.trimTenthsDb;
            r.clipDb = decision.clipDb;
            if (!choice_.has_value())
                r.notes.add("the print format was not chosen yet: written as 32-bit float");
            if (const juce::String rule = noteFor(decision, askedForInt24, r.peak); rule.isNotEmpty())
                r.notes.add(rule);
            if (out.clippedSamples() > 0)
                r.notes.add(juce::String(static_cast<juce::int64>(out.clippedSamples())) + " samples did not fit 24 bits");
            result_ = r;
            provisionalFile_ = provisional ? r.file : juce::File();
            provisional_ = provisional;
            if (provisional)
            {
                result_.status = ExportResult::Status::Capturing;
                publish();
                return true;
            }
            stream_->remove();
            applyLengthCheck();
            publish();
            return true;
        }

        // The render goes on after a provisional print: it is written again at the end.
        void reopen()
        {
            if (provisionalFile_ != juce::File())
                provisionalFile_.deleteFile();
            provisionalFile_ = juce::File();
            provisional_ = false;
            result_.provisional = false;
            result_.file = juce::File();
        }

        // Step 6's check, the head and step 7's speed note, at the end.
        void applyLengthCheck()
        {
            result_.missingFrames = facts_.missing;
            result_.droppedFrames = facts_.dropped;
            if (cutShort_)
                result_.notes.add("the Deck was closed during the export: the print ends there");
            if (result_.head == HeadSource::None)
                result_.notes.add("head not trimmed: " + juce::String(facts_.firstPlaying > 0 ? facts_.firstPlaying : 0)
                                  + " samples before the transport played");
            else if (result_.head == HeadSource::PresentationLatency && facts_.musicalStart >= 0
                     && facts_.musicalStart != result_.headFrames)
                result_.notes.add("head: " + juce::String(result_.headFrames) + " samples by FL's latency, "
                                  + juce::String(facts_.musicalStart) + " by the PPQ");
            if (facts_.speedMovedBar > 0.0)
                result_.notes.add("speed moved during the export at bar " + barText(facts_.speedMovedBar) + "; this print is at "
                                  + juce::String(units::formatCents(start_.speedCents)) + " c");
            juce::StringArray missing;
            if (facts_.jumps > 0)
                missing.add(secondsText(std::abs(static_cast<double>(facts_.missing)) / rate_) + " s "
                            + (facts_.missing >= 0 ? "missing" : "repeated") + " at bar " + barText(facts_.firstJumpBar)
                            + (facts_.jumps > 1 ? " (" + juce::String(facts_.jumps) + " jumps in the PPQ)" : " (a jump in the PPQ)"));
            if (facts_.dropped > 0)
                missing.add(juce::String(facts_.dropped) + " frames were not captured (the writer fell behind)");
            if (!missing.isEmpty())
            {
                result_.status = ExportResult::Status::Incomplete;
                result_.message = "PRINT INCOMPLETE: " + missing.joinIntoString("; ");
            }
            else
            {
                result_.status = ExportResult::Status::Done;
            }
        }

        bool fail(const juce::String& message)
        {
            if (!failed_)
            {
                failed_ = true;
                result_.status = ExportResult::Status::Failed;
                result_.message = message;
                result_.provisional = false;
                if (stream_)
                    stream_->remove();
                stream_.reset();
                dropHeld();
                cancelAnalysis();
                publish();
            }
            return false;
        }

        void cancelAnalysis()
        {
            if (service_.analysis_ != nullptr && result_.analysisId != 0)
                service_.analysis_->cancelCapture();
        }

        void publish()
        {
            service_.setExportResult(result_);
        }

        PrintService& service_;
        const CaptureStart start_;
        const ExportSetup setup_;
        const std::optional<FormatChoice> choice_;
        const std::uint32_t rate_;
        const int channels_;
        const print::LocalTime time_;
        juce::File folder_;
        ExportResult result_;
        AudioFacts facts_;

        bool headDecided_ = false;
        bool skipped_ = false;
        bool failed_ = false;
        bool cutShort_ = false;
        std::vector<float> held_[2];
        std::size_t heldOffset_ = 0;
        std::int64_t captured_ = 0;           // frames taken from the FIFO
        std::int64_t framesSinceWrite_ = 0;   // frames taken since the last provisional print
        std::unique_ptr<StreamFile> stream_;
        std::unique_ptr<print::Resampler> resampler_;
        bool provisional_ = false;
        juce::File provisionalFile_;
    };

    PrintService::PrintService(Config config)
        : settings_(std::move(config.settingsFile), std::move(config.settingsMutexName)), analysis_(config.analysis)
    {
    }

    PrintService::~PrintService()
    {
        shutdown();
        for (void* event : {dataEvent_, spaceEvent_})
            if (event != nullptr)
                closeEvent(event);
    }

    void PrintService::shutdown()
    {
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            stopping_ = true;
            finishing_ = true;
            // Queued jobs never start; the one being written is completed (13.4 #12).
            for (const auto& job : queue_)
                if (job.kind == Job::Kind::Print)
                    for (const int index : job.jobIndices)
                        results_[static_cast<std::size_t>(index)].status = PrintResult::Status::Cancelled;
            queue_.clear();
            captureStopping_ = true;
        }
        changed_.notify_all();
        captureChanged_.notify_all();
        signalData();
        if (thread_.joinable())
            thread_.join();
        if (captureThread_.joinable())
            captureThread_.join();
    }

    // ---- the queue and the print thread ----

    void PrintService::enqueue(Job job)
    {
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            if (stopping_)
                return;
            queue_.push_back(std::move(job));
            if (!thread_.joinable())
                thread_ = std::thread([this] { threadMain(); });
        }
        changed_.notify_all();
    }

    void PrintService::threadMain()
    {
        juce::Thread::setCurrentThreadName("Spool print");
        juce::AudioFormatManager formats;
        registerFormats(formats);

        for (;;)
        {
            Job job;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                running_ = false;
                changed_.notify_all();
                changed_.wait(lock, [this] { return stopping_ || !queue_.empty(); });
                if (stopping_)
                    return;
                job = std::move(queue_.front());
                queue_.pop_front();
                running_ = true;
                runningPrint_ = job.kind == Job::Kind::Print;
                cancel_ = false;
            }

            try
            {
                switch (job.kind)
                {
                case Job::Kind::Load:
                    runLoad(job, formats);
                    break;
                case Job::Kind::Print:
                    runPrint(job, formats);
                    break;
                case Job::Kind::WriteResult:
                    writeResult(job.file);
                    break;
                }
            }
            catch (const std::exception& e)
            {
                failUnfinished(job, juce::String("unexpected error: ") + e.what());
            }
            catch (...)
            {
                failUnfinished(job, "unexpected error");
            }

            {
                const std::lock_guard<std::mutex> lock(mutex_);
                if (job.kind == Job::Kind::Print)
                {
                    printing_ = false;
                    progress_ = {};
                }
                runningPrint_ = false;
            }
            touch();
        }
    }

    void PrintService::failUnfinished(const Job& job, const juce::String& message)
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        if (job.kind == Job::Kind::Load && source_.file == job.file && source_.state == SourceInfo::State::Loading)
        {
            source_.state = SourceInfo::State::Failed;
            source_.message = message;
        }
        if (job.kind == Job::Kind::Print)
            for (const int index : job.jobIndices)
            {
                auto& r = results_[static_cast<std::size_t>(index)];
                if (r.status == PrintResult::Status::Queued || r.status == PrintResult::Status::Running)
                {
                    r.status = PrintResult::Status::Failed;
                    r.message = message;
                }
            }
    }

    bool PrintService::busy() const
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        return running_ || !queue_.empty();
    }

    bool PrintService::waitUntilIdle(int timeoutMs) const
    {
        std::unique_lock<std::mutex> lock(mutex_);
        return changed_.wait_for(lock, std::chrono::milliseconds(timeoutMs), [this] { return !running_ && queue_.empty(); });
    }

    void PrintService::cancel()
    {
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            for (auto it = queue_.begin(); it != queue_.end();)
            {
                if (it->kind == Job::Kind::Print)
                {
                    for (const int index : it->jobIndices)
                        results_[static_cast<std::size_t>(index)].status = PrintResult::Status::Cancelled;
                    it = queue_.erase(it);
                    printing_ = false;
                }
                else
                {
                    ++it;
                }
            }
            if (runningPrint_)
                cancel_ = true;
        }
        touch();
    }

    PrintService::Progress PrintService::progress() const
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        return progress_;
    }

    std::vector<PrintService::PrintResult> PrintService::results() const
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        return results_;
    }

    void PrintService::setResult(int index, const PrintResult& result)
    {
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            results_[static_cast<std::size_t>(index)] = result;
        }
        touch();
    }

    // ---- the source ----

    void PrintService::loadSource(const juce::File& file)
    {
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            source_ = {};
            source_.state = SourceInfo::State::Loading;
            source_.file = file;
        }
        touch();
        Job job;
        job.kind = Job::Kind::Load;
        job.file = file;
        enqueue(std::move(job));
    }

    PrintService::SourceInfo PrintService::source() const
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        return source_;
    }

    void PrintService::runLoad(const Job& job, juce::AudioFormatManager& formats)
    {
        {
            // A later loadSource() replaced this one: nothing to do.
            const std::lock_guard<std::mutex> lock(mutex_);
            if (source_.file != job.file || source_.state != SourceInfo::State::Loading)
                return;
        }

        SourceInfo info;
        info.file = job.file;
        info.state = SourceInfo::State::Failed;

        const std::unique_ptr<juce::AudioFormatReader> reader(job.file.existsAsFile() ? formats.createReaderFor(job.file) : nullptr);
        if (!job.file.existsAsFile())
            info.message = "the file does not exist";
        else if (reader == nullptr)
            info.message = "not a WAV, AIFF, FLAC or MP3 file that can be read";
        else
        {
            info.formatName = reader->getFormatName();
            info.channels = static_cast<int>(reader->numChannels);
            info.bitsPerSample = static_cast<int>(reader->bitsPerSample);
            info.frames = reader->lengthInSamples;
            const double rate = reader->sampleRate;
            const double whole = std::round(rate);
            if (info.channels != 1 && info.channels != 2)
                info.message = "prints are mono or stereo: this file has " + juce::String(info.channels) + " channels";
            else if (!(whole >= 1.0 && whole <= kMaxSampleRate) || std::abs(rate - whole) > 1e-6)
                info.message = "unsupported sample rate: " + juce::String(rate) + " Hz";
            else if (info.frames <= 0)
                info.message = "the file has no audio";
            else
            {
                info.sampleRate = static_cast<std::uint32_t>(whole);

                // One pass for the panel's peaks.
                TruePeakMeter meter(info.channels);
                std::vector<float> buffers[2];
                for (int c = 0; c < info.channels; ++c)
                    buffers[c].resize(kPieceFrames);
                float* channels[2] = {buffers[0].data(), info.channels == 2 ? buffers[1].data() : nullptr};
                bool decoded = true;
                for (std::int64_t at = 0; at < info.frames && decoded; at += kPieceFrames)
                {
                    if (cancel_.load() || finishing_.load())
                    {
                        decoded = false;
                        info.message = "loading stopped";
                        break;
                    }
                    const int count = static_cast<int>(std::min<std::int64_t>(kPieceFrames, info.frames - at));
                    if (!reader->read(channels, info.channels, at, count))
                    {
                        decoded = false;
                        info.message = "the file could not be decoded at frame " + juce::String(at);
                        break;
                    }
                    const float* in[2] = {buffers[0].data(), info.channels == 2 ? buffers[1].data() : buffers[0].data()};
                    meter.process(in, count);
                }
                if (decoded)
                {
                    meter.finish();
                    info.samplePeak = meter.samplePeak();
                    info.truePeak = meter.truePeak();
                    info.state = SourceInfo::State::Ready;
                }
            }
        }

        {
            const std::lock_guard<std::mutex> lock(mutex_);
            if (source_.file == job.file && source_.state == SourceInfo::State::Loading)
                source_ = info;
        }
        touch();
    }

    // ---- the format question ----

    std::optional<PrintService::FormatChoice> PrintService::formatChoice() const
    {
        const juce::var settings = settings_.read();
        const juce::String format = settings.getProperty(kFormatKey, {}).toString();
        if (format == "float32")
            return FormatChoice{print::SampleFormat::Float32, print::OversRule::Float};
        if (format == "int24")
        {
            const juce::String overs = settings.getProperty(kOversKey, {}).toString();
            if (overs == "trim")
                return FormatChoice{print::SampleFormat::Int24, print::OversRule::Trim};
            if (overs == "float")
                return FormatChoice{print::SampleFormat::Int24, print::OversRule::Float};
        }
        return std::nullopt;
    }

    bool PrintService::setFormatChoice(FormatChoice choice)
    {
        return settings_.update([choice](juce::DynamicObject& object) {
            if (choice.format == print::SampleFormat::Float32)
            {
                object.setProperty(kFormatKey, "float32");
            }
            else
            {
                object.setProperty(kFormatKey, "int24");
                object.setProperty(kOversKey, choice.overs == print::OversRule::Trim ? "trim" : "float");
            }
        });
    }

    juce::File PrintService::defaultPrintFolder() const
    {
        const juce::String configured = settings_.get(kPrintFolderKey).toString();
        if (configured.isNotEmpty() && juce::File::isAbsolutePath(configured))
            return juce::File(configured);
        return juce::File::getSpecialLocation(juce::File::userDocumentsDirectory).getChildFile("Spool").getChildFile("Prints");
    }

    juce::File PrintService::folderFor(const PrintRequest& request) const
    {
        if (request.besideSource)
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            return source_.file.getParentDirectory();
        }
        const juce::File root = request.folder == juce::File() ? defaultPrintFolder() : request.folder;
        return root.getChildFile(juce::String::fromUTF8(print::safeName(request.project.toStdString()).c_str()));
    }

    // ---- printing ----

    PrintService::StartResult PrintService::print(const PrintRequest& request)
    {
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            if (printing_)
                return {StartStatus::Busy, "a print is running"};
            if (source_.state == SourceInfo::State::None)
                return {StartStatus::NoSource, "drop a file here, or press Browse"};
            if (source_.state == SourceInfo::State::Failed)
                return {StartStatus::SourceFailed, "the file could not be read: " + source_.message};
        }
        const auto choice = formatChoice();
        if (!choice)
            return {StartStatus::NeedsFormatChoice, kFormatQuestion};
        return startPrint(request, *choice);
    }

    PrintService::StartResult PrintService::startPrint(const PrintRequest& request, FormatChoice choice)
    {
        Job job;
        job.kind = Job::Kind::Print;
        job.request = request;
        job.choice = choice;
        job.time = localTimeNow();
        job.folder = folderFor(request);

        StartResult start;
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            if (printing_)
                return {StartStatus::Busy, "a print is running"};
            job.file = source_.file;
            results_.clear();
            for (const double cents : request.speedsCents)
            {
                PrintResult r;
                r.cents = cents;
                r.ratio = units::ratioFromCents(cents);
                switch (print::checkRate(r.ratio))
                {
                case print::RateCheck::Ok:
                    r.status = PrintResult::Status::Queued;
                    job.jobIndices.push_back(static_cast<int>(results_.size()));
                    ++start.queued;
                    break;
                case print::RateCheck::Unity:
                    // 6.8.2 step 3 [rev-pu PU24].
                    r.status = PrintResult::Status::Refused;
                    r.message = "nothing to print at 1.00x";
                    ++start.refused;
                    break;
                case print::RateCheck::OutOfRange:
                    r.status = PrintResult::Status::Refused;
                    r.message = "out of range: prints take -2400 to +2400 c";
                    ++start.refused;
                    break;
                }
                results_.push_back(r);
            }
            if (start.queued == 0)
            {
                start.status = StartStatus::NothingToPrint;
                start.message = results_.empty() ? juce::String("no speed to print") : results_.front().message;
            }
            else
            {
                printing_ = true;
            }
        }
        touch();
        if (start.queued > 0)
            enqueue(std::move(job));
        return start;
    }

    void PrintService::runPrint(const Job& job, juce::AudioFormatManager& formats)
    {
        SourceInfo source;
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            source = source_;
        }
        juce::String problem;
        if (source.file != job.file)
            problem = "another file was loaded before the print started";
        else if (source.state == SourceInfo::State::Failed)
            problem = "the file could not be read: " + source.message;
        else if (source.state != SourceInfo::State::Ready)
            problem = "the file is not loaded";
        else if (!job.folder.isDirectory() && !job.folder.createDirectory().wasOk())
            problem = "could not create the folder " + job.folder.getFullPathName();
        if (problem.isNotEmpty())
        {
            failUnfinished(job, problem);
            return;
        }

        for (const int index : job.jobIndices)
        {
            // A cancel stops everything; at shutdown the speed being written is completed and the rest never start.
            if (cancel_.load() || finishing_.load())
            {
                PrintResult r = results()[static_cast<std::size_t>(index)];
                r.status = PrintResult::Status::Cancelled;
                if (finishing_.load() && !cancel_.load())
                    r.message = "the Deck was closed before this speed was printed";
                setResult(index, r);
                continue;
            }
            runOne(job, index, source, formats);
        }
    }

    void PrintService::runOne(const Job& job, int index, const SourceInfo& source, juce::AudioFormatManager& formats)
    {
        PrintResult r = results()[static_cast<std::size_t>(index)];
        r.status = PrintResult::Status::Running;
        r.sampleRate = source.sampleRate;
        r.sourceTruePeak = source.truePeak;
        r.sourceSamplePeak = source.samplePeak;
        setResult(index, r);

        auto fail = [&](const juce::String& message) {
            r.status = PrintResult::Status::Failed;
            r.message = message;
            setResult(index, r);
        };

        const int channels = source.channels;
        const std::int64_t frames = source.frames;
        std::vector<float> buffers[2];
        for (int c = 0; c < channels; ++c)
            buffers[c].resize(kPieceFrames);
        float* readInto[2] = {buffers[0].data(), channels == 2 ? buffers[1].data() : nullptr};
        const float* pushFrom[2] = {buffers[0].data(), channels == 2 ? buffers[1].data() : buffers[0].data()};

        // The source, decoded again from its start by a fresh reader (so the dry run and the print decode the same
        // samples, whatever a format's seeking does), through a resampler into a sink. Only a user's cancel stops it:
        // at shutdown the print being written is completed (13.4 #12).
        auto stream = [&](print::Resampler& resampler, print::FrameSink& sink, bool dryRun) {
            const std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(job.file));
            if (reader == nullptr)
                return StreamOutcome::OpenError;
            if (static_cast<int>(reader->numChannels) != source.channels || reader->lengthInSamples != source.frames
                || std::round(reader->sampleRate) != static_cast<double>(source.sampleRate))
                return StreamOutcome::Changed;
            {
                const std::lock_guard<std::mutex> lock(mutex_);
                progress_ = {index, 0, frames, dryRun};
            }
            for (std::int64_t at = 0; at < frames; at += kPieceFrames)
            {
                if (cancel_.load())
                    return StreamOutcome::Cancelled;
                const int count = static_cast<int>(std::min<std::int64_t>(kPieceFrames, frames - at));
                if (!reader->read(readInto, channels, at, count))
                    return StreamOutcome::ReadError;
                if (!resampler.push(pushFrom, count, sink))
                    return StreamOutcome::WriteError;
                {
                    const std::lock_guard<std::mutex> lock(mutex_);
                    progress_.done = at + count;
                }
                touch();
            }
            return resampler.finish(sink) ? StreamOutcome::Done : StreamOutcome::WriteError;
        };

        // 24-bit: a dry run finds the print's exact extremes, and the remembered rule decides (6.8.5).
        print::Int24Decision decision;
        decision.format = job.choice.format;
        if (job.choice.format == print::SampleFormat::Int24)
        {
            print::Resampler dry(r.ratio, channels);
            print::NullSink nothing;
            const StreamOutcome outcome = stream(dry, nothing, true);
            if (outcome == StreamOutcome::Cancelled)
            {
                r.status = PrintResult::Status::Cancelled;
                return setResult(index, r);
            }
            if (outcome != StreamOutcome::Done)
                return fail(describe(outcome));
            decision = print::decideInt24(dry.maxSample(), dry.minSample(), job.choice.overs);
        }

        const std::int64_t outputFrames = print::outputFrames(frames, r.ratio);
        if (!print::fitsInWav(outputFrames, decision.format, channels))
            return fail("the print would be longer than a WAV file can hold (4 GiB)");

        print::NameFields fields;
        fields.project = job.request.project.toStdString();
        fields.time = job.time;
        fields.speedCents = r.cents;
        fields.sourceBpm = job.request.sourceBpm;
        fields.sourceKey = job.request.sourceKey;
        fields.tuningCents = job.request.tuningCents;
        fields.trimTenthsDb = decision.format == print::SampleFormat::Int24 ? decision.trimTenthsDb : 0;
        const std::string stem = print::fileStem(fields);

        print::PrintFile file;
        if (!file.open(toPath(job.folder), stem, {source.sampleRate, channels, decision.format, decision.gain}))
            return fail(juce::String::fromUTF8(file.error().c_str()));

        print::Resampler resampler(r.ratio, channels);
        const StreamOutcome outcome = stream(resampler, file, false);
        if (outcome == StreamOutcome::Cancelled)
        {
            // Cancelled by the user: the partial is deleted.
            file.discard();
            r.status = PrintResult::Status::Cancelled;
            return setResult(index, r);
        }
        if (outcome != StreamOutcome::Done)
        {
            const juce::String why = outcome == StreamOutcome::WriteError ? juce::String::fromUTF8(file.error().c_str())
                                                                           : describe(outcome);
            file.discard();
            return fail(why);
        }
        if (!file.finish())
            return fail(juce::String::fromUTF8(file.error().c_str()));

        r.status = PrintResult::Status::Done;
        r.file = toFile(file.finalPath());
        r.frames = file.framesWritten();
        r.format = decision.format;
        r.untrimmedPeak = resampler.peak();
        r.peak = decision.format == print::SampleFormat::Int24 ? resampler.peak() * decision.gain : resampler.peak();
        r.trimTenthsDb = fields.trimTenthsDb;
        r.clipDb = decision.clipDb;
        r.note = noteFor(decision, job.choice.format == print::SampleFormat::Int24, r.peak);
        if (isMp3(job.file))
            r.note = (r.note.isEmpty() ? juce::String() : r.note + "; ")
                   + "MP3 decoded as it is: the encoder's padding at the start is in the print";
        if (file.clippedSamples() > 0)
            r.note = (r.note.isEmpty() ? juce::String() : r.note + "; ") + juce::String((juce::int64) file.clippedSamples())
                   + " samples did not fit 24 bits";
        setResult(index, r);
    }

    juce::String PrintService::noteFor(const print::Int24Decision& decision, bool askedForInt24, double peak)
    {
        if (askedForInt24 && decision.wouldClip())
        {
            const juce::String clip = "24-bit would clip by " + tenthsText(decision.clipTenthsDb()) + " dB";
            if (decision.format == print::SampleFormat::Int24)
                return clip + ": trimmed by " + tenthsText(decision.trimTenthsDb) + " dB, stated in the file name";
            return clip + ": written as 32-bit float";
        }
        if (!askedForInt24 && peak > 1.0)
            return "peak " + dbfsText(peak) + ": 32-bit float keeps the overs";
        return {};
    }

    // ---- folders ----

    std::vector<print::PartialPrint> PrintService::partialPrints(const juce::File& folder)
    {
        return print::findPartials(toPath(folder));
    }

    std::uint64_t PrintService::folderBytes(const juce::File& folder)
    {
        std::uint64_t total = 0;
        for (const auto& entry : juce::RangedDirectoryIterator(folder, true, "*", juce::File::findFiles))
            total += static_cast<std::uint64_t>(entry.getFileSize());
        return total;
    }

    // ---- the export sidecar (6.8.3) ----

    double PrintService::wallSeconds() noexcept
    {
        return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    void PrintService::signalData() noexcept
    {
        if (dataEvent_ != nullptr)
            setEvent(dataEvent_);
    }

    void PrintService::signalSpace() noexcept
    {
        if (spaceEvent_ != nullptr)
            setEvent(spaceEvent_);
    }

    void PrintService::setExportSetup(const ExportSetup& setup)
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        exportSetup_ = setup;
    }

    PrintService::ExportSetup PrintService::exportSetup() const
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        return exportSetup_;
    }

    PrintService::ExportResult PrintService::exportResult() const
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        return exportResult_;
    }

    void PrintService::setExportResult(const ExportResult& result)
    {
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            exportResult_ = result;
        }
        touch();
    }

    bool PrintService::waitForCaptureIdle(int timeoutMs) const
    {
        const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
        for (;;)
        {
            {
                std::unique_lock<std::mutex> lock(mutex_);
                if (captureChanged_.wait_until(lock, until, [this] {
                        return !captureBusy_ && captureState_.load(std::memory_order_acquire) == kCaptureIdle;
                    }))
                    return true;
            }
            if (std::chrono::steady_clock::now() >= until)
                return false;
        }
    }

    void PrintService::startCaptureThreadLocked()
    {
        if (captureThread_.joinable() || captureStopping_)
            return;
        if (dataEvent_ == nullptr)
            dataEvent_ = makeEvent();
        if (spaceEvent_ == nullptr)
            spaceEvent_ = makeEvent();
        writerHeartbeat_.store(wallSeconds());
        writerAlive_.store(true);
        captureThread_ = std::thread([this] { captureMain(); });
    }

    void PrintService::prepareCapture(double sampleRate, bool allocate)
    {
        const double fs = sampleRate > 0.0 && std::isfinite(sampleRate) ? sampleRate : 48000.0;
        const int needed = static_cast<int>(std::ceil(kFifoSeconds * fs)) + 1;
        bool exists = false;
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            if (captureStopping_)
                return;
            if (fifoOwner_ != nullptr && fifoOwner_->fifo.getTotalSize() >= needed)
            {
                startCaptureThreadLocked();
                return;
            }
            exists = fifoOwner_ != nullptr;
        }
        if (!allocate)
            return;
        // A capture still being written keeps its FIFO until the writer lets it go.
        if (exists && !waitForCaptureIdle(10000))
            return;
        const std::lock_guard<std::mutex> lock(mutex_);
        fifo_.store(nullptr, std::memory_order_release);
        fifoOwner_ = std::make_unique<CaptureFifo>(needed, fs);
        fifo_.store(fifoOwner_.get(), std::memory_order_release);
        startCaptureThreadLocked();
    }

    void PrintService::ensureCaptureFifo(double sampleRate)
    {
        const double fs = sampleRate > 0.0 && std::isfinite(sampleRate) ? sampleRate : 48000.0;
        const std::lock_guard<std::mutex> lock(mutex_);
        if (captureStopping_ || fifoOwner_ != nullptr)
            return;
        fifoOwner_ = std::make_unique<CaptureFifo>(static_cast<int>(std::ceil(kFifoSeconds * fs)) + 1, fs);
        fifo_.store(fifoOwner_.get(), std::memory_order_release);
        startCaptureThreadLocked();
    }

    bool PrintService::beginCapture(const CaptureStart& start) noexcept
    {
        audio_.active = false;
        CaptureFifo* fifo = fifo_.load(std::memory_order_acquire);
        if (fifo == nullptr || (start.channels != 1 && start.channels != 2) || !writerAlive_.load())
        {
            skipCapture(SkipReason::NotReady, start.render);
            return false;
        }
        // The previous capture is still being drained (a render right after another): wait for it, as long as the
        // writer makes progress. A render may wait (6.11).
        while (captureState_.load(std::memory_order_acquire) != kCaptureIdle)
        {
            if (!writerAlive_.load() || wallSeconds() - writerHeartbeat_.load() > kWriterStallSeconds)
            {
                skipCapture(SkipReason::NotReady, start.render);
                return false;
            }
            waitEvent(spaceEvent_, 2);
        }
        fifo->fifo.reset();
        captureStart_ = start;
        musicalStart_.store(-1, std::memory_order_relaxed);
        firstPlayingFrame_.store(-1, std::memory_order_relaxed);
        droppedFrames_.store(0, std::memory_order_relaxed);
        missingFrames_.store(0, std::memory_order_relaxed);
        jumps_.store(0, std::memory_order_relaxed);
        firstJumpBar_.store(0.0, std::memory_order_relaxed);
        speedMovedBar_.store(0.0, std::memory_order_relaxed);
        audio_ = AudioSide{};
        audio_.active = true;
        audio_.sampleRate = start.sampleRate > 0.0 ? start.sampleRate : 48000.0;
        audio_.channels = start.channels;
        captureSeq_.fetch_add(1, std::memory_order_relaxed);
        captureState_.store(kCaptureRunning, std::memory_order_release);
        signalData();
        return true;
    }

    void PrintService::pushCapture(const float* const* channels, const CaptureBlock& block) noexcept
    {
        if (!audio_.active || block.frames <= 0)
            return;
        CaptureFifo* fifo = fifo_.load(std::memory_order_relaxed);
        const std::int64_t first = audio_.frames;
        const double fs = audio_.sampleRate;

        // ---- the transport: the head's source 2 and the length check (6.8.3 steps 5 and 6) ----
        const bool timed = block.playing && block.hasPpq && block.bpm > 0.0 && std::isfinite(block.ppq);
        if (!audio_.startKnown && block.hasPpq && std::isfinite(block.ppq))
        {
            // The render's start: the first block's PPQ. FL's first blocks behind a latent plugin are stopped at the
            // start's PPQ; a playing first block at a negative PPQ is FL's early playing flag before the song's start.
            audio_.startKnown = true;
            audio_.startPpq = block.ppq < 0.0 ? 0.0 : block.ppq;
        }
        if (block.playing && firstPlayingFrame_.load(std::memory_order_relaxed) < 0)
            firstPlayingFrame_.store(first, std::memory_order_relaxed);
        if (!audio_.musicalFound && audio_.startKnown && block.playing && block.hasPpq && std::isfinite(block.ppq))
        {
            std::int64_t at = -1;
            if (block.ppq >= audio_.startPpq - kStartTolerance)
                at = 0;
            else if (block.bpm > 0.0)
            {
                // A host that does not start a block at the start: the first sample whose PPQ reaches it.
                const double samples = (audio_.startPpq - kStartTolerance - block.ppq) * 60.0 * fs / block.bpm;
                const auto n = static_cast<std::int64_t>(std::ceil(samples));
                if (n >= 0 && n < block.frames)
                    at = n;
            }
            if (at >= 0)
            {
                audio_.musicalFound = true;
                musicalStart_.store(first + at, std::memory_order_release);
            }
        }
        if (timed)
        {
            if (audio_.havePrevious)
            {
                const double advance = (block.ppq - audio_.previousPpq) * 60.0 * fs / audio_.previousBpm;
                const double difference = advance - static_cast<double>(audio_.previousFrames);
                if (std::abs(difference) > kJumpSamples)
                {
                    missingFrames_.fetch_add(std::llround(difference), std::memory_order_relaxed);
                    // The bar where the PPQ should have been at this block (bars from 1).
                    const double expected = audio_.previousPpq + audio_.previousFrames * audio_.previousBpm / (60.0 * fs);
                    if (jumps_.fetch_add(1, std::memory_order_relaxed) == 0)
                        firstJumpBar_.store(std::max(0.0, expected) / std::max(1e-9, block.beatsPerBar) + 1.0, std::memory_order_relaxed);
                }
            }
            audio_.havePrevious = true;
            audio_.previousPpq = block.ppq;
            audio_.previousBpm = block.bpm;
            audio_.previousFrames = block.frames;
        }
        else
        {
            audio_.havePrevious = false;
        }

        // ---- the frames into the FIFO; a render waits for room (6.8.3 step 3) ----
        const float* left = channels[0];
        const float* right = audio_.channels == 2 && channels[1] != nullptr ? channels[1] : channels[0];
        int done = 0;
        bool waited = false;
        while (done < block.frames && fifo != nullptr)
        {
            const int room = fifo->fifo.getFreeSpace();
            if (room <= 0)
            {
                if (!writerAlive_.load(std::memory_order_relaxed)
                    || wallSeconds() - writerHeartbeat_.load(std::memory_order_relaxed) > kWriterStallSeconds)
                    break;
                if (!waited)
                {
                    waited = true;
                    fifoWaits_.fetch_add(1, std::memory_order_relaxed);
                }
                signalData();
                waitEvent(spaceEvent_, 2);
                continue;
            }
            const int n = std::min(room, block.frames - done);
            const auto scope = fifo->fifo.write(n);
            if (scope.blockSize1 > 0)
            {
                std::memcpy(fifo->data[0].data() + scope.startIndex1, left + done, sizeof(float) * static_cast<std::size_t>(scope.blockSize1));
                std::memcpy(fifo->data[1].data() + scope.startIndex1, right + done, sizeof(float) * static_cast<std::size_t>(scope.blockSize1));
            }
            if (scope.blockSize2 > 0)
            {
                const int offset = done + scope.blockSize1;
                std::memcpy(fifo->data[0].data() + scope.startIndex2, left + offset, sizeof(float) * static_cast<std::size_t>(scope.blockSize2));
                std::memcpy(fifo->data[1].data() + scope.startIndex2, right + offset, sizeof(float) * static_cast<std::size_t>(scope.blockSize2));
            }
            done += n;
        }
        if (done < block.frames)
            droppedFrames_.fetch_add(block.frames - done, std::memory_order_relaxed);
        audio_.frames += block.frames;
        signalData();
    }

    void PrintService::noteSpeedMoved(double ppq, double beatsPerBar) noexcept
    {
        if (!audio_.active || speedMovedBar_.load(std::memory_order_relaxed) > 0.0)
            return;
        speedMovedBar_.store(std::max(0.0, ppq) / std::max(1e-9, beatsPerBar) + 1.0, std::memory_order_relaxed);
    }

    void PrintService::endCapture() noexcept
    {
        if (!audio_.active)
            return;
        audio_.active = false;
        captureState_.store(kCaptureEnded, std::memory_order_release);
        signalData();
    }

    void PrintService::skipCapture(SkipReason reason, std::uint64_t render) noexcept
    {
        skipReason_.store(static_cast<int>(reason), std::memory_order_relaxed);
        skipRender_.store(render, std::memory_order_relaxed);
        skips_.fetch_add(1, std::memory_order_release);
        signalData();
    }

    void PrintService::captureMain()
    {
        juce::Thread::setCurrentThreadName("Spool capture");
        std::unique_ptr<CaptureJob> job;
        bool discarding = false;
        std::uint64_t handledSeq = 0;
        std::uint64_t seenSkips = 0;
        double lastFrames = wallSeconds();
        std::vector<float> piece[2];
        for (auto& p : piece)
            p.resize(kPieceFrames);

        // Everything the FIFO holds into the job, a piece at a time.
        auto drain = [&](CaptureJob& j) {
            CaptureFifo* fifo = fifo_.load(std::memory_order_acquire);
            std::int64_t taken = 0;
            while (fifo != nullptr)
            {
                const int ready = std::min(fifo->fifo.getNumReady(), kPieceFrames);
                if (ready <= 0)
                    break;
                {
                    const auto scope = fifo->fifo.read(ready);
                    for (int c = 0; c < 2; ++c)
                    {
                        if (scope.blockSize1 > 0)
                            std::memcpy(piece[c].data(), fifo->data[c].data() + scope.startIndex1,
                                        sizeof(float) * static_cast<std::size_t>(scope.blockSize1));
                        if (scope.blockSize2 > 0)
                            std::memcpy(piece[c].data() + scope.blockSize1, fifo->data[c].data() + scope.startIndex2,
                                        sizeof(float) * static_cast<std::size_t>(scope.blockSize2));
                    }
                }
                signalSpace();
                writerHeartbeat_.store(wallSeconds(), std::memory_order_relaxed);
                const float* const from[2] = {piece[0].data(), piece[1].data()};
                j.take(from, ready);
                taken += ready;
               #if SPOOL_TEST_FEATURES
                if (const int slow = slowWriterMs_.load(); slow > 0)
                    std::this_thread::sleep_for(std::chrono::milliseconds(slow));
               #endif
            }
            return taken;
        };

        for (;;)
        {
           #if SPOOL_TEST_FEATURES
            {
                std::unique_lock<std::mutex> lock(mutex_);
                if (holdWriter_ && !captureStopping_)
                {
                    writerHeld_ = true;
                    captureChanged_.notify_all();
                    captureChanged_.wait(lock, [this] { return !holdWriter_ || captureStopping_; });
                    writerHeld_ = false;
                }
            }
           #endif
            writerHeartbeat_.store(wallSeconds(), std::memory_order_relaxed);

            // An armed render that made no print: the tile says why.
            if (const std::uint64_t skips = skips_.load(std::memory_order_acquire); skips != seenSkips)
            {
                seenSkips = skips;
                ExportResult skipped;
                skipped.status = ExportResult::Status::Skipped;
                skipped.render = skipRender_.load(std::memory_order_relaxed);
                switch (static_cast<SkipReason>(skipReason_.load(std::memory_order_relaxed)))
                {
                case SkipReason::FoundLate:
                    skipped.message = "no print: the export was recognised only from its speed, 2 s in (tick Notify about "
                                      "rendering mode in the wrapper), or drop FL's file on Print";
                    break;
                case SkipReason::SpeedZero:
                    skipped.message = "no print: the speed was 0 when the export started (nothing to print at 1.00x)";
                    break;
                case SkipReason::OutOfRange:
                    skipped.message = "no print: the speed is beyond -2400 to +2400 c";
                    break;
                case SkipReason::NotReady:
                case SkipReason::None:
                    skipped.message = "no print: the print was armed after the export was set up; arm it before exporting, "
                                      "or drop FL's file on Print";
                    break;
                }
                setExportResult(skipped);
            }

            const int state = captureState_.load(std::memory_order_acquire);
            const std::uint64_t seq = captureSeq_.load(std::memory_order_acquire);
            bool stopping = false;
            {
                const std::lock_guard<std::mutex> lock(mutex_);
                stopping = captureStopping_;
                if (!job && state != kCaptureIdle && seq != handledSeq)
                    captureBusy_ = true;
            }

            if (!job && state != kCaptureIdle && seq != handledSeq)
            {
                // A new capture: the names and folder in force now, and the user's format.
                handledSeq = seq;
                lastFrames = wallSeconds();
                try
                {
                    job = std::make_unique<CaptureJob>(*this, captureStart_, exportSetup(), formatChoice(), defaultPrintFolder());
                }
                catch (...)
                {
                    // No job (out of memory): the capture is drained into nothing, so the render never waits on it.
                    job.reset();
                    discarding = true;
                    ExportResult failed;
                    failed.status = ExportResult::Status::Failed;
                    failed.render = captureStart_.render;
                    failed.message = "the export print could not be started (out of memory)";
                    setExportResult(failed);
                }
            }

            if (discarding)
            {
                const bool ended = captureState_.load(std::memory_order_acquire) == kCaptureEnded;
                CaptureFifo* fifo = fifo_.load(std::memory_order_acquire);
                if (fifo != nullptr)
                    fifo->fifo.finishedRead(fifo->fifo.getNumReady());
                signalSpace();
                if (ended || stopping)
                {
                    discarding = false;
                    captureState_.store(kCaptureIdle, std::memory_order_release);
                    signalSpace();
                }
            }

            if (job)
            {
                try
                {
                    // Ended is read before the drain: everything the audio thread pushed before it is then in the FIFO.
                    const bool ended = captureState_.load(std::memory_order_acquire) == kCaptureEnded;
                    if (drain(*job) > 0)
                        lastFrames = wallSeconds();
                    if (ended || stopping)
                    {
                        CaptureJob::AudioFacts facts;
                        facts.missing = missingFrames_.load();
                        facts.jumps = jumps_.load();
                        facts.firstJumpBar = firstJumpBar_.load();
                        facts.dropped = droppedFrames_.load();
                        facts.speedMovedBar = speedMovedBar_.load();
                        facts.firstPlaying = firstPlayingFrame_.load();
                        facts.musicalStart = musicalStart_.load();
                        // The FIFO is free for the next render from here; this capture's print is written from the
                        // job's own files.
                        captureState_.store(kCaptureIdle, std::memory_order_release);
                        signalSpace();
                        job->finish(facts, !ended);
                        job.reset();
                    }
                    else if (wallSeconds() - lastFrames >= kIdleSeconds)
                    {
                        job->idle();
                    }
                }
                catch (...)
                {
                    // Out of memory while writing: what is left of the capture is drained into nothing.
                    job.reset();
                    if (captureState_.load(std::memory_order_acquire) != kCaptureIdle)
                        discarding = true;
                    ExportResult failed = exportResult();
                    failed.status = ExportResult::Status::Failed;
                    failed.provisional = false;
                    failed.message = "the export print failed (out of memory)";
                    setExportResult(failed);
                }
            }

            if (!job && !discarding)
            {
                {
                    const std::lock_guard<std::mutex> lock(mutex_);
                    captureBusy_ = false;
                }
                captureChanged_.notify_all();
                const bool pending = captureState_.load(std::memory_order_acquire) != kCaptureIdle
                                     && captureSeq_.load(std::memory_order_acquire) != handledSeq;
                if (stopping && !pending)
                    break;
            }

            waitEvent(dataEvent_, job ? 20 : 50);
        }
        writerAlive_.store(false);
        signalSpace();
    }

    // ---- 6.8.5: the project name from FL's main window title ----

#if JUCE_WINDOWS
    namespace
    {
        struct MainWindowSearch
        {
            DWORD processId = 0;
            std::wstring title;
            bool found = false;
        };

        BOOL CALLBACK findMainWindow(HWND window, LPARAM parameter)
        {
            auto& search = *reinterpret_cast<MainWindowSearch*>(parameter);
            DWORD owner = 0;
            GetWindowThreadProcessId(window, &owner);
            if (owner != search.processId)
                return TRUE;
            wchar_t className[64] = {};
            if (GetClassNameW(window, className, static_cast<int>(std::size(className))) <= 0
                || std::wcscmp(className, L"TFruityLoopsMainForm") != 0)
                return TRUE;
            // InternalGetWindowText reads the stored title and sends no message, so a busy main thread never holds it.
            wchar_t title[512] = {};
            const int length = InternalGetWindowText(window, title, static_cast<int>(std::size(title)));
            search.title.assign(title, static_cast<std::size_t>(std::max(0, length)));
            search.found = true;
            return FALSE;
        }
    }

    juce::String PrintService::flMainWindowTitle()
    {
        MainWindowSearch search;
        search.processId = GetCurrentProcessId();
        EnumWindows(findMainWindow, reinterpret_cast<LPARAM>(&search));
        return search.found ? juce::String(search.title.c_str()) : juce::String();
    }
#else
    juce::String PrintService::flMainWindowTitle()
    {
        // Not read on macOS yet: there is no EnumWindows there, and FL's main window and its title on macOS have not
        // been looked at. No title means no project name, so the name is not prefilled (projectNameFromTitle gives
        // nothing).
        static std::atomic<bool> said{false};
        if (!said.exchange(true))
            common::Log::write("print: the project name is not read from FL's window on macOS yet; prints are named "
                               "without it");
        return {};
    }
#endif

    std::optional<juce::String> PrintService::projectNameFromTitle(const juce::String& title)
    {
        const juce::String text = title.trim();
        // "Rendering: 1/4" in a command-line render; "FL Studio 2026" before a project's first save (M28).
        if (text.startsWith("Rendering"))
            return std::nullopt;
        const int at = text.indexOf(" - FL Studio");
        if (at <= 0)
            return std::nullopt;
        juce::String name = text.substring(0, at).trim();
        if (name.endsWithIgnoreCase(".flp"))
            name = name.dropLastCharacters(4).trim();
        if (name.isEmpty())
            return std::nullopt;
        return name;
    }

    // ---- the fake host's hook ----

   #if SPOOL_TEST_FEATURES
    void PrintService::holdCaptureWriterForTest(bool hold)
    {
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            holdWriter_ = hold;
        }
        captureChanged_.notify_all();
        signalData();
    }

    bool PrintService::waitForCaptureWriterHeldForTest(int timeoutMs) const
    {
        std::unique_lock<std::mutex> lock(mutex_);
        return captureChanged_.wait_for(lock, std::chrono::milliseconds(timeoutMs), [this] { return writerHeld_; });
    }

    bool PrintService::startTestRequestFromEnvironment()
    {
        const juce::String path = juce::SystemStats::getEnvironmentVariable(kTestRequestVariable, {});
        if (!juce::File::isAbsolutePath(path))
            return false;
        return startTestRequest(juce::File(path));
    }

    bool PrintService::startTestRequest(const juce::File& requestFile)
    {
        if (testRequestStarted_)
            return false;
        testRequestStarted_ = true;
        // juce::File asserts on a relative path; a request with one is simply not run.
        auto absolute = [](const juce::String& path) {
            return juce::File::isAbsolutePath(path) ? juce::File(path) : juce::File();
        };
        juce::StringPairArray fields;
        for (const auto& line : juce::StringArray::fromLines(requestFile.loadFileAsString()))
        {
            const int equals = line.indexOfChar('=');
            if (equals > 0)
                fields.set(line.substring(0, equals).trim(), line.substring(equals + 1).trim());
        }

        PrintRequest request;
        for (const auto& speed : juce::StringArray::fromTokens(fields["speeds"], ",", {}))
            if (speed.trim().isNotEmpty())
                request.speedsCents.push_back(speed.trim().getDoubleValue());
        request.project = fields["project"];
        request.folder = absolute(fields["folder"]);
        request.sourceBpm = fields["sourceBpm"].getDoubleValue();
        request.sourceKey = keys::parseKey(fields["key"].toStdString());
        request.tuningCents = fields["tuning"].getDoubleValue();

        FormatChoice choice;
        choice.format = fields["format"] == "int24" ? print::SampleFormat::Int24 : print::SampleFormat::Float32;
        choice.overs = fields["overs"] == "float" ? print::OversRule::Float : print::OversRule::Trim;

        const juce::File source = absolute(fields["source"]);
        const juce::File result = absolute(fields["result"]);
        if (source == juce::File() || result == juce::File() || request.folder == juce::File())
            return false;

        loadSource(source);
        const StartResult start = startPrint(request, choice);
        juce::ignoreUnused(start);  // refusals and failures go to the result file
        Job write;
        write.kind = Job::Kind::WriteResult;
        write.file = result;
        enqueue(std::move(write));
        return true;
    }
   #endif

    void PrintService::writeResult(const juce::File& file) const
    {
        auto statusText = [](PrintResult::Status s) {
            switch (s)
            {
            case PrintResult::Status::Queued: return "queued";
            case PrintResult::Status::Running: return "running";
            case PrintResult::Status::Done: return "done";
            case PrintResult::Status::Refused: return "refused";
            case PrintResult::Status::Failed: return "failed";
            case PrintResult::Status::Cancelled: return "cancelled";
            }
            return "unknown";
        };
        auto number = [](double v) { return juce::String(v, 9); };

        const SourceInfo src = source();
        juce::String text = "spool-print-result 1\n";
        text << "source\tstate=" << (src.state == SourceInfo::State::Ready ? "ready" : "failed") << "\tframes=" << juce::String(src.frames)
             << "\trate=" << juce::String((int) src.sampleRate) << "\tchannels=" << juce::String(src.channels)
             << "\tsamplePeak=" << number(src.samplePeak) << "\ttruePeak=" << number(src.truePeak) << "\tmessage=" << src.message << "\n";
        const auto all = results();
        for (std::size_t i = 0; i < all.size(); ++i)
        {
            const auto& r = all[i];
            text << "job\tindex=" << juce::String((int) i) << "\tstatus=" << statusText(r.status) << "\tcents=" << number(r.cents)
                 << "\tratio=" << number(r.ratio) << "\tframes=" << juce::String(r.frames) << "\trate=" << juce::String((int) r.sampleRate)
                 << "\tformat=" << (r.format == print::SampleFormat::Int24 ? "int24" : "float32") << "\tpeak=" << number(r.peak)
                 << "\tuntrimmedPeak=" << number(r.untrimmedPeak) << "\tsourceTruePeak=" << number(r.sourceTruePeak)
                 << "\tsourceSamplePeak=" << number(r.sourceSamplePeak) << "\ttrimTenthsDb=" << juce::String(r.trimTenthsDb)
                 << "\tclipDb=" << number(r.clipDb) << "\tfile=" << r.file.getFullPathName() << "\tnote=" << r.note
                 << "\tmessage=" << r.message << "\n";
        }
        text << "end\tjobs=" << juce::String((int) all.size()) << "\n";

        // Written beside the result and moved over it, so a reader never sees half of it.
        const juce::File temporary = file.getSiblingFile(file.getFileName() + ".tmp");
        if (temporary.replaceWithText(text, false, false, "\n"))
            temporary.moveFileTo(file);
    }
}
