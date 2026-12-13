#pragma once

#include "spool_core/Fix.h"
#include "spool_core/SincReader.h"
#include "spool_core/SourceRing.h"
#include "spool_core/TagTable.h"

#include <array>
#include <cstdint>

namespace spool
{
    // Where the loop length came from (6.6.4), in the order the sources are used.
    enum class LoopSource : std::uint8_t
    {
        None,
        HostPoints,    // 1. the host's loop points; with a wrap that matches them
        ObservedWrap,  // 2. a backward jump: expected PPQ - reported PPQ, split at the wrap or not
        Typed,         // 3. a length typed in bars (Live's Session view, where clip loops are invisible to plugins)
    };

    enum class LoopStatus : std::uint8_t
    {
        None,          // no loop: no loop points, nothing typed, or not playing
        Seeded,        // the host's loop points give a length, but nothing shows the transport loops yet: FL sends them
                       // from the first block, the whole song with no selection (M4)
        Provisional,   // a wrap was seen (or a length is typed) and the audio has not confirmed it yet
        Confirmed,     // the audio after the wrap matched the audio one loop earlier (correlation >= 0.9 over 50 ms)
        NotRepeating,  // a typed length the audio did not confirm: LOOP NOT REPEATING
    };

    // Why the last provisional or confirmed loop was dropped: the PRIMING line gives it (6.6.3, 6.6.4).
    enum class LoopCause : std::uint8_t
    {
        None,
        Seek,             // a jump that is not the loop's wrap
        SpanChanged,      // the next wrap showed another span
        HostLoopChanged,  // the host's loop points changed while playing: FL's pattern switch ("pattern changed", M4)
        NoMatch,          // the audio after the wrap did not match the audio one loop earlier
        NoWrap,           // the position ran past the loop's end without wrapping
        Reprime,          // the user pressed Re-prime
    };

    [[nodiscard]] const char* toString(LoopSource source) noexcept;
    [[nodiscard]] const char* toString(LoopStatus status) noexcept;
    [[nodiscard]] const char* toString(LoopCause cause) noexcept;

    // The last confirmed loop, for the next play's pre-roll (6.6.4). VST3 does not tell a plugin whether FL is in song
    // or pattern mode, so the host's loop points stand for the mode: a pattern loop and a song selection differ in them.
    struct LoopMemory
    {
        bool valid = false;
        double startPpq = 0.0;
        double lengthBeats = 0.0;
        LoopSource source = LoopSource::None;
        bool hostLoop = false;        // the host's loop points when it was confirmed
        double hostLoopStartPpq = 0.0;
        double hostLoopEndPpq = 0.0;
    };

    // The Deck's loop tracker (DESIGN 6.6.4): the loop length, as beats and as Fix samples; provisional loops, confirmed
    // or dropped from the audio; the memory of the last confirmed loop.
    //
    // Sources, in order: the host's loop points seed the length but do not prove looping; a backward jump by their
    // length (a wrap) makes a provisional loop. With no loop points a backward jump makes a provisional loop of its own
    // span. A typed length replaces both (Setting::Typed). A length within 0.001 beat of a 16th note is snapped to it.
    // Lambda = beats * 60 * fs / Bh as Fix, never a wrap-to-wrap count, which alternates between two integers.
    //
    // A provisional loop is confirmed when the audio after the wrap matches the audio one loop earlier: a normalised
    // correlation of at least 0.9 over 50 ms, at the exact fractional Lambda (read with the sinc reader) or at a whole
    // lag within 2 samples of it (FL places passes on whole samples, 329,142 or 329,143 apart for a 329,142.857 period,
    // M4). It is dropped if the audio does not match, if a later wrap shows another span, if the host's loop points
    // change, if the position runs past the loop's end, or on a seek. A typed length the audio does not confirm shows
    // LOOP NOT REPEATING. A window that is silent (below -90 dBFS) now and one loop back decides nothing; the next 50 ms
    // is tried.
    //
    // Seeks (6.6.5). A PPQ jump smaller than the larger of 10 ms and 2.5 host ticks is no transport move (FL's largest,
    // +14 samples in the block after a tempo-ramp wrap, M15). A larger jump that is not a wrap is a seek only once the
    // mismatch persists into the next block, as in the engine's own seek detection: the tracker holds it for a block
    // (seekPending), then drops the loop with cause Seek, dated at the jump, if the next block carries on from the new
    // position, or forgets it if the next block is back on the old trajectory (a one-block glitch). While a jump is
    // held the comparison takes no audio from after it. Wraps count at once.
    //
    // The comparison window starts where the audio wrapped, never at the wrap block: behind latent plugins FL wraps the
    // PPQ L samples before the audio (M20), and the tag table moves the wrap there (Change::audioAt). It also waits until
    // the audio one loop earlier belongs to this play: after a start behind a latent plugin the PPQ is negative until
    // the song's audio arrives, and after a start inside the loop the first pass is partial.
    //
    // Per block: write the block into the TagTable, pass its Change to observe(), then feed() the block's input. feed()
    // reads the older audio from the ring and the block's own samples from the input, so it may run before or after the
    // block is pushed into the ring. Decisions take effect at exact samples (decidedAt()), whatever the block sizes.
    // observe() and feed() are noexcept, lock-free and allocation-free (7.8). The constructor takes the live sinc table:
    // construct the tracker off the audio thread. Like the tag table, the tracker is not synchronised: its accessors
    // are for the audio thread (the engine), which publishes what the window shows.
    class LoopTracker
    {
    public:
        enum class Setting : std::uint8_t
        {
            Auto,   // sources 1 and 2
            Off,    // no loop tracking
            Typed,  // source 3: the typed length in bars
        };

        static constexpr double kConfirmCorrelation = 0.9;  // 6.6.4
        static constexpr double kWindowMs = 50.0;           // the comparison window
        static constexpr double kSixteenth = 0.25;          // beats
        static constexpr double kSnapBeats = 0.001;         // a length this close to a 16th is snapped to it
        static constexpr int kSearch = 2;                   // whole lags within +/-2 samples of Lambda (6.6.4)
        static constexpr double kRingSpareSeconds = 1.0;    // Lambda must fit in the corridor with a second to spare
        static constexpr double kQuietMeanSquare = 1e-9;    // a window quieter than -90 dBFS proves nothing
        static constexpr double kSeekMinMs = 10.0;          // jumps smaller than max(10 ms, 2.5 ticks) are not
        static constexpr double kSeekTicks = 2.5;           // transport moves (6.6.5)
        static constexpr double kTempoChangeBpm = 0.0005;   // FL's tempo grid is 0.001 BPM (M15)

        LoopTracker();

        // The sample rate and the corridor C (the ring's usable frames). Restarts at w = 0. Allocation-free.
        void prepare(double sampleRate, std::int64_t corridorFrames) noexcept;
        void setCorridor(std::int64_t corridorFrames) noexcept;
        // The loop control of the window (8.7): auto, off, or typed in bars.
        void setSetting(Setting setting, double typedBars = 4.0, double beatsPerBar = 4.0) noexcept;
        // The host's PPQ grid, for the seek threshold and the one-tick match of a start (default 96, M15).
        void setHostTicksPerBeat(double ticksPerBeat) noexcept;

        // Forget the current loop and the play (not the memory). For prepare and a ring change.
        void restart(std::int64_t w) noexcept;
        // Re-prime (6.6.4, anti-goal X2): drop the loop and the memory, and start over at w.
        void reprime(std::int64_t w) noexcept;

        // The transport of one block: the tag table's Change for it and what the host said.
        void observe(const TagTable::Change& change, const HostPosition& host, int frames) noexcept;
        // The audio of the same block, for the confirmation. Mono: pass the same pointer twice.
        void feed(std::int64_t w0, int frames, const float* left, const float* right, const SourceRing& ring) noexcept;

        [[nodiscard]] Setting setting() const noexcept { return setting_; }
        // A jump that is not a wrap, held until the next block shows whether it persists (6.6.5).
        [[nodiscard]] bool seekPending() const noexcept { return pending_.active; }
        [[nodiscard]] LoopStatus status() const noexcept { return status_; }
        [[nodiscard]] LoopSource source() const noexcept { return source_; }
        [[nodiscard]] LoopCause cause() const noexcept { return cause_; }  // of the last drop; None after a start
        [[nodiscard]] bool looping() const noexcept
        {
            return status_ == LoopStatus::Provisional || status_ == LoopStatus::Confirmed;
        }

        // The length in beats (snapped) and in samples at the current tempo; 0 when nothing is known.
        [[nodiscard]] double lengthBeats() const noexcept { return lengthBeats_; }
        [[nodiscard]] Fix lambda() const noexcept { return lambda_; }
        // The loop's start and end positions (the end is where wraps jump from).
        [[nodiscard]] double startPpq() const noexcept { return startPpq_; }
        [[nodiscard]] double endPpq() const noexcept { return endPpq_; }

        // The first sample of this play's song audio: the start, later when the PPQ starts negative behind a latent
        // plugin, or the last seek's jump, L later once an early wrap has shown L (M20). Slip needs Lambda plus a
        // crossfade recorded since then (6.6.4).
        [[nodiscard]] std::int64_t audioStart() const noexcept { return audioStart_; }
        // Where the audio last wrapped (not where the PPQ did), and how many wraps this loop has had.
        [[nodiscard]] std::int64_t lastAudioWrap() const noexcept { return lastAudioWrap_; }
        [[nodiscard]] std::int64_t wraps() const noexcept { return wraps_; }
        // The latency before the Deck, as the last early wrap showed it (M20); 0 if none was seen.
        [[nodiscard]] double upstreamLatency() const noexcept { return upstreamLatency_; }

        // The confirmation: the first sample of its comparison window (-1 when none is waiting), the sample at which the
        // last decision took effect, and the correlation it measured.
        [[nodiscard]] std::int64_t checkFrom() const noexcept { return check_.active ? check_.from : -1; }
        [[nodiscard]] std::int64_t decidedAt() const noexcept { return decidedAt_; }
        [[nodiscard]] double correlation() const noexcept { return correlation_; }
        [[nodiscard]] std::int64_t windowLength() const noexcept { return window_; }

        // The last decision in full, for the development log: where the window lay, the lag, and every lag's
        // correlation. A decision is a pass compared with the pass before; silence on both sides decides nothing.
        struct CheckReport
        {
            std::uint32_t count = 0;    // decisions so far
            std::int64_t at = -1;       // the sample the decision took effect at: the window's end
            std::int64_t from = -1;     // the window's first sample
            std::int64_t wholeLag = 0;  // round(Lambda)
            double lambda = 0.0;
            // The whole lags round(Lambda) - kSearch .. + kSearch, then the exact one. -2: not measured.
            std::array<double, 2 * kSearch + 2> c{};
            double best = 0.0;
            bool exactUsable = false;
            bool confirmed = false;
            std::int64_t wraps = 0;
            // With diagnostics on: the lag within +/- kWideSearch samples of round(Lambda) that matched best, as an
            // offset from it, and its correlation over every 8th sample of the window. -2: not searched.
            std::int32_t wideOffset = 0;
            double wideBest = -2.0;
        };
        [[nodiscard]] const CheckReport& lastCheck() const noexcept { return lastCheck_; }
        // Development only: each check also searches a wide range of lags, on the audio thread (a few ms per wrap).
        void setDiagnostics(bool on) noexcept { diagnostics_ = on; }
        static constexpr int kWideSearch = 1200;

        // Lambda fits in the corridor with a second to spare ("loop longer than the ring" otherwise).
        [[nodiscard]] bool fitsRing() const noexcept;
        // The tempo has not moved for a whole loop up to sample w: slip needs a constant tempo across the pass.
        [[nodiscard]] bool tempoSteady(std::int64_t w) const noexcept;

        [[nodiscard]] const LoopMemory& memory() const noexcept { return memory_; }
        // A start at the remembered loop's start (within one tick, or up to 2.5 ticks early: behind a latent plugin FL
        // sets the playing flag about two ticks before the song starts, M20), with the same host loop points.
        [[nodiscard]] bool startsAtMemory(const HostPosition& host) const noexcept;

        // beats * 60 * fs / bpm as 64.64, to well below a millionth of a sample (6.6.4, 7.5). 0 for invalid input.
        [[nodiscard]] static Fix samplesFor(double beats, double sampleRate, double bpm) noexcept;
        // A length within 0.001 beat of a multiple of a 16th note is that multiple.
        [[nodiscard]] static double snap(double beats) noexcept;

    private:
        static constexpr int kLags = 2 * kSearch + 2;  // whole lags round(Lambda) - 2 .. + 2, and the exact one

        struct Check
        {
            bool active = false;
            std::int64_t from = 0;      // the window's first sample
            std::int64_t done = 0;      // samples accumulated
            std::int64_t wholeLag = 0;  // round(Lambda)
            bool exactUsable = true;    // the fractional lag could be read for every sample so far
            double aa = 0.0;
            std::array<double, kLags> ab{};
            std::array<double, kLags> bb{};
        };

        // A seek waits one block: the mismatch must persist into the next block (6.6.5).
        struct PendingSeek
        {
            bool active = false;
            TagTable::Change change;      // the jump's block
            double beatsPerSample = 0.0;  // the old trajectory's slope
            std::int64_t audioAt = 0;     // where the new place's audio would start (L later behind a latent plugin)
        };

        [[nodiscard]] double beatsPerSample() const noexcept;
        [[nodiscard]] double seekThresholdBeats() const noexcept;
        [[nodiscard]] bool hostLoopValid(const HostPosition& host) const noexcept;
        [[nodiscard]] LoopStatus idleStatus() const noexcept;
        void noteTempo(std::int64_t w, double bpm) noexcept;
        void setLength(double beats) noexcept;
        void newPlay(std::int64_t at, const HostPosition& host) noexcept;
        void onStart(const TagTable::Change& change, const HostPosition& host) noexcept;
        void onStop() noexcept;
        void onJump(const TagTable::Change& change, const HostPosition& host) noexcept;
        void onWrap(const TagTable::Change& change, double beats, LoopSource source, double startPpq,
                    double endPpq) noexcept;
        void onSeek(const TagTable::Change& change, const HostPosition& host) noexcept;
        void pend(const TagTable::Change& change) noexcept;
        [[nodiscard]] bool resumesOld(const PendingSeek& held, std::int64_t w, const HostPosition& host) const noexcept;
        [[nodiscard]] std::int64_t seekAudioAt(std::int64_t at) const noexcept;
        void drop(LoopCause cause) noexcept;
        void seed(const HostPosition& host) noexcept;
        void schedule(std::int64_t audioWrap) noexcept;
        void decide(std::int64_t at) noexcept;

        SincReader reader_;
        double fs_ = 48000.0;
        std::int64_t corridor_ = 0;
        std::int64_t window_ = 2400;
        double ticksPerBeat_ = 96.0;
        Setting setting_ = Setting::Auto;
        double typedBeats_ = 16.0;

        LoopStatus status_ = LoopStatus::None;
        LoopSource source_ = LoopSource::None;
        LoopCause cause_ = LoopCause::None;
        double lengthBeats_ = 0.0;
        Fix lambda_{};
        double startPpq_ = 0.0;
        double endPpq_ = 0.0;

        bool playing_ = false;
        std::int64_t playStart_ = 0;
        std::int64_t audioStart_ = 0;
        std::int64_t lastAudioWrap_ = -1;
        std::int64_t wraps_ = 0;
        double upstreamLatency_ = 0.0;
        std::int64_t lastBlockStart_ = 0;
        std::int64_t lastBlockFrames_ = 0;

        bool haveTempo_ = false;
        double bpm_ = 120.0;
        std::int64_t tempoChangedAt_ = 0;
        bool tempoEverChanged_ = false;

        bool haveHostLoop_ = false;
        double hostLoopStart_ = 0.0;
        double hostLoopEnd_ = 0.0;

        Check check_;
        PendingSeek pending_;
        std::int64_t decidedAt_ = -1;
        double correlation_ = 0.0;
        CheckReport lastCheck_;
        bool diagnostics_ = false;
        std::int32_t wideOffset_ = 0;
        double wideBest_ = -2.0;
        LoopMemory memory_;
    };
}
