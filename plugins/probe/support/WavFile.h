#pragma once

#include <cstdint>
#include <cstdio>
#include <filesystem>

namespace spool::probe
{
    // A 32-bit float WAV written as it streams: the header goes out first with zero sizes and is
    // patched by updateHeader() and close(), so a file cut off by a crash still opens up to its
    // last header update. Used for the effect's input capture and the window's drag-test file.
    class WavWriter
    {
    public:
        WavWriter() = default;
        ~WavWriter() { close(); }

        WavWriter (const WavWriter&) = delete;
        WavWriter& operator= (const WavWriter&) = delete;

        bool open (const std::filesystem::path& path, int channels, std::uint32_t sampleRate);
        bool write (const float* interleaved, std::uint64_t frames);
        void updateHeader();
        void close();

        bool isOpen() const noexcept { return file != nullptr; }
        std::uint64_t frames() const noexcept { return framesWritten; }
        int channelCount() const noexcept { return channels; }

    private:
        std::FILE* file = nullptr;
        int channels = 0;
        std::uint32_t rate = 0;
        std::uint64_t framesWritten = 0;
    };

    // Writes a whole float WAV at once.
    bool writeFloatWav (const std::filesystem::path& path, const float* interleaved, std::uint64_t frames,
                        int channels, std::uint32_t sampleRate);
}
