#include "fakehost/BlockPlan.h"

#include "spool_testaudio/Blocks.h"

#include <algorithm>
#include <limits>
#include <numeric>
#include <stdexcept>

namespace spool::fakehost
{
    const char* callKindName(CallKind kind) noexcept
    {
        switch (kind)
        {
        case CallKind::Audio: return "audio";
        case CallKind::Flush: return "flush";
        case CallKind::EmptyWithBuses: return "empty with buses";
        case CallKind::NoBuses: return "samples, no buses";
        }
        return "?";
    }

    namespace
    {
        std::int32_t toBlockSize(std::int64_t size)
        {
            if (size <= 0 || size > std::numeric_limits<std::int32_t>::max())
                throw std::invalid_argument("BlockPlan: a block must hold 1 to 2^31 - 1 samples");
            return static_cast<std::int32_t>(size);
        }

        void requireTotal(std::int64_t total)
        {
            if (total < 0)
                throw std::invalid_argument("BlockPlan: the total must not be negative");
        }
    }

    BlockPlan BlockPlan::fromEdges(std::vector<std::int64_t> edges, std::int64_t total)
    {
        std::sort(edges.begin(), edges.end());
        edges.erase(std::unique(edges.begin(), edges.end()), edges.end());
        BlockPlan plan;
        std::int64_t previous = 0;
        for (std::int64_t edge : edges)
        {
            if (edge <= 0 || edge >= total)
                continue;
            plan.calls_.push_back({CallKind::Audio, toBlockSize(edge - previous)});
            previous = edge;
        }
        if (total > previous)
            plan.calls_.push_back({CallKind::Audio, toBlockSize(total - previous)});
        return plan;
    }

    BlockPlan BlockPlan::fixed(std::int64_t total, std::int32_t size)
    {
        requireTotal(total);
        if (size <= 0)
            throw std::invalid_argument("BlockPlan::fixed: the block size must be positive");
        BlockPlan plan;
        for (std::int64_t done = 0; done < total; done += size)
            plan.calls_.push_back({CallKind::Audio, static_cast<std::int32_t>(std::min<std::int64_t>(size, total - done))});
        return plan;
    }

    BlockPlan BlockPlan::flLike(const Transport& transport, std::int64_t total, int ticksPerBeat, std::int32_t bufferSize,
                                bool splitAtJumps, std::int64_t from)
    {
        requireTotal(total);
        if (from < 0)
            throw std::invalid_argument("BlockPlan::flLike: the first sample must not be negative");
        std::vector<std::int64_t> edges;
        if (bufferSize > 0)
        {
            // FL's buffer edges lie on the timeline, at multiples of the buffer size.
            const std::int64_t firstEdge = (from / bufferSize + 1) * bufferSize;
            for (std::int64_t e = firstEdge; e < from + total; e += bufferSize)
                edges.push_back(e - from);
        }
        if (ticksPerBeat > 0)
            for (std::int64_t e : transport.tickEdges(from, from + total, ticksPerBeat))
                edges.push_back(e - from);
        if (splitAtJumps)
            for (const TransportJump& jump : transport.jumps(from + 1, from + total))
                edges.push_back(jump.sample - from);
        return fromEdges(std::move(edges), total);
    }

    BlockPlan BlockPlan::random(std::int64_t total, std::int32_t minSize, std::int32_t maxSize, std::uint64_t seed)
    {
        requireTotal(total);
        if (minSize <= 0 || maxSize < minSize)
            throw std::invalid_argument("BlockPlan::random: need 0 < minSize <= maxSize");
        return fromSizes(testaudio::randomBlocks(static_cast<std::size_t>(total), static_cast<std::size_t>(minSize),
                                                 static_cast<std::size_t>(maxSize), seed));
    }

    BlockPlan BlockPlan::singleSamples(std::int64_t total)
    {
        return fixed(total, 1);
    }

    BlockPlan BlockPlan::fromSizes(std::span<const std::size_t> sizes)
    {
        BlockPlan plan;
        plan.calls_.reserve(sizes.size());
        for (std::size_t size : sizes)
            plan.calls_.push_back({CallKind::Audio, toBlockSize(static_cast<std::int64_t>(size))});
        return plan;
    }

    BlockPlan& BlockPlan::withRandomSplits(double probability, std::uint64_t seed, std::size_t minLength)
    {
        const std::vector<std::size_t> before = audioBlockSizes();
        const std::vector<std::size_t> after = testaudio::withRandomSplits(before, probability, seed, minLength);

        // The split sizes refine the audio blocks in order; flush calls keep their places.
        std::vector<PlannedCall> calls;
        calls.reserve(calls_.size() + (after.size() - before.size()));
        std::size_t next = 0;
        for (const PlannedCall& call : calls_)
        {
            if (call.kind != CallKind::Audio)
            {
                calls.push_back(call);
                continue;
            }
            std::int64_t left = call.samples;
            while (left > 0)
            {
                const auto size = static_cast<std::int64_t>(after.at(next++));
                calls.push_back({CallKind::Audio, toBlockSize(size)});
                left -= size;
            }
        }
        calls_ = std::move(calls);
        return *this;
    }

    BlockPlan& BlockPlan::splitAt(std::span<const std::int64_t> positions)
    {
        std::vector<std::int64_t> sorted(positions.begin(), positions.end());
        std::sort(sorted.begin(), sorted.end());
        std::vector<PlannedCall> calls;
        calls.reserve(calls_.size() + sorted.size());
        std::int64_t start = 0;
        auto it = sorted.begin();
        for (const PlannedCall& call : calls_)
        {
            if (call.kind != CallKind::Audio)
            {
                calls.push_back(call);
                continue;
            }
            const std::int64_t end = start + call.samples;
            std::int64_t from = start;
            for (; it != sorted.end() && *it < end; ++it)
            {
                if (*it <= from)
                    continue;
                calls.push_back({CallKind::Audio, toBlockSize(*it - from)});
                from = *it;
            }
            calls.push_back({CallKind::Audio, toBlockSize(end - from)});
            start = end;
        }
        calls_ = std::move(calls);
        return *this;
    }

    BlockPlan& BlockPlan::flushEvery(std::size_t every, CallKind kind, std::int32_t samples)
    {
        if (every == 0)
            throw std::invalid_argument("BlockPlan::flushEvery: `every` must be positive");
        if (kind == CallKind::Audio)
            throw std::invalid_argument("BlockPlan::flushEvery: the kind must be a flush");
        if (kind == CallKind::NoBuses && samples <= 0)
            throw std::invalid_argument("BlockPlan::flushEvery: a NoBuses call needs samples");
        const PlannedCall flush{kind, kind == CallKind::NoBuses ? samples : 0};
        std::vector<PlannedCall> calls;
        calls.reserve(calls_.size() + calls_.size() / every + 1);
        std::size_t audio = 0;
        for (const PlannedCall& call : calls_)
        {
            calls.push_back(call);
            if (call.kind == CallKind::Audio && ++audio % every == 0)
                calls.push_back(flush);
        }
        calls_ = std::move(calls);
        return *this;
    }

    BlockPlan& BlockPlan::insert(std::size_t index, PlannedCall call)
    {
        if (call.kind == CallKind::Audio || call.kind == CallKind::NoBuses)
            toBlockSize(call.samples);
        else
            call.samples = 0;
        calls_.insert(calls_.begin() + static_cast<std::ptrdiff_t>(std::min(index, calls_.size())), call);
        return *this;
    }

    BlockPlan& BlockPlan::repeat(std::size_t times)
    {
        std::vector<PlannedCall> calls;
        calls.reserve(calls_.size() * times);
        for (std::size_t i = 0; i < times; ++i)
            calls.insert(calls.end(), calls_.begin(), calls_.end());
        calls_ = std::move(calls);
        return *this;
    }

    std::int64_t BlockPlan::audioSamples() const noexcept
    {
        std::int64_t total = 0;
        for (const PlannedCall& call : calls_)
            if (call.kind == CallKind::Audio)
                total += call.samples;
        return total;
    }

    std::size_t BlockPlan::audioBlocks() const noexcept
    {
        return static_cast<std::size_t>(std::count_if(calls_.begin(), calls_.end(),
                                                      [](const PlannedCall& c) { return c.kind == CallKind::Audio; }));
    }

    std::int32_t BlockPlan::maxSamples() const noexcept
    {
        std::int32_t longest = 0;
        for (const PlannedCall& call : calls_)
            longest = std::max(longest, call.samples);
        return longest;
    }

    std::vector<std::size_t> BlockPlan::audioBlockSizes() const
    {
        std::vector<std::size_t> sizes;
        sizes.reserve(calls_.size());
        for (const PlannedCall& call : calls_)
            if (call.kind == CallKind::Audio)
                sizes.push_back(static_cast<std::size_t>(call.samples));
        return sizes;
    }
}
