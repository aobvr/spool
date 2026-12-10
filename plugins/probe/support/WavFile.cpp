#include "WavFile.h"

#include <cstring>

namespace spool::probe
{
    namespace
    {
        constexpr std::uint32_t headerBytes = 44;
        // RIFF sizes are 32-bit; a capture stops growing before it would overflow them.
        constexpr std::uint64_t maxDataBytes = 0xFFFF0000ull;

        void put16 (unsigned char* p, std::uint16_t v) noexcept
        {
            p[0] = (unsigned char) (v & 0xff);
            p[1] = (unsigned char) (v >> 8);
        }

        void put32 (unsigned char* p, std::uint32_t v) noexcept
        {
            for (int i = 0; i < 4; ++i)
                p[i] = (unsigned char) ((v >> (8 * i)) & 0xff);
        }

        void makeHeader (unsigned char* h, int channels, std::uint32_t sampleRate, std::uint64_t dataBytes) noexcept
        {
            const auto data = (std::uint32_t) dataBytes;
            const auto blockAlign = (std::uint16_t) (channels * 4);

            std::memcpy (h + 0, "RIFF", 4);
            put32 (h + 4, 36u + data);
            std::memcpy (h + 8, "WAVE", 4);
            std::memcpy (h + 12, "fmt ", 4);
            put32 (h + 16, 16);
            put16 (h + 20, 3); // WAVE_FORMAT_IEEE_FLOAT
            put16 (h + 22, (std::uint16_t) channels);
            put32 (h + 24, sampleRate);
            put32 (h + 28, sampleRate * blockAlign);
            put16 (h + 32, blockAlign);
            put16 (h + 34, 32);
            std::memcpy (h + 36, "data", 4);
            put32 (h + 40, data);
        }

        std::FILE* openForWriting (const std::filesystem::path& path) noexcept
        {
           #ifdef _WIN32
            std::FILE* file = nullptr;
            if (_wfopen_s (&file, path.c_str(), L"wb") != 0)
                return nullptr;
            return file;
           #else
            return std::fopen (path.c_str(), "wb");
           #endif
        }
    }

    bool WavWriter::open (const std::filesystem::path& path, int channelCount, std::uint32_t sampleRate)
    {
        close();

        if (channelCount <= 0 || sampleRate == 0)
            return false;

        file = openForWriting (path);

        if (file == nullptr)
            return false;

        std::setvbuf (file, nullptr, _IOFBF, 1 << 16);
        channels = channelCount;
        framesWritten = 0;
        rate = sampleRate;

        unsigned char header[headerBytes];
        makeHeader (header, channels, rate, 0);

        if (std::fwrite (header, 1, headerBytes, file) != headerBytes)
        {
            std::fclose (file);
            file = nullptr;
            return false;
        }

        return true;
    }

    bool WavWriter::write (const float* interleaved, std::uint64_t frames)
    {
        if (file == nullptr || frames == 0)
            return file != nullptr;

        const auto bytesPerFrame = (std::uint64_t) channels * 4u;

        if ((framesWritten + frames) * bytesPerFrame > maxDataBytes)
            return false;

        const auto count = (std::size_t) (frames * (std::uint64_t) channels);

        if (std::fwrite (interleaved, sizeof (float), count, file) != count)
            return false;

        framesWritten += frames;
        return true;
    }

    void WavWriter::updateHeader()
    {
        if (file == nullptr)
            return;

        unsigned char header[headerBytes];
        makeHeader (header, channels, rate, framesWritten * (std::uint64_t) channels * 4u);

        std::fflush (file);
        const auto end = _ftelli64 (file);
        std::fseek (file, 0, SEEK_SET);
        std::fwrite (header, 1, headerBytes, file);
        _fseeki64 (file, end, SEEK_SET);
        std::fflush (file);
    }

    void WavWriter::close()
    {
        if (file == nullptr)
            return;

        updateHeader();
        std::fclose (file);
        file = nullptr;
    }

    bool writeFloatWav (const std::filesystem::path& path, const float* interleaved, std::uint64_t frames,
                        int channels, std::uint32_t sampleRate)
    {
        WavWriter writer;

        if (! writer.open (path, channels, sampleRate))
            return false;

        const auto ok = writer.write (interleaved, frames);
        writer.close();
        return ok;
    }
}
