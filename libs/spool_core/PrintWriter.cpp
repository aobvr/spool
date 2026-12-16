#include "spool_core/PrintWriter.h"

#include "spool_core/SincTable.h"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <cstdio>  // renamex_np and RENAME_EXCL on macOS
#include <fcntl.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <bit>
#include <cctype>
#include <cmath>
#include <cstring>
#include <format>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <system_error>

namespace spool::print
{
    // ---- rates and lengths ----

    RateCheck checkRate(double rate) noexcept
    {
        if (!std::isfinite(rate) || rate < kMinRate || rate > kMaxRate)
            return RateCheck::OutOfRange;
        if (rate == 1.0)
            return RateCheck::Unity;
        return RateCheck::Ok;
    }

    std::int64_t outputFrames(std::int64_t sourceFrames, double rate) noexcept
    {
        if (sourceFrames <= 0 || !std::isfinite(rate) || !(rate > 0.0))
            return 0;
        // N / rate in double is within half an ulp of the exact quotient of N by the double rate: below 2^-22
        // for any print shorter than 2^31 frames, well inside the snap's 2^-20.
        const double quotient = static_cast<double>(sourceFrames) / rate;
        if (!(quotient < 0x1p62))
            return std::numeric_limits<std::int64_t>::max();
        return ceilSnap(fromDouble(quotient));
    }

    // ---- the resampler ----

    Resampler::Resampler(double rate, int channels, int blockFrames)
        : rate_(rate), channels_(channels), blockFrames_(blockFrames), reader_(SincTable::print()), step_(fromDouble(rate)),
          reach_(0), bufferStart_(0)
    {
        if (checkRate(rate) != RateCheck::Ok)
            throw std::invalid_argument(std::format("a print needs a rate in [{}, {}] other than 1, not {}", kMinRate,
                                                    kMaxRate, rate));
        if (channels != 1 && channels != 2)
            throw std::invalid_argument(std::format("a print has 1 or 2 channels, not {}", channels));
        if (blockFrames <= 0)
            throw std::invalid_argument("a print's blocks need at least one frame");

        // ceil(W) + 1 frames each side of the whole position cover every sample a read touches (SincReader).
        reach_ = static_cast<int>(std::ceil(reader_.halfWidth(rate))) + 1;
        const auto capacity = static_cast<std::size_t>(kChunkFrames) + 2 * static_cast<std::size_t>(reach_) + 8;
        for (int c = 0; c < channels_; ++c)
        {
            buffer_[c].assign(capacity, 0.0f);
            block_[c].assign(static_cast<std::size_t>(blockFrames), 0.0f);
        }
        // The buffer starts with reach_ zeros: the source before its frame 0.
        bufferStart_ = -reach_;
        bufferEnd_ = 0;
    }

    double Resampler::halfWidth() const noexcept
    {
        return reader_.halfWidth(rate_);
    }

    double Resampler::peak() const noexcept
    {
        return std::max(static_cast<double>(maxSample_), -static_cast<double>(minSample_));
    }

    void Resampler::makeRoom()
    {
        // Frames before the next read's reach are never read again.
        const std::int64_t keepFrom = position_.i - reach_;
        if (keepFrom <= bufferStart_)
            return;
        const std::int64_t held = bufferEnd_ - bufferStart_;
        const std::int64_t drop = std::min(keepFrom - bufferStart_, held);
        for (int c = 0; c < channels_; ++c)
            std::copy(buffer_[c].begin() + drop, buffer_[c].begin() + held, buffer_[c].begin());
        bufferStart_ += drop;
    }

    bool Resampler::push(const float* const* channels, int frames, FrameSink& sink)
    {
        if (failed_ || finished_)
            return false;
        const auto capacity = static_cast<std::int64_t>(buffer_[0].size());
        int offset = 0;
        while (offset < frames)
        {
            const int wanted = std::min(frames - offset, kChunkFrames);
            if (capacity - (bufferEnd_ - bufferStart_) < wanted)
                makeRoom();
            const std::int64_t held = bufferEnd_ - bufferStart_;
            const int n = static_cast<int>(std::min<std::int64_t>(wanted, capacity - held));
            for (int c = 0; c < channels_; ++c)
                std::copy(channels[c] + offset, channels[c] + offset + n, buffer_[c].begin() + held);
            bufferEnd_ += n;
            received_ += n;
            offset += n;
            if (!emit(sink))
                return false;
        }
        return true;
    }

    bool Resampler::emit(FrameSink& sink)
    {
        const std::int64_t limit = finished_ ? total_ : std::numeric_limits<std::int64_t>::max();
        const float* const left = buffer_[0].data();
        const float* const right = channels_ == 2 ? buffer_[1].data() : left;
        while (produced_ < limit)
        {
            const std::int64_t i = position_.i;
            // Every frame from i - reach + 1 to i + reach - 1 must be held.
            if (i + reach_ > bufferEnd_)
                break;
            const std::int64_t at = i - bufferStart_;
            const StereoFrame y = reader_.read(left + at, right + at, position_.f, rate_);
            const auto slot = static_cast<std::size_t>(blockFill_);
            block_[0][slot] = y.left;
            maxSample_ = std::max(maxSample_, y.left);
            minSample_ = std::min(minSample_, y.left);
            if (channels_ == 2)
            {
                block_[1][slot] = y.right;
                maxSample_ = std::max(maxSample_, y.right);
                minSample_ = std::min(minSample_, y.right);
            }
            ++blockFill_;
            ++produced_;
            position_ = add(position_, step_);
            if (blockFill_ == blockFrames_ && !writeBlock(sink))
                return false;
        }
        return true;
    }

    bool Resampler::writeBlock(FrameSink& sink)
    {
        if (blockFill_ == 0)
            return true;
        const float* ch[2] = {block_[0].data(), channels_ == 2 ? block_[1].data() : block_[0].data()};
        if (!sink.write(ch, blockFill_))
        {
            failed_ = true;
            return false;
        }
        written_ += blockFill_;
        blockFill_ = 0;
        return true;
    }

    bool Resampler::flush(FrameSink& sink)
    {
        return !failed_ && writeBlock(sink);
    }

    bool Resampler::finish(FrameSink& sink)
    {
        if (failed_)
            return false;
        if (finished_)
            return true;
        finished_ = true;
        total_ = outputFrames(received_, rate_);

        // The source reads as zeros after its last frame: reach_ of them cover every remaining read, whose whole
        // position is at most N - 1.
        const auto capacity = static_cast<std::int64_t>(buffer_[0].size());
        if (capacity - (bufferEnd_ - bufferStart_) < reach_)
            makeRoom();
        const std::int64_t held = bufferEnd_ - bufferStart_;
        for (int c = 0; c < channels_; ++c)
            std::fill(buffer_[c].begin() + held, buffer_[c].begin() + held + reach_, 0.0f);
        bufferEnd_ += reach_;

        return emit(sink) && writeBlock(sink);
    }

    // ---- the 24-bit rule ----

    namespace
    {
        constexpr double kInt24Scale = 8388608.0;          // 2^23
        constexpr double kInt24PositiveLimit = 8388607.5;  // rounds above the largest code, 8,388,607
        constexpr double kInt24NegativeLimit = -8388608.5; // rounds below the smallest, -8,388,608
        constexpr int kMaxTrimTenths = 2000;

        double trimGain(int tenths) noexcept
        {
            return std::pow(10.0, -tenths / 200.0);
        }
    }

    bool fitsInt24(double maxSample, double minSample, double gain) noexcept
    {
        // The same products the writer makes, so the decision holds sample for sample.
        const double hi = maxSample * gain * kInt24Scale;
        const double lo = minSample * gain * kInt24Scale;
        return hi < kInt24PositiveLimit && lo > kInt24NegativeLimit;
    }

    int Int24Decision::clipTenthsDb() const noexcept
    {
        if (!(clipDb > 0.0))
            return 0;
        if (!(clipDb < 1000.0))
            return 9999;
        return std::max(1, static_cast<int>(std::ceil(clipDb * 10.0)));
    }

    Int24Decision decideInt24(double maxSample, double minSample, OversRule overs) noexcept
    {
        Int24Decision d;
        if (fitsInt24(maxSample, minSample, 1.0))
            return d;
        if (!std::isfinite(maxSample) || !std::isfinite(minSample))
        {
            // Infinite samples cannot be trimmed into 24 bits.
            d.format = SampleFormat::Float32;
            d.clipDb = std::numeric_limits<double>::infinity();
            return d;
        }
        d.clipDb = 20.0 * std::log10(std::max(maxSample * kInt24Scale / kInt24PositiveLimit,
                                              minSample * kInt24Scale / kInt24NegativeLimit));
        if (overs == OversRule::Float)
        {
            d.format = SampleFormat::Float32;
            return d;
        }
        int tenths = std::max(1, static_cast<int>(std::ceil(d.clipDb * 10.0)));
        while (tenths < kMaxTrimTenths && !fitsInt24(maxSample, minSample, trimGain(tenths)))
            ++tenths;
        d.trimTenthsDb = tenths;
        d.gain = trimGain(tenths);
        return d;
    }

    // ---- WAV layout ----

    namespace
    {
        constexpr std::uint16_t kFormatPcm = 1;
        constexpr std::uint16_t kFormatFloat = 3;

        int bytesPerSample(SampleFormat format) noexcept
        {
            return format == SampleFormat::Float32 ? 4 : 3;
        }

        void put16(unsigned char* at, std::uint16_t v) noexcept
        {
            at[0] = static_cast<unsigned char>(v);
            at[1] = static_cast<unsigned char>(v >> 8);
        }

        void put32(unsigned char* at, std::uint32_t v) noexcept
        {
            at[0] = static_cast<unsigned char>(v);
            at[1] = static_cast<unsigned char>(v >> 8);
            at[2] = static_cast<unsigned char>(v >> 16);
            at[3] = static_cast<unsigned char>(v >> 24);
        }

        // The header with placeholder sizes (0): RIFF, fmt, fact (float), data.
        std::size_t writeHeader(unsigned char* out, const WavSpec& spec) noexcept
        {
            const bool isFloat = spec.format == SampleFormat::Float32;
            const auto channels = static_cast<std::uint16_t>(spec.channels);
            const auto blockAlign = static_cast<std::uint16_t>(bytesPerFrame(spec.format, spec.channels));
            unsigned char* p = out;
            std::memcpy(p, "RIFF", 4);
            put32(p + 4, 0);
            std::memcpy(p + 8, "WAVE", 4);
            std::memcpy(p + 12, "fmt ", 4);
            put32(p + 16, isFloat ? 18u : 16u);
            put16(p + 20, isFloat ? kFormatFloat : kFormatPcm);
            put16(p + 22, channels);
            put32(p + 24, spec.sampleRate);
            put32(p + 28, spec.sampleRate * blockAlign);
            put16(p + 32, blockAlign);
            put16(p + 34, static_cast<std::uint16_t>(bytesPerSample(spec.format) * 8));
            p += 36;
            if (isFloat)
            {
                put16(p, 0); // cbSize
                std::memcpy(p + 2, "fact", 4);
                put32(p + 6, 4);
                put32(p + 10, 0); // frames: a placeholder
                p += 14;
            }
            std::memcpy(p, "data", 4);
            put32(p + 4, 0);
            p += 8;
            return static_cast<std::size_t>(p - out);
        }

#if defined(_WIN32)
        // An absolute path with the \\?\ prefix, so paths longer than MAX_PATH work.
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

        std::string win32Message(DWORD code)
        {
            wchar_t* text = nullptr;
            const DWORD n = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM
                                               | FORMAT_MESSAGE_IGNORE_INSERTS,
                                           nullptr, code, 0, reinterpret_cast<wchar_t*>(&text), 0, nullptr);
            std::wstring message = n > 0 && text != nullptr ? std::wstring(text, n) : std::wstring();
            if (text != nullptr)
                LocalFree(text);
            while (!message.empty() && (message.back() == L'\r' || message.back() == L'\n' || message.back() == L' '
                                        || message.back() == L'.'))
                message.pop_back();
            std::string utf8 = utf8FromPath(std::filesystem::path(message));
            return std::format("{} (error {})", utf8.empty() ? "unknown error" : utf8, code);
        }
#else
        std::string posixMessage(int code)
        {
            const std::string text = std::generic_category().message(code);
            return std::format("{} (error {})", text.empty() ? "unknown error" : text, code);
        }

        // Renames from to to only if to does not exist, the guarantee MoveFileEx without
        // MOVEFILE_REPLACE_EXISTING gives on Windows. Returns 0, or the errno: EEXIST when to exists.
        //   - macOS: renamex_np with RENAME_EXCL, one atomic step.
        //   - A volume without it (ENOTSUP or EINVAL, e.g. exFAT or some network shares), and other POSIX systems:
        //     link() to the new name, which fails on a name that exists, then unlink() of the partial's name.
        //   - A volume with neither (no hard links): the name is first reserved by creating it with O_EXCL, and the
        //     partial is renamed over that empty reservation. Only the reservation is ever replaced.
        int renameNoReplace(const std::filesystem::path& from, const std::filesystem::path& to)
        {
#if defined(__APPLE__)
            if (::renamex_np(from.c_str(), to.c_str(), RENAME_EXCL) == 0)
                return 0;
            if (errno != ENOTSUP && errno != EINVAL)
                return errno;
#endif
            if (::link(from.c_str(), to.c_str()) == 0)
            {
                ::unlink(from.c_str());
                return 0;
            }
            if (errno == EEXIST)
                return EEXIST;
            if (errno != EPERM && errno != ENOTSUP && errno != EOPNOTSUPP && errno != EMLINK)
                return errno;
            const int reserved = ::open(to.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
            if (reserved < 0)
                return errno;
            ::close(reserved);
            if (::rename(from.c_str(), to.c_str()) == 0)
                return 0;
            const int e = errno;
            ::unlink(to.c_str());
            return e;
        }

        // The file's data and size to the disk itself. On macOS fsync only hands the data to the drive, whose cache
        // may still lose it; F_FULLFSYNC asks the drive to write it out, as FlushFileBuffers does on Windows. A file
        // system without F_FULLFSYNC gets fsync.
        bool flushToDisk(int fd)
        {
#if defined(F_FULLFSYNC)
            if (::fcntl(fd, F_FULLFSYNC) == 0)
                return true;
#endif
            return ::fsync(fd) == 0;
        }

        // The folder's entry for a renamed file to the disk (MOVEFILE_WRITE_THROUGH's part on Windows). Best effort:
        // the file itself is complete either way.
        void flushFolder(const std::filesystem::path& folder)
        {
            const int fd = ::open(folder.empty() ? "." : folder.c_str(), O_RDONLY | O_CLOEXEC);
            if (fd >= 0)
            {
                flushToDisk(fd);
                ::close(fd);
            }
        }
#endif

        std::string stemWithCounter(std::string_view stem, int n)
        {
            return n <= 1 ? std::string(stem) : std::format("{} ({})", stem, n);
        }

        bool endsWithIgnoringCase(std::string_view text, std::string_view suffix) noexcept
        {
            if (text.size() < suffix.size())
                return false;
            const auto tail = text.substr(text.size() - suffix.size());
            for (std::size_t i = 0; i < suffix.size(); ++i)
                if (std::tolower(static_cast<unsigned char>(tail[i])) != std::tolower(static_cast<unsigned char>(suffix[i])))
                    return false;
            return true;
        }
    }

    std::uint32_t headerBytes(SampleFormat format) noexcept
    {
        return format == SampleFormat::Float32 ? 58u : 44u;
    }

    std::uint32_t bytesPerFrame(SampleFormat format, int channels) noexcept
    {
        return static_cast<std::uint32_t>(bytesPerSample(format) * channels);
    }

    bool fitsInWav(std::int64_t frames, SampleFormat format, int channels) noexcept
    {
        if (frames < 0 || channels < 1 || frames > (std::int64_t{1} << 40))
            return false;
        const std::uint64_t data = static_cast<std::uint64_t>(frames) * bytesPerFrame(format, channels);
        const std::uint64_t riff = headerBytes(format) - 8u + data + (data & 1u);
        return riff <= 0xFFFFFFFFull;
    }

    std::filesystem::path pathFromUtf8(std::string_view utf8)
    {
        return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
    }

    std::string utf8FromPath(const std::filesystem::path& path)
    {
        const std::u8string text = path.u8string();
        return std::string(reinterpret_cast<const char*>(text.data()), text.size());
    }

    std::filesystem::path partialName(const std::filesystem::path& folder, std::string_view stemUtf8, int n)
    {
        return folder / pathFromUtf8(stemWithCounter(stemUtf8, n) + ".partial.wav");
    }

    std::filesystem::path finalName(const std::filesystem::path& folder, std::string_view stemUtf8, int n)
    {
        return folder / pathFromUtf8(stemWithCounter(stemUtf8, n) + ".wav");
    }

    // ---- the file ----

    PrintFile::~PrintFile()
    {
        if (isOpen())
            discard();
    }

    void PrintFile::fail(std::string message)
    {
        if (error_.empty())
            error_ = std::move(message);
    }

    void PrintFile::closeHandle() noexcept
    {
#if defined(_WIN32)
        if (handle_ != nullptr)
        {
            CloseHandle(static_cast<HANDLE>(handle_));
            handle_ = nullptr;
        }
#else
        if (fd_ >= 0)
        {
            ::close(fd_);
            fd_ = -1;
        }
#endif
        bufferFill_ = 0;
    }

    bool PrintFile::open(const std::filesystem::path& folder, std::string_view stemUtf8, const WavSpec& spec)
    {
        if (isOpen())
        {
            fail("the print file is already open");
            return false;
        }
        error_.clear();
        partialPath_.clear();
        finalPath_.clear();
        frames_ = 0;
        dataBytes_ = 0;
        clipped_ = 0;
        bufferFill_ = 0;
        if (spec.channels != 1 && spec.channels != 2)
        {
            fail(std::format("a print has 1 or 2 channels, not {}", spec.channels));
            return false;
        }
        if (spec.sampleRate == 0)
        {
            fail("a print needs a sample rate");
            return false;
        }
        spec_ = spec;
        stem_ = std::string(stemUtf8);
        folder_ = folder;

        for (int n = 1; n <= kMaxCounter; ++n)
        {
            const std::filesystem::path path = partialName(folder, stemUtf8, n);
#if defined(_WIN32)
            // CREATE_NEW: only a file that does not exist yet. Others may read it while it is written.
            const HANDLE h = CreateFileW(win32Path(path).c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_NEW,
                                         FILE_ATTRIBUTE_NORMAL, nullptr);
            if (h != INVALID_HANDLE_VALUE)
            {
                handle_ = h;
                partialPath_ = path;
                break;
            }
            const DWORD e = GetLastError();
            if (e == ERROR_FILE_EXISTS || e == ERROR_ALREADY_EXISTS)
                continue;
            fail(std::format("could not create {}: {}", utf8FromPath(path), win32Message(e)));
            return false;
#else
            // O_EXCL: only a file that does not exist yet.
            int fd = -1;
            do
                fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
            while (fd < 0 && errno == EINTR);
            if (fd >= 0)
            {
                fd_ = fd;
                partialPath_ = path;
                break;
            }
            const int e = errno;
            if (e == EEXIST)
                continue;
            fail(std::format("could not create {}: {}", utf8FromPath(path), posixMessage(e)));
            return false;
#endif
        }
        if (!isOpen())
        {
            fail(std::format("no free name for {} in {}", stem_, utf8FromPath(folder)));
            return false;
        }

        // The header goes to the disk at once, so even a crash straight after this leaves a recognisable partial.
        buffer_.resize(kBufferBytes);
        bufferFill_ = writeHeader(buffer_.data(), spec_);
        if (!flushBuffer())
        {
            discard();
            return false;
        }
        return true;
    }

    bool PrintFile::flushBuffer()
    {
        std::size_t at = 0;
        while (at < bufferFill_)
        {
#if defined(_WIN32)
            DWORD wrote = 0;
            const auto chunk = static_cast<DWORD>(std::min<std::size_t>(bufferFill_ - at, std::size_t{1} << 30));
            if (!WriteFile(static_cast<HANDLE>(handle_), buffer_.data() + at, chunk, &wrote, nullptr) || wrote == 0)
            {
                fail(std::format("could not write {}: {}", utf8FromPath(partialPath_), win32Message(GetLastError())));
                return false;
            }
            at += wrote;
#else
            const auto chunk = std::min<std::size_t>(bufferFill_ - at, std::size_t{1} << 30);
            const ssize_t wrote = ::write(fd_, buffer_.data() + at, chunk);
            if (wrote < 0 && errno == EINTR)
                continue;
            if (wrote <= 0)
            {
                fail(std::format("could not write {}: {}", utf8FromPath(partialPath_), posixMessage(wrote < 0 ? errno : EIO)));
                return false;
            }
            at += static_cast<std::size_t>(wrote);
#endif
        }
        bufferFill_ = 0;
        return true;
    }

    bool PrintFile::write(const float* const* channels, int frames)
    {
        if (!isOpen())
            return false;
        if (frames <= 0)
            return true;
        const int channelCount = spec_.channels;
        const std::size_t frameBytes = bytesPerFrame(spec_.format, channelCount);
        for (int n = 0; n < frames; ++n)
        {
            if (bufferFill_ + frameBytes > buffer_.size() && !flushBuffer())
                return false;
            unsigned char* out = buffer_.data() + bufferFill_;
            for (int c = 0; c < channelCount; ++c)
            {
                const float sample = channels[c][n];
                if (spec_.format == SampleFormat::Float32)
                {
                    put32(out, std::bit_cast<std::uint32_t>(sample));
                    out += 4;
                    continue;
                }
                // round(v) with ties to even (the default rounding mode), then the 24-bit range.
                const double v = static_cast<double>(sample) * spec_.gain * kInt24Scale;
                std::int32_t code = 0;
                if (v != v)
                {
                    ++clipped_;
                }
                else
                {
                    const double r = std::nearbyint(v);
                    if (r > 8388607.0)
                    {
                        code = 8388607;
                        ++clipped_;
                    }
                    else if (r < -8388608.0)
                    {
                        code = -8388608;
                        ++clipped_;
                    }
                    else
                    {
                        code = static_cast<std::int32_t>(r);
                    }
                }
                const auto bits = static_cast<std::uint32_t>(code);
                out[0] = static_cast<unsigned char>(bits);
                out[1] = static_cast<unsigned char>(bits >> 8);
                out[2] = static_cast<unsigned char>(bits >> 16);
                out += 3;
            }
            bufferFill_ += frameBytes;
        }
        frames_ += frames;
        dataBytes_ += static_cast<std::uint64_t>(frames) * frameBytes;
        return true;
    }

    bool PrintFile::writeAt(std::uint64_t offset, std::uint32_t value)
    {
#if !defined(_WIN32)
        unsigned char bytes[4];
        put32(bytes, value);
        ssize_t wrote = -1;
        do
            wrote = ::pwrite(fd_, bytes, 4, static_cast<off_t>(offset));
        while (wrote < 0 && errno == EINTR);
        if (wrote != 4)
        {
            fail(std::format("could not complete the header of {}: {}", utf8FromPath(partialPath_),
                             posixMessage(wrote < 0 ? errno : EIO)));
            return false;
        }
        return true;
#else
        LARGE_INTEGER to{};
        to.QuadPart = static_cast<LONGLONG>(offset);
        unsigned char bytes[4];
        put32(bytes, value);
        DWORD wrote = 0;
        if (!SetFilePointerEx(static_cast<HANDLE>(handle_), to, nullptr, FILE_BEGIN)
            || !WriteFile(static_cast<HANDLE>(handle_), bytes, 4, &wrote, nullptr) || wrote != 4)
        {
            fail(std::format("could not complete the header of {}: {}", utf8FromPath(partialPath_),
                             win32Message(GetLastError())));
            return false;
        }
        return true;
#endif
    }

    bool PrintFile::finish()
    {
        if (!isOpen())
        {
            fail("the print file is not open");
            return false;
        }
        const std::uint64_t pad = dataBytes_ & 1u;
        const std::uint64_t riff = headerBytes(spec_.format) - 8u + dataBytes_ + pad;
        if (riff > 0xFFFFFFFFull)
        {
            fail("the print is too long for a WAV file (4 GiB)");
            discard();
            return false;
        }
        // The data with its pad byte, then the true sizes, then the disk: only a complete file is ever renamed.
        const bool isFloat = spec_.format == SampleFormat::Float32;
        const std::uint32_t header = headerBytes(spec_.format);
        bool written = true;
        if (pad != 0 && bufferFill_ == buffer_.size())
            written = flushBuffer();
        if (written && pad != 0)
            buffer_[bufferFill_++] = 0;
#if defined(_WIN32)
        if (!written || !flushBuffer() || !writeAt(4, static_cast<std::uint32_t>(riff))
            || (isFloat && !writeAt(46, static_cast<std::uint32_t>(frames_)))
            || !writeAt(header - 4u, static_cast<std::uint32_t>(dataBytes_))
            || !FlushFileBuffers(static_cast<HANDLE>(handle_)))
        {
            fail(std::format("could not complete {}: {}", utf8FromPath(partialPath_), win32Message(GetLastError())));
            discard();
            return false;
        }
#else
        if (!written || !flushBuffer() || !writeAt(4, static_cast<std::uint32_t>(riff))
            || (isFloat && !writeAt(46, static_cast<std::uint32_t>(frames_)))
            || !writeAt(header - 4u, static_cast<std::uint32_t>(dataBytes_)) || !flushToDisk(fd_))
        {
            fail(std::format("could not complete {}: {}", utf8FromPath(partialPath_), posixMessage(errno)));
            discard();
            return false;
        }
#endif
        closeHandle();

#if !defined(_WIN32)
        // A rename that never replaces (renameNoReplace): EEXIST tries the next counter. POSIX never refuses a rename
        // because another program has the file open, so nothing is retried.
        for (int n = 1; n <= kMaxCounter; ++n)
        {
            const std::filesystem::path target = finalName(folder_, stem_, n);
            const int e = renameNoReplace(partialPath_, target);
            if (e == 0)
            {
                finalPath_ = target;
                flushFolder(folder_);
                return true;
            }
            if (e == EEXIST)
                continue;
            // The audio is complete in the partial, which is kept.
            fail(std::format("the print is complete but could not be renamed from {}: {}", utf8FromPath(partialPath_),
                             posixMessage(e)));
            return false;
        }
#else

        // MoveFileEx without MOVEFILE_REPLACE_EXISTING fails on a name that exists: the next counter is tried.
        // A scanner that has just opened the new file can refuse a rename for a moment: retried.
        for (int n = 1; n <= kMaxCounter; ++n)
        {
            const std::filesystem::path target = finalName(folder_, stem_, n);
            for (int attempt = 0;; ++attempt)
            {
                if (MoveFileExW(win32Path(partialPath_).c_str(), win32Path(target).c_str(), MOVEFILE_WRITE_THROUGH))
                {
                    finalPath_ = target;
                    return true;
                }
                const DWORD e = GetLastError();
                if (e == ERROR_ALREADY_EXISTS || e == ERROR_FILE_EXISTS)
                    break;
                if ((e == ERROR_SHARING_VIOLATION || e == ERROR_ACCESS_DENIED || e == ERROR_LOCK_VIOLATION) && attempt < 40)
                {
                    Sleep(25);
                    continue;
                }
                // The audio is complete in the partial, which is kept.
                fail(std::format("the print is complete but could not be renamed from {}: {}", utf8FromPath(partialPath_),
                                 win32Message(e)));
                return false;
            }
        }
#endif
        fail(std::format("no free name for {} in {}", stem_, utf8FromPath(folder_)));
        return false;
    }

    void PrintFile::abandon()
    {
        if (!isOpen())
            return;
        // What was written stays; the sizes stay placeholders.
        flushBuffer();
        closeHandle();
    }

    void PrintFile::discard()
    {
        closeHandle();
        if (!partialPath_.empty() && finalPath_.empty())
#if defined(_WIN32)
            DeleteFileW(win32Path(partialPath_).c_str());
#else
            ::unlink(partialPath_.c_str());
#endif
    }

    // ---- partials ----

    PartialPrint inspectPartial(const std::filesystem::path& file)
    {
        PartialPrint p;
        p.path = file;
        std::error_code ec;
        p.bytes = std::filesystem::file_size(file, ec);
        if (ec)
        {
            p.bytes = 0;
            return p;
        }
        std::ifstream in(file, std::ios::binary);
        if (!in)
            return p;
        unsigned char b[4096] = {};
        in.read(reinterpret_cast<char*>(b), sizeof(b));
        const auto got = static_cast<std::size_t>(in.gcount());
        auto u16 = [&b](std::size_t at) { return static_cast<std::uint32_t>(b[at] | (b[at + 1] << 8)); };
        auto u32 = [&b](std::size_t at) {
            return static_cast<std::uint32_t>(b[at]) | (static_cast<std::uint32_t>(b[at + 1]) << 8)
                 | (static_cast<std::uint32_t>(b[at + 2]) << 16) | (static_cast<std::uint32_t>(b[at + 3]) << 24);
        };
        if (got < 12 || std::memcmp(b, "RIFF", 4) != 0 || std::memcmp(b + 8, "WAVE", 4) != 0)
            return p;
        bool haveFmt = false;
        std::uint32_t blockAlign = 0;
        std::size_t at = 12;
        while (at + 8 <= got)
        {
            const std::uint32_t size = u32(at + 4);
            if (std::memcmp(b + at, "fmt ", 4) == 0 && at + 24 <= got)
            {
                p.channels = static_cast<int>(u16(at + 10));
                p.sampleRate = u32(at + 12);
                blockAlign = u16(at + 20);
                p.bitsPerSample = static_cast<int>(u16(at + 22));
                haveFmt = true;
            }
            else if (std::memcmp(b + at, "data", 4) == 0)
            {
                // A partial's data size is a placeholder: everything after the chunk's header is its audio.
                const std::uint64_t dataOffset = at + 8;
                if (haveFmt && blockAlign > 0 && p.bytes >= dataOffset)
                {
                    p.readable = true;
                    p.frames = static_cast<std::int64_t>((p.bytes - dataOffset) / blockAlign);
                }
                return p;
            }
            at += 8 + static_cast<std::size_t>(size) + (size & 1u);
        }
        return p;
    }

    std::vector<PartialPrint> findPartials(const std::filesystem::path& folder)
    {
        std::vector<PartialPrint> found;
        std::error_code ec;
        std::filesystem::directory_iterator it(folder, ec);
        if (ec)
            return found;
        for (const auto& entry : it)
        {
            std::error_code typeError;
            if (!entry.is_regular_file(typeError))
                continue;
            if (endsWithIgnoringCase(utf8FromPath(entry.path().filename()), ".partial.wav"))
                found.push_back(inspectPartial(entry.path()));
        }
        std::sort(found.begin(), found.end(), [](const PartialPrint& a, const PartialPrint& b) { return a.path < b.path; });
        return found;
    }
}
