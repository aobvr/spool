#pragma once

// Block partitions for core-level tests: lists of block lengths that sum to a total. They follow the
// DSP review's models that produced DESIGN 7.3's sideband table (c_pipeline_lp15.py), so a test of the
// ratio pipeline can run the table's own block patterns.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <vector>

namespace spool::testaudio
{
    // Blocks of `size` samples, the last one shorter if needed.
    [[nodiscard]] std::vector<std::size_t> fixedBlocks(std::size_t total, std::size_t size);

    // FL-like blocks: a block edge after every sample at which the musical position reaches the next
    // tick of a `ppq` grid, the position advancing tempoAt(n) / 60 / sampleRate beats at sample n (so
    // the ticks follow a changing tempo), plus an edge every bufferSize samples (0: none). With the
    // review's tempo ramp, 96 PPQ and 512-sample buffers this is its "FL ticks + 512 buffer" pattern.
    [[nodiscard]] std::vector<std::size_t> flLikeBlocks(std::size_t total, double sampleRate,
                                                        const std::function<double(std::size_t)>& tempoAt,
                                                        int ppq = 96, std::size_t bufferSize = 512);

    // Each block of at least minLength samples is split in two at a random point with the given
    // probability, like automation or MIDI events splitting a block. Deterministic for a seed (the
    // review used numpy's generator, so its exact splits are not reproduced, only their statistics).
    [[nodiscard]] std::vector<std::size_t> withRandomSplits(std::span<const std::size_t> blocks, double probability,
                                                            std::uint64_t seed, std::size_t minLength = 9);

    // Blocks of random lengths in [minSize, maxSize], the last one shorter if needed.
    [[nodiscard]] std::vector<std::size_t> randomBlocks(std::size_t total, std::size_t minSize, std::size_t maxSize,
                                                        std::uint64_t seed);
}
