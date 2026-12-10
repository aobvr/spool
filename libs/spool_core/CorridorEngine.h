#pragma once

#include "spool_core/Fix.h"
#include "spool_core/RatioPipeline.h"
#include "spool_core/SincReader.h"
#include "spool_core/SourceRing.h"

#include <cstdint>
#include <memory>

namespace spool
{
    // What the host says about its transport for one block, read at the block's first sample (6.6.5).
    struct DeckTransport
    {
        bool playing = false;
        bool offline = false;        // an offline render: the resting lag is L_D whatever the lookahead (6.6.1)
        bool hasPpq = false;         // ppq is valid
        double ppq = 0.0;            // the musical position of the block's first sample, in quarter notes
        bool hasTempo = false;       // bpm is valid
        double bpm = 120.0;
        bool looping = false;        // the host reports an active loop with valid points
        double loopStartPpq = 0.0;
        double loopEndPpq = 0.0;
    };

    // The controls for one block, read once at its first sample (6.11: scalars are read once per block). The
    // processor fills them from its parameters and settings.
    struct DeckControls
    {
        double speedCents = 0.0;        // the `amount` parameter: r = 2^(speed / 1200) (6.2)
        bool tape = false;              // TAPE engaged: mode TAPE and not bypassed. Without a ring the Deck stays IDLE
        double glideMs = 80.0;          // glideMs (6.14), 5 .. 2000
        bool returnToRest = false;      // Return, as a one-block trigger. MS1: an immediate resync (MS3 quantises it)
        bool discontinuity = false;     // a host reset or a gap in process calls: a seek (6.6.5) and a speed step (7.3)
        double lookaheadSeconds = 0.0;  // LA (6.6.2), 0 .. 60; a change is applied while the transport is stopped
        bool reportLookahead = false;   // "Report lookahead to host" (6.6.2), applied with LA
        double hostTicksPerBeat = 96.0; // the host's PPQ grid, for the seek threshold (6.6.5, measure M15)
    };

    // The corridor states of 6.6.3 that MS1 has, plus BANK: a speed-up spending audio banked by an earlier
    // slow-down (or a lookahead), which the physics needs whether or not MS1 shows it.
    enum class CorridorState : std::uint8_t
    {
        Idle,     // THRU, bypassed, or no ring yet: the 66-sample delay, bit-exact ("PREPARING" while TAPE waits)
        Stopped,  // the transport is stopped: the delayed input at 1.00x
        Locked,   // ratio 1 at rest (d = d0): the delayed input, bit-exact
        Behind,   // ratio below 1: true varispeed, the lag growing (1 - r) s/s
        Holding,  // ratio back at exactly 1 with a lag left over: the input at 1.00x, late
        Bank,     // ratio above 1 with audio banked: true varispeed, the bank shrinking (r - 1) s/s
        Starved,  // ratio above 1 asked for with nothing banked: the input at 1.00x
        RingFull, // d reached the ring's capacity: a resync to rest behind the crossfade, once
    };

    [[nodiscard]] const char* toString(CorridorState state) noexcept;

    // What the engine reports after each block (the window reads it through the processor's atomics). Samples are
    // input samples at the host's rate; positions and lags are those of the next output sample.
    struct CorridorStatus
    {
        CorridorState state = CorridorState::Idle;
        std::int64_t stateSince = 0;     // the input index (w) of the first sample spent in `state`
        bool tapeRequested = false;      // the controls asked for TAPE
        bool ringReady = false;          // a ring is in use (TAPE without one shows PREPARING)
        bool playing = false;
        bool offline = false;
        bool crossfading = false;        // a relocation crossfade (resync, flush) is running
        bool lookaheadPending = false;   // a lookahead change waits for the transport to stop (6.6.2)
        bool speedClamped = false;       // the speed asks for more than the rate range 0 .. 2 allows ("CLAMPED")
        std::int64_t written = 0;        // w: input samples since prepare
        std::int64_t lastDiscontinuity = 0; // wD: the last transport start, seek or flush (6.6.1)
        std::int64_t restLag = 66;       // d0, the resting lag
        double lag = 0.0;                // d - d0 of the read head: HOLDING's and BEHIND's amount
        double bank = 0.0;               // d - L_D: what a speed-up can spend
        std::int64_t corridor = 0;       // C, the far wall (the ring's usable capacity); 0 without a ring
        double requestedRate = 1.0;      // 2^(c / 1200) from the ratio pipeline, within the Deck's range
        double playedRate = 1.0;         // what the read head advanced at the block's last sample
        std::int64_t sagStartedAt = -1;  // w at which the latest bank ran out (its sag to 1.00x began); -1: none
        std::int64_t sagLength = 0;      // the sag's length, 50 ms in samples
        std::uint64_t starts = 0;
        std::uint64_t stops = 0;
        std::uint64_t seeks = 0;
        std::uint64_t returns = 0;
        std::uint64_t ringFulls = 0;
        std::uint64_t sags = 0;
        std::uint64_t ringsAdopted = 0;
        std::uint64_t floorReads = 0;    // reads whose kernel reached below wD - d0, read as silence (expected at starts and seeks)
        std::uint64_t wallViolations = 0; // must stay 0: a head nearer than L_D, or a read the ring no longer holds
    };

    // The Spool Deck engine for TAPE (DESIGN 6.6, 7.4), the part MS1 needs: the ring, per-sample walls, the resting
    // lag, the corridor states above, seek detection, resyncs behind the normalised fast-attack crossfade, Return
    // as an immediate resync, and the stop cut with its flush.
    //
    // Signal flow (6.3): every input sample goes to a 66-sample delay line (THRU) and, once it exists, to the ring.
    // In TAPE a read head (voice A, and voice B during a relocation) reads the ring with the 64-tap sinc reader at
    // rate r = 2^(c / 1200), c being the speed through the ratio pipeline (knots, 80 ms glide by default, 7.3),
    // clamped to 0.25 .. 2. A linear 10 ms crossfade joins THRU and TAPE whenever TAPE engages or lets go (except on
    // the first block after prepare, which has no earlier output to fade from); samples the two paths agree on pass
    // through bit for bit. Outside TAPE (IDLE) the head waits at rest, so TAPE engages from rest.
    //
    // Positions (6.6.1). w counts input samples since prepare. Output sample n of a block whose first input is w0
    // may use input up to w0 + n and never a later one, so every decision is per sample and the output does not
    // depend on how the host cuts its blocks. p (Fix) is the head's position in the same coordinates, and the lag
    // is d = (w0 + n) - p. The near wall is d >= L_D = 66, the reported latency, so the bank is d - L_D exactly and
    // the output is never earlier than the latency. The far wall is the ring's capacity C.
    //
    // The resting lag d0 is L_D + LA while the transport plays in real time, L_D in an offline render, and L_D
    // while stopped unless the lookahead is reported (then L_D + LA); never more than half the corridor. At rest and
    // at ratio 1 the output is the input delayed by d0, bit for bit; with LA = 0 that is exactly THRU. The lookahead
    // itself (its silent start, BANK's countdown, PENDING in the window) is MS3's (T3.03); MS1 runs with LA = 0.
    //
    // Walls are met predictively at exact samples. A speed-up spends the bank at the requested rate until exactly
    // (r - 1) T / 2 is left, then sags linearly to 1.00x over T = 50 ms along a closed-form trajectory that lands on
    // the near wall at a whole position: from then on the head copies samples (STARVED, bit-exact). A head back at
    // exactly ratio 1 with a fractional position glides it away at 1 + 2^-14 (as the Host's unity micro-glide, 6.4.4)
    // so HOLDING copies samples too. Reaching C resyncs to rest once (RING FULL).
    //
    // Relocations (6.6.3): a second voice starts at rest and the two crossfade. Seek, RING FULL, Return and a host
    // reset use the normalised fast-attack law (7.4: sine in over 1.5 ms, cosine out over 12 ms, both divided by
    // sqrt(in^2 + out^2)); a stop uses a 10 ms raised cosine out, with its complement in. The outgoing voice keeps the
    // rate it had, never closer than L_D. A relocation asked for during another one starts when that one ends (RING
    // FULL first). A head already at rest is not relocated at all, so unity stays bit-exact across starts, stops,
    // seeks and Returns.
    //
    // Transport (6.6.5). A start sets wD = w and the head reads from d0, back to wD - d0 and no further (older taps
    // read as silence). A stop flushes: the head returns to rest behind the stop fade and wD = w. A PPQ jump that is
    // not the host's known loop wrap, larger than max(10 ms, 2.5 host ticks), whose mismatch persists into the next
    // block, is a seek: a resync to rest, with wD at the jump. A host reset or a gap in calls (controls.discontinuity)
    // is a seek at once.
    //
    // The speed (7.3) is a knot at each block's first sample, read D samples late. A start, a seek, and a host reset or
    // a gap in calls are discontinuities: the knots before the block are dropped and the speed steps to the block's
    // value (still behind the glide), so a speed that arrives with one of them acts from that block's first sample. For
    // a seek that is the block that confirms it, the same block the resync starts in. A stop and the known loop wrap
    // are not discontinuities.
    //
    // The ring (6.6.1) is built by a SourceRingWorker and handed over through ringMailbox(); until one arrives the
    // Deck is IDLE. A ring is adopted at a block start, primed with the last 256 inputs from the delay line, and
    // written in every mode from then on. A replacement ring (another size) is adopted only while no TAPE backlog is
    // being heard (stopped, or IDLE); the old one goes back through the mailbox to be freed off the audio thread.
    //
    // process() is noexcept and allocation-free, takes no lock and does no I/O (7.8). prepare() allocates.
    class CorridorEngine
    {
    public:
        static constexpr int kLatency = 66;                   // L_D (6.6.1, 6.13)
        static constexpr double kDefaultRingSeconds = 60.0;   // C (6.6.1, 6.14 ringSec 10 .. 300)
        static constexpr double kMinRingSeconds = 10.0;
        static constexpr double kMaxRingSeconds = 300.0;
        static constexpr double kMaxLookaheadSeconds = 60.0;  // lookaheadSec (6.14)
        static constexpr double kDefaultGlideMs = 80.0;       // the Deck's glideMs default (6.14, 7.3)
        static constexpr double kMinRatio = 0.25;             // the pipeline's clamp for the Deck (7.3)
        static constexpr double kMaxRatio = 2.0;
        static constexpr double kSagMs = 50.0;                // T, the sag to 1.00x as a bank runs out (6.6.3)
        static constexpr double kResyncInMs = 1.5;            // the fast-attack law (7.4)
        static constexpr double kResyncOutMs = 12.0;
        static constexpr double kStopFadeMs = 10.0;           // the stop cut (7.4)
        static constexpr double kModeFadeMs = 10.0;           // THRU <-> TAPE (7.4)
        static constexpr double kSeekMinMs = 10.0;            // the seek threshold, max(10 ms, 2.5 ticks) (6.6.5)
        static constexpr double kSeekTicks = 2.5;
        static constexpr int kHistory = 256;                  // the delay line's length, and the history a new ring gets
        static constexpr std::uint64_t kMicroGlide = std::uint64_t{1} << 50; // 2^-14 sample per sample (+0.1 c)

        CorridorEngine();
        ~CorridorEngine();

        CorridorEngine(const CorridorEngine&) = delete;
        CorridorEngine& operator=(const CorridorEngine&) = delete;

        // Not real-time: sizes the delay line and the ratio pipeline's knots (D = maxBlockSize), restarts every
        // position at w = 0 and drops the ring's history (the ring itself is kept). Call it while process() cannot run.
        void prepare(double sampleRate, int maxBlockSize);

        // The ring a SourceRingWorker should build for a corridor of `ringSeconds` (clamped to 10 .. 300) at this
        // sample rate: C plus a slack that covers the outgoing voice of a RING FULL resync and the reader's reach.
        [[nodiscard]] static std::int64_t ringFramesFor(double ringSeconds, double sampleRate) noexcept;
        [[nodiscard]] static std::int64_t ringSlackFrames(double sampleRate) noexcept;
        // The smallest corridor the engine accepts, so tests can use short rings.
        static constexpr std::int64_t kMinCorridorFrames = 4096;

        // Where a worker offers rings and collects the ones the engine gave back.
        [[nodiscard]] RingMailbox& ringMailbox() noexcept { return mailbox_; }

        // One block. The buffers may be the same (in place); left and right may be the same for mono. frames <= 0
        // returns at once (6.6.5: empty calls).
        void process(const float* inLeft, const float* inRight, float* outLeft, float* outRight, int frames,
                     const DeckTransport& transport, const DeckControls& controls) noexcept;

        [[nodiscard]] const CorridorStatus& status() const noexcept { return status_; }

        // The read head's position for the next output sample, the input samples written so far, and their
        // difference minus d0: the lag in exact 64.64.
        [[nodiscard]] Fix readPosition() const noexcept { return main_.p; }
        [[nodiscard]] std::int64_t written() const noexcept { return w_; }
        [[nodiscard]] Fix lagExact() const noexcept;

        [[nodiscard]] double sampleRate() const noexcept { return fs_; }

        // The crossfade laws of 7.4, for k samples into a crossfade (k = 0: all old, k >= the length: all new).
        struct Gains
        {
            double in = 0.0;
            double out = 1.0;
        };
        // Seek, resync, RING FULL, Return: sine in over inLength, cosine out over outLength, both divided by
        // sqrt(in^2 + out^2), so the power stays flat for uncorrelated audio.
        [[nodiscard]] static Gains resyncGains(std::int64_t k, std::int64_t inLength, std::int64_t outLength) noexcept;
        // The stop cut: a raised cosine out over `length`, and its complement in.
        [[nodiscard]] static Gains stopGains(std::int64_t k, std::int64_t length) noexcept;

        // The lengths in samples at the prepared rate.
        [[nodiscard]] std::int64_t resyncInLength() const noexcept { return resyncIn_; }
        [[nodiscard]] std::int64_t resyncOutLength() const noexcept { return resyncOut_; }
        [[nodiscard]] std::int64_t stopFadeLength() const noexcept { return stopFade_; }
        [[nodiscard]] std::int64_t modeFadeLength() const noexcept { return modeFade_; }
        [[nodiscard]] std::int64_t sagLength() const noexcept { return sagLength_; }

    private:
        enum class Relocation : std::uint8_t { None, Start, Seek, Return, RingFull, Flush, Settle };

        struct Voice
        {
            Fix p;                   // the position read for the current output sample
            std::int64_t floor = 0;  // the oldest index it may read (wD - d0 when it started); older reads as silence
            Fix step{1, 0};          // the old voice's rate, frozen when the relocation began
        };

        struct Crossfade
        {
            bool active = false;
            bool stopLaw = false;    // the stop cut's raised cosine, else the resync law
            bool ringFull = false;   // for the state line
            std::int64_t k = 0;
            std::int64_t length = 0;
        };

        struct Sag
        {
            bool active = false;
            double bank0 = 0.0;      // the bank when it began, in samples
            std::int64_t k = 0;      // samples into it
        };

        struct SeekDetector
        {
            bool reference = false;  // a trajectory to compare with exists
            double ppq = 0.0;        // the accepted position at `at`
            double bpm = 120.0;
            std::int64_t at = 0;
            bool pending = false;    // a jump was seen, and waits for the next block to persist
            double pendingPpq = 0.0;
            double pendingBpm = 120.0;
            std::int64_t pendingAt = 0;
        };

        void beginBlock(const DeckTransport& transport, const DeckControls& controls) noexcept;
        void adoptOfferedRing() noexcept;
        void seedRingHistory() noexcept;
        void applyLookahead(const DeckControls& controls) noexcept;
        [[nodiscard]] std::int64_t computeRestLag() const noexcept;
        void acceptPosition(const DeckTransport& transport) noexcept;
        [[nodiscard]] bool detectSeek(const DeckTransport& transport) noexcept; // true: a seek confirmed in this block
        void onStart(const DeckTransport& transport) noexcept;
        void onStop() noexcept;
        void onSeek(std::int64_t at) noexcept;
        void requestRelocation(Relocation kind) noexcept;
        void startRelocation(Relocation kind, std::int64_t newest) noexcept;
        void restAll(std::int64_t newest) noexcept;
        [[nodiscard]] bool tapeActive() const noexcept;
        void noteState(CorridorState state, std::int64_t newest) noexcept;
        [[nodiscard]] StereoFrame tapeSample(std::int64_t newest, double requested) noexcept;
        [[nodiscard]] StereoFrame readVoice(const Voice& voice, double rate, std::int64_t newest) noexcept;
        void endBlock(double requested) noexcept;

        RatioPipeline pipeline_;
        SincReader reader_;
        RingMailbox mailbox_;
        SourceRing* ring_ = nullptr;     // owned; freed off the audio thread through the mailbox, or in the destructor
        SourceRing* rejected_ = nullptr; // an offered ring too small to use, waiting to go back through the mailbox

        std::unique_ptr<float[]> delayLeft_;  // kHistory frames, slot = index & (kHistory - 1)
        std::unique_ptr<float[]> delayRight_;

        double fs_ = 48000.0;
        double glideMs_ = kDefaultGlideMs;
        std::int64_t w_ = 0;                  // the index of the next input sample
        std::int64_t wD_ = 0;
        std::int64_t ringValidFrom_ = 0;      // the oldest index the ring holds real input for
        std::int64_t corridor_ = 0;           // C
        std::int64_t restLag_ = kLatency;     // d0 now
        std::int64_t lookahead_ = 0;          // LA in samples, applied
        bool reportLookahead_ = false;
        bool lookaheadPending_ = false;
        double ticksPerBeat_ = 96.0;
        double lastRequested_ = 1.0;

        bool playing_ = false;
        bool offline_ = false;
        bool tapeWanted_ = false;
        std::int64_t modeCount_ = 0;          // the THRU -> TAPE crossfade, 0 .. modeFade_

        Voice main_;
        Voice old_;
        bool oldActive_ = false;
        Fix lastStep_{1, 0};                  // the main voice's step at the previous sample
        Crossfade xfade_;
        Relocation pending_ = Relocation::None;
        Sag sag_;
        SeekDetector seek_;

        std::int64_t resyncIn_ = 72;
        std::int64_t resyncOut_ = 576;
        std::int64_t stopFade_ = 480;
        std::int64_t modeFade_ = 480;
        std::int64_t sagLength_ = 2400;

        CorridorStatus status_;
    };
}
