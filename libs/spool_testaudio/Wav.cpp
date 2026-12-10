#include "spool_testaudio/Wav.h"

#include <array>
#include <bit>
#include <cmath>
#include <format>
#include <fstream>
#include <limits>

namespace spool::testaudio
{
    namespace
    {
        constexpr std::uint16_t kFormatPcm = 1;
        constexpr std::uint16_t kFormatFloat = 3;
        constexpr std::uint16_t kFormatExtensible = 0xFFFE;

        // The KSDATAFORMAT_SUBTYPE GUIDs of WAVE_FORMAT_EXTENSIBLE: the format code, then these 14 bytes.
        constexpr std::array<std::uint8_t, 14> kGuidTail{0x00, 0x00, 0x00, 0x00, 0x10, 0x00, 0x80,
                                                         0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71};

        std::uint32_t byteAt(std::span<const std::byte> b, std::size_t at)
        {
            return static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(b[at]));
        }

        std::uint16_t readU16(std::span<const std::byte> b, std::size_t at)
        {
            return static_cast<std::uint16_t>(byteAt(b, at) | (byteAt(b, at + 1) << 8));
        }

        std::uint32_t readU32(std::span<const std::byte> b, std::size_t at)
        {
            return byteAt(b, at) | (byteAt(b, at + 1) << 8) | (byteAt(b, at + 2) << 16) | (byteAt(b, at + 3) << 24);
        }

        std::uint64_t readU64(std::span<const std::byte> b, std::size_t at)
        {
            return static_cast<std::uint64_t>(readU32(b, at)) | (static_cast<std::uint64_t>(readU32(b, at + 4)) << 32);
        }

        bool tagIs(std::span<const std::byte> b, std::size_t at, std::string_view tag)
        {
            for (std::size_t i = 0; i < 4; ++i)
                if (byteAt(b, at + i) != static_cast<std::uint8_t>(tag[i]))
                    return false;
            return true;
        }

        std::string tagText(std::span<const std::byte> b, std::size_t at)
        {
            std::string s;
            for (std::size_t i = 0; i < 4; ++i)
            {
                const auto c = static_cast<char>(byteAt(b, at + i));
                s += (c >= 0x20 && c < 0x7F) ? c : '?';
            }
            return s;
        }

        std::string displayPath(const std::filesystem::path& path)
        {
            const std::u8string text = path.u8string();
            return std::string(reinterpret_cast<const char*>(text.data()), text.size());
        }

        struct Fmt
        {
            SampleFormat format = SampleFormat::Float32;
            unsigned channels = 0;
            std::uint32_t sampleRate = 0;
            unsigned blockAlign = 0;
            bool extensible = false;
        };

        Fmt parseFmt(std::span<const std::byte> body)
        {
            if (body.size() < 16)
                throw WavError("the fmt chunk is shorter than 16 bytes");
            Fmt fmt;
            std::uint16_t code = readU16(body, 0);
            fmt.channels = readU16(body, 2);
            fmt.sampleRate = readU32(body, 4);
            fmt.blockAlign = readU16(body, 12);
            if (code == kFormatExtensible)
            {
                if (body.size() < 40)
                    throw WavError("the WAVE_FORMAT_EXTENSIBLE fmt chunk is shorter than 40 bytes");
                code = readU16(body, 24);
                for (std::size_t i = 0; i < kGuidTail.size(); ++i)
                    if (byteAt(body, 26 + i) != kGuidTail[i])
                        throw WavError("unsupported WAVE_FORMAT_EXTENSIBLE sub-format");
                fmt.extensible = true;
            }
            if (fmt.channels == 0)
                throw WavError("the fmt chunk declares no channels");
            if (fmt.sampleRate == 0)
                throw WavError("the fmt chunk declares a sample rate of 0");
            if (fmt.blockAlign == 0 || fmt.blockAlign % fmt.channels != 0)
                throw WavError(std::format("block align {} does not fit {} channels", fmt.blockAlign, fmt.channels));

            const unsigned container = fmt.blockAlign / fmt.channels;
            if (code == kFormatPcm)
            {
                switch (container)
                {
                case 1: fmt.format = SampleFormat::Int8; break;
                case 2: fmt.format = SampleFormat::Int16; break;
                case 3: fmt.format = SampleFormat::Int24; break;
                case 4: fmt.format = SampleFormat::Int32; break;
                default: throw WavError(std::format("unsupported PCM sample size of {} bytes", container));
                }
            }
            else if (code == kFormatFloat)
            {
                switch (container)
                {
                case 4: fmt.format = SampleFormat::Float32; break;
                case 8: fmt.format = SampleFormat::Float64; break;
                default: throw WavError(std::format("unsupported float sample size of {} bytes", container));
                }
            }
            else
            {
                throw WavError(std::format("unsupported WAV format tag {}", code));
            }
            return fmt;
        }

        double decodeSample(std::span<const std::byte> b, std::size_t at, SampleFormat format)
        {
            switch (format)
            {
            case SampleFormat::Int8:
                return (static_cast<double>(byteAt(b, at)) - 128.0) / 128.0;
            case SampleFormat::Int16:
                return static_cast<double>(static_cast<std::int16_t>(readU16(b, at))) / 32768.0;
            case SampleFormat::Int24:
            {
                std::int32_t v = static_cast<std::int32_t>(byteAt(b, at) | (byteAt(b, at + 1) << 8) | (byteAt(b, at + 2) << 16));
                if (v & 0x800000)
                    v -= 0x1000000;
                return static_cast<double>(v) / 8388608.0;
            }
            case SampleFormat::Int32:
                return static_cast<double>(static_cast<std::int32_t>(readU32(b, at))) / 2147483648.0;
            case SampleFormat::Float32:
                return static_cast<double>(std::bit_cast<float>(readU32(b, at)));
            case SampleFormat::Float64:
                return std::bit_cast<double>(readU64(b, at));
            }
            return 0.0;
        }

        unsigned bytesPerSample(SampleFormat format)
        {
            return static_cast<unsigned>(bitsPerSample(format) / 8);
        }

        void put16(std::vector<std::byte>& out, std::uint32_t v)
        {
            out.push_back(static_cast<std::byte>(v & 0xFF));
            out.push_back(static_cast<std::byte>((v >> 8) & 0xFF));
        }

        void put32(std::vector<std::byte>& out, std::uint32_t v)
        {
            for (int i = 0; i < 4; ++i)
                out.push_back(static_cast<std::byte>((v >> (8 * i)) & 0xFF));
        }

        void putTag(std::vector<std::byte>& out, std::string_view tag)
        {
            for (char c : tag)
                out.push_back(static_cast<std::byte>(c));
        }

        // v * scale rounded to nearest (ties to even) and clipped to [lo, hi]; counts clipping.
        std::int32_t quantise(double v, double scale, double lo, double hi, std::size_t& clipped)
        {
            if (std::isnan(v))
            {
                ++clipped;
                return 0;
            }
            double q = std::nearbyint(v * scale);
            if (q > hi)
            {
                q = hi;
                ++clipped;
            }
            else if (q < lo)
            {
                q = lo;
                ++clipped;
            }
            return static_cast<std::int32_t>(q);
        }
    }

    std::string_view formatName(SampleFormat format) noexcept
    {
        switch (format)
        {
        case SampleFormat::Int8: return "int8";
        case SampleFormat::Int16: return "int16";
        case SampleFormat::Int24: return "int24";
        case SampleFormat::Int32: return "int32";
        case SampleFormat::Float32: return "float32";
        case SampleFormat::Float64: return "float64";
        }
        return "unknown";
    }

    std::optional<SampleFormat> parseFormatName(std::string_view name) noexcept
    {
        for (auto format : {SampleFormat::Int8, SampleFormat::Int16, SampleFormat::Int24, SampleFormat::Int32,
                            SampleFormat::Float32, SampleFormat::Float64})
            if (formatName(format) == name)
                return format;
        return std::nullopt;
    }

    int bitsPerSample(SampleFormat format) noexcept
    {
        switch (format)
        {
        case SampleFormat::Int8: return 8;
        case SampleFormat::Int16: return 16;
        case SampleFormat::Int24: return 24;
        case SampleFormat::Int32: return 32;
        case SampleFormat::Float32: return 32;
        case SampleFormat::Float64: return 64;
        }
        return 0;
    }

    WavFile parseWav(std::span<const std::byte> bytes)
    {
        if (bytes.size() < 12)
            throw WavError("not a WAV file: shorter than a RIFF header");
        if (tagIs(bytes, 0, "RF64"))
            throw WavError("RF64 files are not supported");
        if (!tagIs(bytes, 0, "RIFF"))
            throw WavError("not a RIFF file");
        if (!tagIs(bytes, 8, "WAVE"))
            throw WavError("not a WAVE file");

        WavFile file;
        file.fileBytes = bytes.size();
        auto incomplete = [&file](std::string problem) {
            if (file.headerComplete)
                file.headerProblem = std::move(problem);
            file.headerComplete = false;
        };

        const std::uint64_t riffSize = readU32(bytes, 4);
        const bool riffSizeMatches = riffSize + 8 == bytes.size();
        if (!riffSizeMatches)
            incomplete(std::format("the RIFF size says {} bytes follow it, but {} do", riffSize, bytes.size() - 8));

        // Walk the chunks. A data chunk whose size is a placeholder (0xFFFFFFFF, larger than what is
        // left, or 0 in a file whose RIFF size is also wrong) holds everything to the end of the file.
        bool haveFmt = false;
        Fmt fmt;
        bool haveData = false;
        std::size_t dataOffset = 0;
        std::size_t dataBytes = 0;
        std::size_t at = 12;
        while (at + 8 <= bytes.size())
        {
            const std::uint32_t size = readU32(bytes, at + 4);
            const std::size_t body = at + 8;
            const std::size_t available = bytes.size() - body;
            if (tagIs(bytes, at, "fmt "))
            {
                if (size > available)
                    throw WavError("the fmt chunk is cut short");
                fmt = parseFmt(bytes.subspan(body, size));
                haveFmt = true;
            }
            else if (tagIs(bytes, at, "data"))
            {
                haveData = true;
                dataOffset = body;
                if (size == 0xFFFFFFFFu || size > available)
                {
                    incomplete(std::format("the data chunk says {} bytes, but {} follow it", size, available));
                    dataBytes = available;
                    break;
                }
                if (size == 0 && available > 0 && !riffSizeMatches)
                {
                    incomplete(std::format("the data chunk says 0 bytes, but {} follow it", available));
                    dataBytes = available;
                    break;
                }
                dataBytes = size;
            }
            else if (size > available)
            {
                incomplete(std::format("the '{}' chunk runs past the end of the file", tagText(bytes, at)));
                break;
            }
            at = body + size + (size & 1u); // chunks are padded to an even size
        }
        if (!haveFmt)
            throw WavError("no fmt chunk");
        if (!haveData)
            throw WavError("no data chunk");

        file.format = fmt.format;
        file.extensible = fmt.extensible;
        file.audio.sampleRate = static_cast<double>(fmt.sampleRate);
        const std::size_t frames = dataBytes / fmt.blockAlign;
        if (dataBytes % fmt.blockAlign != 0)
            incomplete(std::format("the data chunk ends {} bytes into a frame", dataBytes % fmt.blockAlign));

        const unsigned sampleBytes = bytesPerSample(fmt.format);
        file.audio.channels.assign(fmt.channels, std::vector<double>(frames));
        for (std::size_t frame = 0; frame < frames; ++frame)
        {
            const std::size_t frameAt = dataOffset + frame * fmt.blockAlign;
            for (unsigned c = 0; c < fmt.channels; ++c)
                file.audio.channels[c][frame] = decodeSample(bytes, frameAt + c * sampleBytes, fmt.format);
        }
        return file;
    }

    WavFile readWav(const std::filesystem::path& path)
    {
        std::ifstream in(path, std::ios::binary);
        if (!in)
            throw WavError(std::format("cannot open {}", displayPath(path)));
        in.seekg(0, std::ios::end);
        const std::streamoff size = in.tellg();
        if (size < 0)
            throw WavError(std::format("cannot read {}", displayPath(path)));
        in.seekg(0, std::ios::beg);
        std::vector<std::byte> bytes(static_cast<std::size_t>(size));
        if (size > 0 && !in.read(reinterpret_cast<char*>(bytes.data()), size))
            throw WavError(std::format("cannot read {}", displayPath(path)));
        try
        {
            return parseWav(bytes);
        }
        catch (const WavError& e)
        {
            throw WavError(std::format("{}: {}", displayPath(path), e.what()));
        }
    }

    std::vector<std::byte> encodeWav(const Audio& audio, SampleFormat format, std::size_t* clippedSamples)
    {
        if (format != SampleFormat::Int16 && format != SampleFormat::Int24 && format != SampleFormat::Float32
            && format != SampleFormat::Float64)
            throw WavError(std::format("writing {} is not supported", formatName(format)));
        if (audio.channels.empty())
            throw WavError("no channels to write");
        if (audio.channels.size() > 0xFFFF)
            throw WavError("too many channels for a WAV file");
        const std::size_t frames = audio.frames();
        for (const auto& channel : audio.channels)
            if (channel.size() != frames)
                throw WavError("the channels have different lengths");
        if (!(audio.sampleRate > 0.0) || audio.sampleRate != std::floor(audio.sampleRate)
            || audio.sampleRate > 4294967295.0)
            throw WavError(std::format("a WAV file needs a whole positive sample rate, not {}", audio.sampleRate));

        const bool isFloat = format == SampleFormat::Float32 || format == SampleFormat::Float64;
        const auto channels = static_cast<std::uint32_t>(audio.channels.size());
        const std::uint32_t sampleBytes = bytesPerSample(format);
        const std::uint32_t blockAlign = channels * sampleBytes;
        const auto rate = static_cast<std::uint32_t>(audio.sampleRate);
        const std::uint32_t fmtSize = isFloat ? 18 : 16;
        const std::uint32_t factSize = isFloat ? 12 : 0;
        const std::uint64_t dataBytes = static_cast<std::uint64_t>(frames) * blockAlign;
        // "WAVE", the fmt chunk, the fact chunk (float only) and the data chunk's header.
        const std::uint64_t headerBytes = std::uint64_t{4} + std::uint64_t{8} + fmtSize + factSize + std::uint64_t{8};
        const std::uint64_t riffSize = headerBytes + dataBytes + (dataBytes & 1u);
        constexpr std::uint64_t kLargestRiff = 0xFFFFFFFFull;
        if (riffSize > kLargestRiff || blockAlign > 0xFFFFu)
            throw WavError("too much audio for a RIFF file");

        std::vector<std::byte> out;
        out.reserve(static_cast<std::size_t>(riffSize + 8));
        putTag(out, "RIFF");
        put32(out, static_cast<std::uint32_t>(riffSize));
        putTag(out, "WAVE");
        putTag(out, "fmt ");
        put32(out, fmtSize);
        put16(out, isFloat ? kFormatFloat : kFormatPcm);
        put16(out, channels);
        put32(out, rate);
        put32(out, rate * blockAlign);
        put16(out, blockAlign);
        put16(out, sampleBytes * 8);
        if (isFloat)
        {
            put16(out, 0); // cbSize
            putTag(out, "fact");
            put32(out, 4);
            put32(out, static_cast<std::uint32_t>(frames));
        }
        putTag(out, "data");
        put32(out, static_cast<std::uint32_t>(dataBytes));

        std::size_t clipped = 0;
        for (std::size_t frame = 0; frame < frames; ++frame)
        {
            for (const auto& channel : audio.channels)
            {
                const double v = channel[frame];
                switch (format)
                {
                case SampleFormat::Int16:
                    put16(out, static_cast<std::uint32_t>(quantise(v, 32768.0, -32768.0, 32767.0, clipped)) & 0xFFFFu);
                    break;
                case SampleFormat::Int24:
                {
                    const auto q = static_cast<std::uint32_t>(quantise(v, 8388608.0, -8388608.0, 8388607.0, clipped));
                    out.push_back(static_cast<std::byte>(q & 0xFF));
                    out.push_back(static_cast<std::byte>((q >> 8) & 0xFF));
                    out.push_back(static_cast<std::byte>((q >> 16) & 0xFF));
                    break;
                }
                case SampleFormat::Float32:
                    put32(out, std::bit_cast<std::uint32_t>(static_cast<float>(v)));
                    break;
                case SampleFormat::Float64:
                {
                    const auto bits = std::bit_cast<std::uint64_t>(v);
                    put32(out, static_cast<std::uint32_t>(bits & 0xFFFFFFFFu));
                    put32(out, static_cast<std::uint32_t>(bits >> 32));
                    break;
                }
                default:
                    break;
                }
            }
        }
        if (dataBytes & 1u)
            out.push_back(std::byte{0});
        if (clippedSamples != nullptr)
            *clippedSamples = clipped;
        return out;
    }

    std::size_t writeWav(const std::filesystem::path& path, const Audio& audio, SampleFormat format)
    {
        std::size_t clipped = 0;
        const auto bytes = encodeWav(audio, format, &clipped);
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        if (!out)
            throw WavError(std::format("cannot create {}", displayPath(path)));
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        out.close();
        if (!out)
            throw WavError(std::format("cannot write {}", displayPath(path)));
        return clipped;
    }
}
