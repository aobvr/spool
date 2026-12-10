#pragma once

// WAV files for the tests and the tools.
//
// Reads 8, 16, 24 and 32-bit PCM and 32 and 64-bit float, plain or WAVE_FORMAT_EXTENSIBLE, skipping
// chunks it does not need. Writes 16 and 24-bit PCM and 32 and 64-bit float. Samples are held as
// doubles, which hold every one of those formats exactly, so a float32 file read and written back is
// identical bit for bit.
//
// Integer scaling is symmetric between reading and writing: an n-bit sample s is s / 2^(n-1), and
// writing multiplies by 2^(n-1), rounds to nearest (ties to even) and clips to the format's range.

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace spool::testaudio
{
    enum class SampleFormat
    {
        Int8,    // unsigned 8-bit PCM (read only)
        Int16,
        Int24,
        Int32,   // read only
        Float32,
        Float64,
    };

    // "int8", "int16", "int24", "int32", "float32", "float64".
    [[nodiscard]] std::string_view formatName(SampleFormat format) noexcept;
    [[nodiscard]] std::optional<SampleFormat> parseFormatName(std::string_view name) noexcept;
    [[nodiscard]] int bitsPerSample(SampleFormat format) noexcept;

    // Audio of one or more channels at one sample rate. Every channel has the same length.
    struct Audio
    {
        double sampleRate = 0.0;
        std::vector<std::vector<double>> channels;

        [[nodiscard]] std::size_t frames() const noexcept { return channels.empty() ? 0 : channels.front().size(); }
        [[nodiscard]] std::size_t channelCount() const noexcept { return channels.size(); }
    };

    class WavError : public std::runtime_error
    {
    public:
        using std::runtime_error::runtime_error;
    };

    struct WavFile
    {
        Audio audio;
        SampleFormat format = SampleFormat::Float32;
        bool extensible = false; // the format came from WAVE_FORMAT_EXTENSIBLE

        // True when the RIFF size is the file size less 8 and the data chunk's size is the number of
        // sample bytes that follow it. A writer that stopped before finishing leaves a placeholder in
        // either; the samples present are still read, whole frames only.
        bool headerComplete = true;
        std::string headerProblem; // what is wrong when headerComplete is false

        std::uint64_t fileBytes = 0;
    };

    // Throws WavError for anything that is not a WAV file of a supported format.
    [[nodiscard]] WavFile readWav(const std::filesystem::path& path);
    [[nodiscard]] WavFile parseWav(std::span<const std::byte> bytes);

    // The complete file: RIFF header, "fmt " (WAVE_FORMAT_PCM or WAVE_FORMAT_IEEE_FLOAT), "fact" for
    // float formats, and "data". Int8 and Int32 are not written. clippedSamples, if given, receives
    // the number of samples clipped to an integer format's range. Throws WavError if the audio has no
    // channels, channels of different lengths, a sample rate that is not a positive whole number, or
    // more data than a RIFF file can hold.
    [[nodiscard]] std::vector<std::byte> encodeWav(const Audio& audio, SampleFormat format,
                                                   std::size_t* clippedSamples = nullptr);

    // encodeWav() written to path; returns the number of clipped samples. Throws WavError on failure.
    std::size_t writeWav(const std::filesystem::path& path, const Audio& audio, SampleFormat format);
}
