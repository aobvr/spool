#pragma once

#include <juce_core/juce_core.h>

#include <array>
#include <cstdint>
#include <optional>
#include <vector>

namespace spool::deck
{
    // The Deck's state container (DESIGN 11.2, with 11.1's layout), all little-endian:
    //
    //     "SPLD"  u32 formatVersion
    //     chunks: a four-character id, a u64 length, the bytes
    //
    // MS1 writes SETT (DeckSettings as UTF-8 JSON) and LINK (the linked value and its stamp, MS4's; until then
    // {"value":null,"stamp":0}, or the bytes a state brought). Chunks with any other id are kept in their order and
    // written back unchanged after those two (11.4 rule 4). No audio, ever; a few kilobytes.
    inline constexpr std::uint32_t kDeckStateVersion = 1;

    struct DeckStateChunk
    {
        std::array<char, 4> id{};
        juce::MemoryBlock bytes;
    };

    struct DeckStateData
    {
        std::uint32_t version = kDeckStateVersion;
        std::optional<juce::MemoryBlock> settings;  // SETT
        std::optional<juce::MemoryBlock> link;      // LINK
        std::vector<DeckStateChunk> others;         // every other chunk, in order
    };

    [[nodiscard]] juce::MemoryBlock writeDeckState(const DeckStateData& state);

    // nullopt, with the reason, when the bytes are not a Deck state (wrong magic, a chunk running past the end).
    [[nodiscard]] std::optional<DeckStateData> readDeckState(const void* data, std::size_t size, juce::String& problem);

    // The LINK chunk of a Deck that was never linked.
    [[nodiscard]] juce::MemoryBlock defaultLinkChunk();
}
