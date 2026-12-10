#pragma once

// The scripted host transport of the fake host (DESIGN 13.1, PLAN T1.03): a tempo map with steps and
// ramps, the musical position (PPQ), playing and stopped, seeks, a loop range, the time signature, the
// validity flags of ProcessContext and a tick-quantised PPQ option.
//
// Time is the run's own sample count: sample n is the n-th audio sample the host processes, n = 0
// being the first. The tempo is a function of n. While playing, the position advances by
// tempo(n) / 60 / sampleRate quarter notes at sample n, so ppqAt(n) is the sum of that over the
// samples before n: the DSP review's model of FL's ticks, which spool_testaudio's flLikeBlocks() also
// follows. Every position is computed in closed form from the last jump, so nothing drifts.
//
// A block that starts at sample n reports the state at n: the tempo at n, the PPQ at n, and so on. A
// jump (start, stop, seek, wrap) inside a block shows in the next block. BlockPlan::flLike() splits
// blocks at jumps unless asked not to.

#include "pluginterfaces/vst/ivstprocesscontext.h"

#include <cstdint>
#include <mutex>
#include <vector>

namespace spool::fakehost
{
    // How the loop range reaches the plugin. DESIGN 10.1: FL sends its loop points only after the first
    // loop, and its pattern mode wraps the position with no loop at all.
    enum class LoopReport
    {
        Always,          // kCycleActive, kCycleValid and the range, from the start
        AfterFirstWrap,  // the same, from the first wrap on
        Never,           // the position wraps and nothing says why
    };

    // Why the position is discontinuous at a sample.
    enum class Jump
    {
        Start,  // the transport starts
        Stop,   // the transport stops
        Seek,   // a jump the script asked for
        Wrap,   // the loop wrapped
    };

    struct TransportJump
    {
        std::int64_t sample = 0;  // the first sample at the new state
        Jump kind = Jump::Start;
    };

    // The transport at one sample.
    struct TransportState
    {
        bool playing = false;
        double ppq = 0.0;       // the exact position, not quantised
        double tempo = 120.0;
        bool loopActive = false;
        bool loopReported = false;
    };

    class Transport
    {
    public:
        explicit Transport(double sampleRate = 48000.0);

        // Copies take the script, not the cached timeline, so a builder chain can end in a copy:
        //   const auto transport = Transport(48000.0).tempo(140.0).play();
        Transport(const Transport& other);
        Transport& operator=(const Transport& other);

        // --- Tempo (BPM over the run's samples). Changes are given in time order and must not overlap.

        // The tempo from sample 0 (default 120).
        Transport& tempo(double bpm);
        // From sample `at` on, the tempo is bpm.
        Transport& tempoStep(std::int64_t at, double bpm);
        // From sample `from` to sample `to` the tempo moves linearly from its value at `from` to toBpm,
        // and stays at toBpm after: tempo(n) = b(from) + (toBpm - b(from)) * (n - from) / (to - from).
        Transport& tempoRamp(std::int64_t from, std::int64_t to, double toBpm);

        // --- Position and play state. Events at the same sample apply in the order given.

        // The position at sample 0 (default 0).
        Transport& startAt(double ppq);
        // The transport starts at sample `at` (a jump of kind Start). Stopped until then.
        Transport& play(std::int64_t at = 0);
        // The transport stops at sample `at`; the position stays where it stopped.
        Transport& stop(std::int64_t at);
        // The position jumps to ppq at sample `at`.
        Transport& seek(std::int64_t at, double ppq);

        // A loop: when the playing position reaches endPpq it continues at startPpq plus the overshoot.
        // Only a position that reaches endPpq from below wraps.
        Transport& loop(double startPpq, double endPpq, LoopReport report = LoopReport::Always);

        // --- What the ProcessContext says.

        Transport& timeSignature(int numerator, int denominator);
        // Report the position rounded down to 1 / ticksPerBeat of a quarter note, as FL does in slow
        // projects (DESIGN 6.6.5, 13.4 #9); 0 reports it exactly.
        Transport& quantisePpq(int ticksPerBeat);
        // Leave these ProcessContext::StatesAndFlags out of every context (for example kTempoValid).
        Transport& clearFlags(std::uint32_t mask);
        // Add these flags to every context (for example kRecording).
        Transport& addFlags(std::uint32_t mask);
        // continousTimeSamples reads 0 and kContTimeValid is left out, as in FL (DESIGN 10.1).
        Transport& continuousTimeZero(bool zero = true);

        // --- Queries. Thread-safe; the timeline is resolved on demand and cached.

        [[nodiscard]] double sampleRate() const noexcept { return sampleRate_; }
        [[nodiscard]] double tempoAt(std::int64_t n) const;
        [[nodiscard]] double ppqAt(std::int64_t n) const;
        [[nodiscard]] bool playingAt(std::int64_t n) const;
        [[nodiscard]] TransportState stateAt(std::int64_t n) const;
        // Every jump at a sample in [begin, end), in order.
        [[nodiscard]] std::vector<TransportJump> jumps(std::int64_t begin, std::int64_t end) const;
        // The PPQ the plugin is told at sample n: quantised if asked.
        [[nodiscard]] double reportedPpqAt(std::int64_t n) const;
        // The ProcessContext of a block starting at sample n. continuousSamples is the host's running
        // count of processed samples (reported unless continuousTimeZero()).
        [[nodiscard]] Steinberg::Vst::ProcessContext context(std::int64_t n, std::int64_t continuousSamples) const;
        // Every sample n in (begin, end) at which the playing position has passed a tick of a
        // ticksPerBeat grid since sample n - 1, within one segment (jumps are not ticks). FL starts a
        // block at each of them (DESIGN 10.1).
        [[nodiscard]] std::vector<std::int64_t> tickEdges(std::int64_t begin, std::int64_t end, int ticksPerBeat) const;

        // The tick a position lies in, on a ticksPerBeat grid. A tolerance of 1e-9 tick keeps a position
        // that is a tick up to rounding (a seek to 1/3 of a beat) on that tick.
        [[nodiscard]] static std::int64_t tickIndex(double ppq, int ticksPerBeat) noexcept;

        [[nodiscard]] bool loopSet() const noexcept { return script_.loopEnd > script_.loopStart; }
        [[nodiscard]] double loopStart() const noexcept { return script_.loopStart; }
        [[nodiscard]] double loopEnd() const noexcept { return script_.loopEnd; }

    private:
        struct TempoChange
        {
            std::int64_t from = 0;
            std::int64_t to = 0;  // == from for a step
            double bpm = 0.0;
        };

        struct TempoPiece
        {
            std::int64_t begin = 0;
            double bpm = 0.0;         // the tempo at begin
            double slope = 0.0;       // BPM per sample
            double beatsAtBegin = 0.0; // the always-playing position at begin
        };

        enum class EventKind
        {
            Play,
            Stop,
            Seek,
        };

        struct Event
        {
            std::int64_t at = 0;
            EventKind kind = EventKind::Play;
            double ppq = 0.0;
        };

        struct Segment
        {
            std::int64_t begin = 0;
            bool playing = false;
            double ppqAtBegin = 0.0;
            bool loopReported = false;
        };

        // The script: everything the builder calls set.
        struct Script
        {
            double initialBpm = 120.0;
            std::vector<TempoChange> tempoChanges;
            double startPpq = 0.0;
            std::vector<Event> events;
            double loopStart = 0.0;
            double loopEnd = 0.0;
            LoopReport loopReport = LoopReport::Always;
            int timeSigNumerator = 4;
            int timeSigDenominator = 4;
            int quantiseTicks = 0;
            std::uint32_t clearedFlags = 0;
            std::uint32_t addedFlags = 0;
            bool continuousTimeZero = false;
        };

        void invalidate();
        void ensure(std::int64_t n) const;  // resolves the timeline past n; the caller holds mutex_
        void buildTempo() const;
        void buildSegments(std::int64_t horizon) const;
        [[nodiscard]] const TempoPiece& pieceAt(std::int64_t n) const;
        [[nodiscard]] double beatsAt(std::int64_t n) const;  // the always-playing position at n
        [[nodiscard]] const Segment& segmentAt(std::int64_t n) const;
        [[nodiscard]] double ppqIn(const Segment& segment, std::int64_t n) const;
        [[nodiscard]] TransportState stateLocked(std::int64_t n) const;
        [[nodiscard]] double reportedLocked(double ppq) const;

        double sampleRate_;
        Script script_;

        // The resolved timeline, built on demand.
        mutable std::mutex mutex_;
        mutable bool tempoBuilt_ = false;
        mutable std::vector<TempoPiece> pieces_;
        mutable std::int64_t horizon_ = 0;  // segments are valid for samples < horizon_
        mutable std::vector<Segment> segments_;
        mutable std::vector<TransportJump> jumps_;
    };
}
