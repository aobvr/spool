#pragma once

#include "spool_core/Fix.h"
#include "spool_core/SincReader.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

// Print (DESIGN 6.8.1, 6.8.5, 7.1): a print job resamples a stream of source frames by one constant ratio with
// the 128-tap kernel and writes a WAV file at the source's sample rate.
//
//   - Resampler: the streaming constant-ratio resampler. Output frame m is the kernel's read of the source at
//     position m * fromDouble(rate), the exact 64.64 sum a time map would make, so the output does not depend
//     on how the source arrives. Frames are produced as soon as the source frames their kernel reaches have
//     arrived: a constant ratio needs only W frames of lookahead, so nothing is buffered beyond the kernel.
//   - PrintFile: the WAV file, written as <stem>.partial.wav with placeholder sizes, its header patched and the
//     file renamed to <stem>.wav only when the stream is complete. A name that exists gets " (2)", " (3)" and so
//     on, for the partial and for the final name alike: nothing is ever replaced.
//   - outputFrames, checkRate, decideInt24: the length rule, the refusals and the 24-bit rule.
//
// Everything here runs on the caller's thread and none of it is for the audio thread: the print writer is a
// worker (6.11). The file functions use the Win32 API on Windows and POSIX calls elsewhere (O_EXCL, and on macOS
// renamex_np with RENAME_EXCL), which give "create only if new" and "rename only if the target does not exist",
// the two guarantees std::filesystem lacks.

namespace spool::print
{
    // ---- 6.8.1: rates and lengths ----

    // A print takes the amount parameter's whole range, -2400 .. +2400 c (6.2: "prints take the full range").
    inline constexpr double kMinRate = 0.25;
    inline constexpr double kMaxRate = 4.0;

    enum class RateCheck : unsigned char
    {
        Ok,
        Unity,       // exactly 1: a speed of exactly 0 c, "nothing to print at 1.00x" (6.8.2 step 3)
        OutOfRange,  // not finite, or outside [kMinRate, kMaxRate]
    };

    [[nodiscard]] RateCheck checkRate(double rate) noexcept;

    // The length of a print of N source frames: ceil(N / rate) frames (6.8.1), the output frames m whose
    // position m * rate lies before N. A quotient within kCeilSnapEps (2^-20 of a frame) above a whole number
    // counts as that number, the ceilSnap rule of 6.4.1, so a ratio made from cents, a few ulps away from
    // 15/14, gives the length of 15/14 itself: 8,064,000 frames for 3:00 at 48 kHz, and 9,257,143 at 14/15.
    // 0 for N <= 0 or a rate that is not finite and positive.
    [[nodiscard]] std::int64_t outputFrames(std::int64_t sourceFrames, double rate) noexcept;

    // ---- the streaming resampler ----

    // Where a resampler's output goes: the file, or nowhere for a dry run. write() returns false to stop the
    // job (a write error); channel c of the frames is channels[c][0 .. frames).
    class FrameSink
    {
    public:
        virtual ~FrameSink() = default;
        virtual bool write(const float* const* channels, int frames) = 0;
    };

    // A sink that keeps nothing: the dry run that measures a print's peak (6.8.5).
    class NullSink final : public FrameSink
    {
    public:
        bool write(const float* const*, int frames) override
        {
            frames_ += frames;
            return true;
        }
        [[nodiscard]] std::int64_t frames() const noexcept { return frames_; }

    private:
        std::int64_t frames_ = 0;
    };

    // The resampler of one print job. Output frame m is SincReader(SincTable::print()) read at the source
    // position m * fromDouble(rate), with the source reading as zeros before frame 0 and after its last frame.
    // push() hands over source frames in pieces of any size and writes each output frame as soon as every
    // source frame its kernel touches has arrived (W = halfWidth(rate) frames of lookahead); finish() ends the
    // source and writes the rest, up to outputFrames(N, rate) frames in all. The output is the same, bit for
    // bit, however the source is cut into pushes.
    class Resampler
    {
    public:
        // Source frames are accepted in pieces of any size; this many are copied at a time.
        static constexpr int kChunkFrames = 16384;

        // channels: 1 or 2. blockFrames: the most frames one write() to a sink carries. Throws
        // std::invalid_argument when the channel count is not 1 or 2, blockFrames is not positive, or
        // checkRate(rate) is not Ok. Allocates its buffers and fetches SincTable::print(); the first construction
        // in the process builds that table (about 1 MB and 9 ms). So construct a Resampler on the print worker,
        // never on an audio thread (SincTable.h: Threads).
        Resampler(double rate, int channels, int blockFrames = 4096);

        // Hands over source frames: channel c is channels[c][0 .. frames). Returns false if the sink refused a
        // write; the resampler is spent then. Must not be called after finish().
        bool push(const float* const* channels, int frames, FrameSink& sink);

        // Ends the source, writes every remaining output frame and returns whether the sink took them all.
        bool finish(FrameSink& sink);

        // Writes the output frames held for the next full block now, without ending the source (for a stream
        // that pauses, such as an export that stalls). Returns false if the sink refused.
        bool flush(FrameSink& sink);

        [[nodiscard]] double rate() const noexcept { return rate_; }
        [[nodiscard]] int channels() const noexcept { return channels_; }
        [[nodiscard]] bool finished() const noexcept { return finished_; }

        // W, the kernel's half width in source frames at this rate, and the guard each side needs, ceil(W) + 1.
        [[nodiscard]] double halfWidth() const noexcept;
        [[nodiscard]] int reach() const noexcept { return reach_; }

        [[nodiscard]] std::int64_t sourceFrames() const noexcept { return received_; }  // pushed so far
        [[nodiscard]] std::int64_t framesWritten() const noexcept { return written_; }  // handed to the sink

        // The largest and smallest output sample so far, over every channel (0 before any output), and the
        // peak, max |y|.
        [[nodiscard]] float maxSample() const noexcept { return maxSample_; }
        [[nodiscard]] float minSample() const noexcept { return minSample_; }
        [[nodiscard]] double peak() const noexcept;

    private:
        bool emit(FrameSink& sink);
        bool writeBlock(FrameSink& sink);
        void makeRoom();

        double rate_;
        int channels_;
        int blockFrames_;
        SincReader reader_;
        Fix step_;
        int reach_;

        // Source frames held, absolute indices [bufferStart_, bufferEnd_), the zeros before frame 0 and after
        // the last frame included.
        std::vector<float> buffer_[2];
        std::int64_t bufferStart_;
        std::int64_t bufferEnd_ = 0;
        std::int64_t received_ = 0;

        Fix position_{};             // of the next output frame
        std::int64_t produced_ = 0;   // output frames computed
        std::int64_t written_ = 0;    // output frames handed to the sink
        std::int64_t total_ = -1;     // outputFrames(N, rate) once finished
        bool finished_ = false;
        bool failed_ = false;

        std::vector<float> block_[2];
        int blockFill_ = 0;
        float maxSample_ = 0.0f;
        float minSample_ = 0.0f;
    };

    // ---- 6.8.5: formats and the 24-bit rule ----

    enum class SampleFormat : unsigned char
    {
        Float32,  // "mixing: 32-bit float"; keeps overs as they are
        Int24,    // "rekordbox / XDJ-AZ: 24-bit"
    };

    // What to do when a 24-bit print would clip (asked once, with the format).
    enum class OversRule : unsigned char
    {
        Trim,   // trim by the overshoot, stated in the file name: "[24b -2.3dB]"
        Float,  // write 32-bit float instead
    };

    // The 24-bit rule for one print, decided from its exact extremes, which a dry run of the same resampler
    // measures (the written samples are the same floats, so the decision holds for every one of them).
    struct Int24Decision
    {
        SampleFormat format = SampleFormat::Int24;  // Float32 when the Float rule applies
        double gain = 1.0;                          // 10^(-trim / 20): 1 without a trim
        int trimTenthsDb = 0;                       // the trim in tenths of a dB: 23 is "-2.3dB"; 0 without one
        double clipDb = 0.0;                        // how far unity gain goes past 24-bit full scale; 0 if it fits

        [[nodiscard]] bool wouldClip() const noexcept { return clipDb > 0.0; }
        [[nodiscard]] double trimDb() const noexcept { return trimTenthsDb / 10.0; }
        // The overshoot rounded up to a tenth of a dB, as the tile shows it ("24-bit would clip by 2.3 dB").
        [[nodiscard]] int clipTenthsDb() const noexcept;
    };

    // A sample v (in full-scale units, the 24-bit code being round(v * 2^23)) fits 24 bits when it rounds to a
    // code in -8,388,608 .. 8,388,607. A tie is counted as a clip, whichever way the rounding would go.
    [[nodiscard]] bool fitsInt24(double maxSample, double minSample, double gain) noexcept;

    // Prints are unity gain, never limited or normalised (X8). The one exception is the user's own rule for a
    // 24-bit print that would clip: Trim lowers it by the overshoot in whole tenths of a dB, rounded up, so the
    // name states the exact gain applied and no sample clips; Float writes it as 32-bit float instead.
    [[nodiscard]] Int24Decision decideInt24(double maxSample, double minSample, OversRule overs) noexcept;

    // ---- the file ----

    struct WavSpec
    {
        std::uint32_t sampleRate = 48000;
        int channels = 2;  // 1 or 2
        SampleFormat format = SampleFormat::Float32;
        double gain = 1.0; // applied to Int24 samples only (the 24-bit trim); float prints are written as they are
    };

    // The header PrintFile writes: 44 bytes for Int24 (WAVE_FORMAT_PCM), 58 for Float32 (WAVE_FORMAT_IEEE_FLOAT,
    // an 18-byte fmt chunk and a fact chunk). No other chunk, so no tempo metadata (6.8.5).
    [[nodiscard]] std::uint32_t headerBytes(SampleFormat format) noexcept;
    [[nodiscard]] std::uint32_t bytesPerFrame(SampleFormat format, int channels) noexcept;

    // Whether a print of this many frames fits a RIFF file (4 GiB). RF64 is not written.
    [[nodiscard]] bool fitsInWav(std::int64_t frames, SampleFormat format, int channels) noexcept;

    // UTF-8 text as a path (std::filesystem would read a narrow string in the ANSI code page).
    [[nodiscard]] std::filesystem::path pathFromUtf8(std::string_view utf8);
    [[nodiscard]] std::string utf8FromPath(const std::filesystem::path& path);

    // The partial and final names of a stem: "<stem>.partial.wav" and "<stem>.wav", or with " (n)" after the
    // stem for n >= 2.
    [[nodiscard]] std::filesystem::path partialName(const std::filesystem::path& folder, std::string_view stemUtf8, int n);
    [[nodiscard]] std::filesystem::path finalName(const std::filesystem::path& folder, std::string_view stemUtf8, int n);

    // A WAV file being printed (6.8.1, "Atomic naming"):
    //   open()    creates <stem>.partial.wav (or <stem> (n).partial.wav when that exists) only if it is new, and
    //             writes a header whose sizes are 0, placeholders;
    //   write()   appends frames: float32 as they are, int24 times the gain, rounded to nearest (ties to even);
    //   finish()  writes the last bytes, patches the header's sizes, flushes the file to disk and renames it to
    //             <stem>.wav, or <stem> (n).wav for the first n whose name is free. A rename never replaces a
    //             file, so two prints that finish at once with the same name both keep their audio.
    // A crash at any point before the rename leaves only the .partial.wav, with placeholder sizes: never a
    // complete-looking print. abandon() leaves the same (it is what a Deck destroyed mid-print does); discard()
    // deletes the partial (a cancel, or an error). The destructor discards an unfinished file.
    class PrintFile final : public FrameSink
    {
    public:
        PrintFile() = default;
        ~PrintFile() override;
        PrintFile(const PrintFile&) = delete;
        PrintFile& operator=(const PrintFile&) = delete;

        // Returns false with error() set when the folder does not exist or no partial name could be created
        // (counters up to kMaxCounter are tried).
        bool open(const std::filesystem::path& folder, std::string_view stemUtf8, const WavSpec& spec);

        bool write(const float* const* channels, int frames) override;

        // Returns false with error() set if the file could not be completed; the partial is then deleted.
        bool finish();

        void abandon();
        void discard();

#if defined(_WIN32)
        [[nodiscard]] bool isOpen() const noexcept { return handle_ != nullptr; }
#else
        [[nodiscard]] bool isOpen() const noexcept { return fd_ >= 0; }
#endif
        [[nodiscard]] const std::filesystem::path& partialPath() const noexcept { return partialPath_; }
        [[nodiscard]] const std::filesystem::path& finalPath() const noexcept { return finalPath_; }
        [[nodiscard]] std::int64_t framesWritten() const noexcept { return frames_; }
        // Int24 samples clamped to the format's range, and non-finite samples written as 0: none when the
        // 24-bit rule did its job.
        [[nodiscard]] std::uint64_t clippedSamples() const noexcept { return clipped_; }
        [[nodiscard]] const std::string& error() const noexcept { return error_; }

        static constexpr int kMaxCounter = 9999;
        // Bytes collected before each write to the file.
        static constexpr std::size_t kBufferBytes = std::size_t{1} << 20;

    private:
        bool flushBuffer();
        bool writeAt(std::uint64_t offset, std::uint32_t value);
        void closeHandle() noexcept;
        void fail(std::string message);

#if defined(_WIN32)
        void* handle_ = nullptr;  // a Win32 HANDLE
#else
        int fd_ = -1;             // a file descriptor
#endif
        WavSpec spec_{};
        std::string stem_;
        std::filesystem::path folder_;
        std::filesystem::path partialPath_;
        std::filesystem::path finalPath_;
        std::vector<unsigned char> buffer_;
        std::size_t bufferFill_ = 0;
        std::int64_t frames_ = 0;
        std::uint64_t dataBytes_ = 0;
        std::uint64_t clipped_ = 0;
        std::string error_;
    };

    // A .partial.wav found in a folder: a print that never finished (a crash, or a Deck closed mid-print),
    // listed in the Print panel with its length and "incomplete" (6.8.1). Its sizes are placeholders, so the
    // length comes from the file's size.
    struct PartialPrint
    {
        std::filesystem::path path;
        std::uint64_t bytes = 0;
        bool readable = false;  // its header's fmt and data chunks were found
        std::uint32_t sampleRate = 0;
        int channels = 0;
        int bitsPerSample = 0;
        std::int64_t frames = 0;  // whole frames after the header

        [[nodiscard]] double seconds() const noexcept
        {
            return sampleRate > 0 ? static_cast<double>(frames) / sampleRate : 0.0;
        }
    };

    [[nodiscard]] PartialPrint inspectPartial(const std::filesystem::path& file);

    // The *.partial.wav files directly inside a folder, sorted by name; empty if the folder does not exist.
    [[nodiscard]] std::vector<PartialPrint> findPartials(const std::filesystem::path& folder);
}
