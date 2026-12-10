#include "DeckState.h"

#include <cstring>

namespace spool::deck
{
    namespace
    {
        constexpr char kMagic[4] = {'S', 'P', 'L', 'D'};
        constexpr std::array<char, 4> kSettingsId = {'S', 'E', 'T', 'T'};
        constexpr std::array<char, 4> kLinkId = {'L', 'I', 'N', 'K'};

        void putU32(juce::MemoryOutputStream& out, std::uint32_t value)
        {
            out.writeInt(static_cast<int>(value)); // JUCE writes little-endian
        }

        void putChunk(juce::MemoryOutputStream& out, const std::array<char, 4>& id, const juce::MemoryBlock& bytes)
        {
            out.write(id.data(), id.size());
            out.writeInt64(static_cast<juce::int64>(bytes.getSize()));
            out.write(bytes.getData(), bytes.getSize());
        }

        std::uint32_t readU32(const unsigned char* p) noexcept
        {
            return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8)
                   | (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
        }

        std::uint64_t readU64(const unsigned char* p) noexcept
        {
            return static_cast<std::uint64_t>(readU32(p)) | (static_cast<std::uint64_t>(readU32(p + 4)) << 32);
        }
    }

    juce::MemoryBlock writeDeckState(const DeckStateData& state)
    {
        juce::MemoryOutputStream out;
        out.write(kMagic, sizeof(kMagic));
        putU32(out, state.version);
        if (state.settings.has_value())
            putChunk(out, kSettingsId, *state.settings);
        if (state.link.has_value())
            putChunk(out, kLinkId, *state.link);
        for (const auto& chunk : state.others)
            putChunk(out, chunk.id, chunk.bytes);
        return out.getMemoryBlock();
    }

    std::optional<DeckStateData> readDeckState(const void* data, std::size_t size, juce::String& problem)
    {
        const auto* bytes = static_cast<const unsigned char*>(data);
        if (bytes == nullptr || size < 8 || std::memcmp(bytes, kMagic, sizeof(kMagic)) != 0)
        {
            problem = "not a Spool Deck state (no SPLD header)";
            return std::nullopt;
        }

        DeckStateData state;
        state.version = readU32(bytes + 4);
        std::size_t at = 8;
        while (at < size)
        {
            if (size - at < 12)
            {
                problem = "a chunk header runs past the end of the state";
                return std::nullopt;
            }
            std::array<char, 4> id{};
            std::memcpy(id.data(), bytes + at, 4);
            const std::uint64_t length = readU64(bytes + at + 4);
            at += 12;
            if (length > size - at)
            {
                problem = "a chunk runs past the end of the state";
                return std::nullopt;
            }
            juce::MemoryBlock chunk(bytes + at, static_cast<std::size_t>(length));
            at += static_cast<std::size_t>(length);

            if (id == kSettingsId && !state.settings.has_value())
                state.settings = std::move(chunk);
            else if (id == kLinkId && !state.link.has_value())
                state.link = std::move(chunk);
            else
                state.others.push_back({id, std::move(chunk)});
        }
        return state;
    }

    juce::MemoryBlock defaultLinkChunk()
    {
        static constexpr char kDefault[] = "{\"value\":null,\"stamp\":0}";
        return juce::MemoryBlock(kDefault, sizeof(kDefault) - 1);
    }
}
