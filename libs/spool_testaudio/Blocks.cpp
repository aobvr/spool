#include "spool_testaudio/Blocks.h"

#include "spool_testaudio/Signals.h"

#include <algorithm>
#include <set>
#include <stdexcept>

namespace spool::testaudio
{
    namespace
    {
        std::vector<std::size_t> blocksFromEdges(const std::set<std::size_t>& edges, std::size_t total)
        {
            std::vector<std::size_t> out;
            std::size_t previous = 0;
            for (std::size_t edge : edges)
            {
                if (edge == 0 || edge >= total)
                    continue;
                out.push_back(edge - previous);
                previous = edge;
            }
            if (total > previous)
                out.push_back(total - previous);
            return out;
        }

        // A uniform whole number in [lo, hi].
        std::size_t uniformIn(std::uint64_t& state, std::size_t lo, std::size_t hi)
        {
            const double span = static_cast<double>(hi - lo + 1);
            const auto offset = static_cast<std::size_t>(nextUniform(state) * span);
            return lo + std::min(offset, hi - lo);
        }
    }

    std::vector<std::size_t> fixedBlocks(std::size_t total, std::size_t size)
    {
        if (size == 0)
            throw std::invalid_argument("fixedBlocks: the block size must be positive");
        std::vector<std::size_t> out;
        for (std::size_t done = 0; done < total; done += size)
            out.push_back(std::min(size, total - done));
        return out;
    }

    std::vector<std::size_t> flLikeBlocks(std::size_t total, double sampleRate,
                                          const std::function<double(std::size_t)>& tempoAt, int ppq,
                                          std::size_t bufferSize)
    {
        if (!(sampleRate > 0.0) || ppq <= 0)
            throw std::invalid_argument("flLikeBlocks: need a positive sample rate and PPQ");
        std::set<std::size_t> edges;
        if (bufferSize > 0)
            for (std::size_t e = bufferSize; e < total; e += bufferSize)
                edges.insert(e);

        // The review's model, operation for operation: the position advances by tempo / 60 / fs
        // beats per sample, and the sample after the one where it reaches the next tick starts a block.
        const double tick = 1.0 / static_cast<double>(ppq);
        double beat = 0.0;
        double nextTick = tick;
        for (std::size_t n = 0; n < total; ++n)
        {
            beat += tempoAt(n) / 60.0 / sampleRate;
            if (beat >= nextTick)
            {
                edges.insert(n + 1);
                nextTick += tick;
            }
        }
        return blocksFromEdges(edges, total);
    }

    std::vector<std::size_t> withRandomSplits(std::span<const std::size_t> blocks, double probability,
                                              std::uint64_t seed, std::size_t minLength)
    {
        std::uint64_t state = seed;
        std::vector<std::size_t> out;
        out.reserve(blocks.size() * 2);
        for (std::size_t size : blocks)
        {
            if (size >= std::max<std::size_t>(minLength, 2) && nextUniform(state) < probability)
            {
                const std::size_t first = uniformIn(state, 1, size - 1);
                out.push_back(first);
                out.push_back(size - first);
            }
            else
            {
                out.push_back(size);
            }
        }
        return out;
    }

    std::vector<std::size_t> randomBlocks(std::size_t total, std::size_t minSize, std::size_t maxSize,
                                          std::uint64_t seed)
    {
        if (minSize == 0 || maxSize < minSize)
            throw std::invalid_argument("randomBlocks: need 0 < minSize <= maxSize");
        std::uint64_t state = seed;
        std::vector<std::size_t> out;
        for (std::size_t done = 0; done < total;)
        {
            const std::size_t size = std::min(uniformIn(state, minSize, maxSize), total - done);
            out.push_back(size);
            done += size;
        }
        return out;
    }
}
