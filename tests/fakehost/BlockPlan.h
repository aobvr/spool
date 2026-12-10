#pragma once

// The block plan of a fake-host run (DESIGN 13.1, 13.4; PLAN T1.03): the sequence of process() calls,
// each an audio block of some length or one of the flush calls hosts make.
//
//   fixed N           blocks of N samples
//   FL-like           a block edge at every tick of the playing transport's 96-PPQ grid and at every
//                     512-sample buffer edge (the DSP review's model of FL, DESIGN 7.3 and 10.1), plus
//                     the transport's jumps
//   random splits     any plan with blocks split at random points, like automation and MIDI events
//   random            blocks of random lengths
//   single samples    every block one sample long
//   flushes           numSamples 0 with no buses (VST3's parameter flush), numSamples 0 with the buses,
//                     and calls with samples but no buses (reported from Live, DESIGN 10.2)
//
// Positions in a plan are relative to its first sample; a run places that sample on the transport's
// timeline (Run::startSample).

#include "fakehost/Transport.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace spool::fakehost
{
    enum class CallKind : std::uint8_t
    {
        Audio,           // numSamples > 0 with every audio bus: a normal block
        Flush,           // numSamples 0 and no audio buses: parameters only (VST3's flush)
        EmptyWithBuses,  // numSamples 0 with the audio buses present
        NoBuses,         // numSamples > 0 and no audio buses; the host's time does not advance
    };

    [[nodiscard]] const char* callKindName(CallKind kind) noexcept;

    struct PlannedCall
    {
        CallKind kind = CallKind::Audio;
        std::int32_t samples = 0;  // numSamples of the call
    };

    class BlockPlan
    {
    public:
        BlockPlan() = default;

        // --- Plans.

        // Blocks of `size` samples, the last one shorter if needed.
        [[nodiscard]] static BlockPlan fixed(std::int64_t total, std::int32_t size);
        // FL's blocks: an edge at every sample where the playing transport has passed a tick of a
        // ticksPerBeat grid, at every multiple of bufferSize on the timeline (0: none), and, unless
        // splitAtJumps is false, at every jump (start, stop, seek, wrap). `from` is the timeline sample
        // of the plan's first sample. An edge falls on the first sample whose position has reached the
        // tick; spool_testaudio's flLikeBlocks(), the review's floating-point sum, puts it one sample
        // later where a tick falls exactly on a sample, and agrees everywhere else.
        [[nodiscard]] static BlockPlan flLike(const Transport& transport, std::int64_t total, int ticksPerBeat = 96,
                                              std::int32_t bufferSize = 512, bool splitAtJumps = true,
                                              std::int64_t from = 0);
        // Blocks of random lengths in [minSize, maxSize] from a fixed generator, the last one shorter.
        [[nodiscard]] static BlockPlan random(std::int64_t total, std::int32_t minSize, std::int32_t maxSize,
                                              std::uint64_t seed);
        // Every block one sample long.
        [[nodiscard]] static BlockPlan singleSamples(std::int64_t total);
        // Audio blocks of the given lengths.
        [[nodiscard]] static BlockPlan fromSizes(std::span<const std::size_t> sizes);

        // --- Changes to a plan. Each returns the plan, so they chain.

        // Each audio block of at least minLength samples is split in two at a random point with the
        // given probability (spool_testaudio's withRandomSplits; flush calls stay where they are).
        BlockPlan& withRandomSplits(double probability, std::uint64_t seed, std::size_t minLength = 9);
        // Audio blocks are also split at these plan positions (for example a transport's jumps).
        BlockPlan& splitAt(std::span<const std::int64_t> positions);
        // After every `every` audio blocks, a call of this kind (samples is used by NoBuses only).
        BlockPlan& flushEvery(std::size_t every, CallKind kind = CallKind::Flush, std::int32_t samples = 0);
        // A call inserted before the call that now has this index (at the end if index >= size()).
        BlockPlan& insert(std::size_t index, PlannedCall call);
        // The same plan repeated `times` times (a long run from a short pattern).
        BlockPlan& repeat(std::size_t times);

        // --- What the plan is.

        [[nodiscard]] const std::vector<PlannedCall>& calls() const noexcept { return calls_; }
        [[nodiscard]] std::size_t size() const noexcept { return calls_.size(); }
        [[nodiscard]] bool empty() const noexcept { return calls_.empty(); }
        // The samples of every audio block: the host's time the plan covers.
        [[nodiscard]] std::int64_t audioSamples() const noexcept;
        [[nodiscard]] std::size_t audioBlocks() const noexcept;
        // The longest call (what setupProcessing's maxSamplesPerBlock must cover).
        [[nodiscard]] std::int32_t maxSamples() const noexcept;
        // The lengths of the audio blocks in order.
        [[nodiscard]] std::vector<std::size_t> audioBlockSizes() const;

    private:
        static BlockPlan fromEdges(std::vector<std::int64_t> edges, std::int64_t total);

        std::vector<PlannedCall> calls_;
    };
}
