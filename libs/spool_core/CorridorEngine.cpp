#include "spool_core/CorridorEngine.h"

#include "spool_core/Units.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <numbers>

namespace spool
{
    namespace
    {
        constexpr std::int64_t kDelayMask = CorridorEngine::kHistory - 1;
        static_assert((CorridorEngine::kHistory & kDelayMask) == 0, "the delay line's length is a power of two");
        static_assert(CorridorEngine::kHistory > CorridorEngine::kLatency + 65,
                      "a new ring's history covers the head at rest and the kernel's reach at 2x");

        constexpr Fix kZero{0, 0};
        constexpr Fix kOne{1, 0};

        // The widest window a read near an edge copies: ceil(W) + 1 either side, W = Z * 4 at the reader's top rate
        // for the live kernel (Z = 32). The Deck's rates stop at 2x (reach 65).
        constexpr std::int64_t kLiveZeroCrossings = 32;
        constexpr std::int64_t kMaxReach = kLiveZeroCrossings * 4 + 1;
        static_assert(kMaxReach <= SourceRing::kGuard, "the ring's guard zone covers every read");

        std::int64_t lengthOf(double ms, double fs) noexcept
        {
            return std::max<std::int64_t>(1, std::llround(ms / 1000.0 * fs));
        }

        double saneRate(double fs) noexcept
        {
            return fs > 0.0 && std::isfinite(fs) ? fs : 48000.0;
        }

        // The bank of 6.6.3's sag after k of its T samples: B(k) = b0 (1 - k / T)^2, a linear deceleration from
        // 1 + 2 b0 / T to 1 that spends exactly b0 and ends at B(T) = 0.
        double sagBank(double b0, std::int64_t k, std::int64_t length) noexcept
        {
            if (k >= length)
                return 0.0;
            const double u = 1.0 - static_cast<double>(k) / static_cast<double>(length);
            return b0 * u * u;
        }
    }

    const char* toString(CorridorState state) noexcept
    {
        switch (state)
        {
        case CorridorState::Idle:
            return "IDLE";
        case CorridorState::Stopped:
            return "STOPPED";
        case CorridorState::Locked:
            return "LOCKED";
        case CorridorState::Behind:
            return "BEHIND";
        case CorridorState::Holding:
            return "HOLDING";
        case CorridorState::Bank:
            return "BANK";
        case CorridorState::Starved:
            return "STARVED";
        case CorridorState::RingFull:
            return "RING FULL";
        }
        return "?";
    }

    CorridorEngine::CorridorEngine() : reader_(SincTable::live()) {}

    CorridorEngine::~CorridorEngine()
    {
        delete ring_;
        delete rejected_;
    }

    void CorridorEngine::prepare(double sampleRate, int maxBlockSize)
    {
        fs_ = saneRate(sampleRate);
        pipeline_.setRange(kMinRatio, kMaxRatio);
        pipeline_.setGlideMs(glideMs_);
        pipeline_.prepare(fs_, maxBlockSize);

        if (!delayLeft_)
        {
            delayLeft_ = std::make_unique<float[]>(kHistory);
            delayRight_ = std::make_unique<float[]>(kHistory);
        }
        std::fill_n(delayLeft_.get(), kHistory, 0.0f);
        std::fill_n(delayRight_.get(), kHistory, 0.0f);

        resyncIn_ = lengthOf(kResyncInMs, fs_);
        resyncOut_ = std::max(resyncIn_, lengthOf(kResyncOutMs, fs_));
        stopFade_ = lengthOf(kStopFadeMs, fs_);
        modeFade_ = lengthOf(kModeFadeMs, fs_);
        sagLength_ = std::max<std::int64_t>(2, lengthOf(kSagMs, fs_));

        w_ = 0;
        wD_ = 0;
        playing_ = false;
        offline_ = false;
        tapeWanted_ = false;
        modeCount_ = 0;
        seek_ = {};
        lastRequested_ = 1.0;

        status_ = {};
        status_.sagLength = sagLength_;
        if (ring_ != nullptr)
        {
            corridor_ = ring_->capacity() - ringSlackFrames(fs_);
            seedRingHistory();
        }
        restLag_ = computeRestLag();
        restAll(w_);
        status_.restLag = restLag_;
        status_.ringReady = ring_ != nullptr;
        status_.corridor = ring_ != nullptr ? corridor_ : 0;
    }

    std::int64_t CorridorEngine::ringSlackFrames(double sampleRate) noexcept
    {
        // A RING FULL resync may wait for a crossfade already running, then crossfade itself: the head that hit the
        // wall keeps reading for up to two fade lengths, drifting at most a sample per sample, plus the kernel's reach.
        const double fs = saneRate(sampleRate);
        return 2 * static_cast<std::int64_t>(std::ceil(kResyncOutMs / 1000.0 * fs)) + 2 * SourceRing::kGuard;
    }

    std::int64_t CorridorEngine::ringFramesFor(double ringSeconds, double sampleRate) noexcept
    {
        const double fs = saneRate(sampleRate);
        const double seconds = std::isfinite(ringSeconds)
                                   ? std::clamp(ringSeconds, kMinRingSeconds, kMaxRingSeconds)
                                   : kDefaultRingSeconds;
        return static_cast<std::int64_t>(std::ceil(seconds * fs)) + ringSlackFrames(fs);
    }

    Fix CorridorEngine::lagExact() const noexcept
    {
        return sub(sub(fromInt(w_), main_.p), fromInt(restLag_));
    }

    CorridorEngine::Gains CorridorEngine::resyncGains(std::int64_t k, std::int64_t inLength,
                                                      std::int64_t outLength) noexcept
    {
        if (k <= 0)
            return {0.0, 1.0};
        if (k >= outLength)
            return {1.0, 0.0};
        const double kd = static_cast<double>(k);
        const double in = std::sin(0.5 * std::numbers::pi * std::min(1.0, kd / static_cast<double>(inLength)));
        const double out = std::cos(0.5 * std::numbers::pi * std::min(1.0, kd / static_cast<double>(outLength)));
        const double norm = std::sqrt(in * in + out * out);
        return {in / norm, out / norm};
    }

    CorridorEngine::Gains CorridorEngine::stopGains(std::int64_t k, std::int64_t length) noexcept
    {
        const double kd = static_cast<double>(std::clamp<std::int64_t>(k, 0, length));
        const double out = 0.5 + 0.5 * std::cos(std::numbers::pi * kd / static_cast<double>(length));
        return {1.0 - out, out};
    }

    // ---- Per block ----

    void CorridorEngine::process(const float* inLeft, const float* inRight, float* outLeft, float* outRight,
                                 int frames, const DeckTransport& transport, const DeckControls& controls) noexcept
    {
        if (frames <= 0)
            return; // 6.6.5: empty calls return early

        beginBlock(transport, controls);

        float* const delayL = delayLeft_.get();
        float* const delayR = delayRight_.get();
        double requested = lastRequested_;
        for (int n = 0; n < frames; ++n)
        {
            // Read the input before writing the output: the buffers may be the same.
            const float xl = inLeft[n];
            const float xr = inRight[n];
            const std::int64_t newest = w_;
            delayL[newest & kDelayMask] = xl;
            delayR[newest & kDelayMask] = xr;
            if (ring_ != nullptr)
                ring_->push(xl, xr);

            // The rate the speed asks for (7.3); the gesture factor of 6.7 joins it in MS3.
            requested = std::clamp(pipeline_.next(), 0.0, kMaxRatio);

            const float thruL = delayL[(newest - kLatency) & kDelayMask];
            const float thruR = delayR[(newest - kLatency) & kDelayMask];
            float yl = thruL;
            float yr = thruR;
            if (tapeActive())
            {
                const StereoFrame tape = tapeSample(newest, requested);
                if (modeCount_ >= modeFade_)
                {
                    yl = tape.left;
                    yr = tape.right;
                }
                else if (modeCount_ > 0)
                {
                    // THRU <-> TAPE, linear (7.4). Identical samples stay bit for bit.
                    const double g = static_cast<double>(modeCount_) / static_cast<double>(modeFade_);
                    if (tape.left != thruL)
                        yl = static_cast<float>(thruL + g * (static_cast<double>(tape.left) - thruL));
                    if (tape.right != thruR)
                        yr = static_cast<float>(thruR + g * (static_cast<double>(tape.right) - thruR));
                }
            }
            else
            {
                restAll(newest + 1); // IDLE: the head waits at rest, for the next sample
                noteState(CorridorState::Idle, newest);
            }

            const std::int64_t target = tapeWanted_ && ring_ != nullptr ? modeFade_ : 0;
            if (modeCount_ < target)
                ++modeCount_;
            else if (modeCount_ > target)
                --modeCount_;

            outLeft[n] = yl;
            outRight[n] = yr;
            ++w_;
        }
        lastRequested_ = requested;
        endBlock(requested);
    }

    void CorridorEngine::beginBlock(const DeckTransport& transport, const DeckControls& controls) noexcept
    {
        adoptOfferedRing();

        if (!(controls.glideMs == glideMs_) && std::isfinite(controls.glideMs))
        {
            glideMs_ = controls.glideMs;
            pipeline_.setGlideMs(glideMs_);
        }
        ticksPerBeat_ = controls.hostTicksPerBeat > 0.0 && std::isfinite(controls.hostTicksPerBeat)
                            ? controls.hostTicksPerBeat
                            : 96.0;
        tapeWanted_ = controls.tape;
        if (w_ == 0)
        {
            // The first block after prepare: no output came before it, so nothing to fade from. A Deck prepared in
            // TAPE plays TAPE from its first sample.
            modeCount_ = tapeWanted_ && ring_ != nullptr ? modeFade_ : 0;
        }

        const bool wasPlaying = playing_;
        playing_ = transport.playing;
        offline_ = transport.offline;
        applyLookahead(controls);
        restLag_ = computeRestLag();

        // A discontinuity for the ratio pipeline (7.3): a transport start, a seek confirmed in this block, a host
        // reset or a gap in calls. A stop is none: the head plays 1.00x while stopped, and the next start is one.
        bool discontinuity = false;
        if (wasPlaying && !playing_)
            onStop();
        else if (!wasPlaying && playing_)
        {
            onStart(transport);
            discontinuity = true;
        }
        else if (playing_)
            discontinuity = detectSeek(transport);

        if (controls.discontinuity)
        {
            // A host reset or a gap in calls: a seek at once (6.6.5). Stopped, the head is at rest anyway.
            seek_ = {};
            acceptPosition(transport);
            if (playing_)
                onSeek(w_);
            else
                wD_ = w_;
            discontinuity = true;
        }

        if (controls.returnToRest)
        {
            ++status_.returns;
            if (tapeActive())
                requestRelocation(Relocation::Return);
        }

        // 7.3: the speed is a knot at this block's first sample, read D samples late through the line between knots;
        // at a discontinuity the earlier knots are dropped and the speed steps to its value here, so a speed that
        // arrives with a start, a seek or a reset acts from this sample (behind the glide), not D samples later.
        if (discontinuity)
            pipeline_.stepTo(controls.speedCents);
        else
            pipeline_.addKnot(controls.speedCents);
        status_.speedClamped = controls.speedCents > units::centsFromRatio(kMaxRatio) + 1e-9;
    }

    void CorridorEngine::adoptOfferedRing() noexcept
    {
        if (rejected_ != nullptr && mailbox_.giveBack(rejected_))
            rejected_ = nullptr;
        if (rejected_ != nullptr || !mailbox_.hasOffer())
            return;
        if (ring_ != nullptr)
        {
            // A replacement drops the history, so it waits until no TAPE backlog is heard and nothing still reads
            // the old ring: IDLE, or stopped with the flush over.
            const bool quiet = !tapeActive() || (!playing_ && !xfade_.active && pending_ == Relocation::None);
            if (!quiet || !mailbox_.canGiveBack())
                return;
        }
        SourceRing* fresh = mailbox_.take();
        if (fresh == nullptr)
            return;
        if (fresh->capacity() - ringSlackFrames(fs_) < kMinCorridorFrames)
        {
            if (!mailbox_.giveBack(fresh))
                rejected_ = fresh;
            return;
        }
        if (ring_ != nullptr)
            (void)mailbox_.giveBack(ring_); // the slot was checked free above, and only this thread fills it
        ring_ = fresh;
        corridor_ = ring_->capacity() - ringSlackFrames(fs_);
        seedRingHistory();
        restLag_ = computeRestLag();
        restAll(w_);
        ++status_.ringsAdopted;
    }

    void CorridorEngine::seedRingHistory() noexcept
    {
        // The new ring starts with the delay line's last kHistory inputs, so the head can sit at rest (and its
        // kernel reach behind it) from the first sample: TAPE at unity equals THRU from the moment the ring arrives.
        ring_->restart(w_ - kHistory);
        const float* const delayL = delayLeft_.get();
        const float* const delayR = delayRight_.get();
        for (std::int64_t index = w_ - kHistory; index < w_; ++index)
            ring_->push(delayL[index & kDelayMask], delayR[index & kDelayMask]);
        ringValidFrom_ = w_ - kHistory;
    }

    void CorridorEngine::applyLookahead(const DeckControls& controls) noexcept
    {
        const double seconds = std::isfinite(controls.lookaheadSeconds)
                                   ? std::clamp(controls.lookaheadSeconds, 0.0, kMaxLookaheadSeconds)
                                   : 0.0;
        const std::int64_t samples = std::llround(seconds * fs_);
        const bool changed = samples != lookahead_ || controls.reportLookahead != reportLookahead_;
        // 6.6.2: a change applies only while the transport is stopped; until then it is PENDING.
        lookaheadPending_ = changed && playing_;
        if (!changed || playing_)
            return;
        lookahead_ = samples;
        reportLookahead_ = controls.reportLookahead;
        // Stopped, a reported lookahead moves the resting head: it settles there behind the stop fade.
        if (tapeActive())
            requestRelocation(Relocation::Settle);
    }

    std::int64_t CorridorEngine::computeRestLag() const noexcept
    {
        // 6.6.1: L_D + LA playing in real time; L_D offline; L_D stopped unless the lookahead is reported.
        std::int64_t lag = kLatency;
        if (playing_ ? !offline_ : reportLookahead_)
            lag += lookahead_;
        // A lookahead the ring cannot hold would sit beyond the far wall: keep the rest within half the corridor.
        if (ring_ != nullptr)
            lag = std::min(lag, std::max<std::int64_t>(kLatency, corridor_ / 2));
        return lag;
    }

    void CorridorEngine::acceptPosition(const DeckTransport& transport) noexcept
    {
        if (!transport.hasPpq || !std::isfinite(transport.ppq))
        {
            seek_.reference = false;
            seek_.pending = false;
            return;
        }
        const bool tempo = transport.hasTempo && transport.bpm > 0.0 && std::isfinite(transport.bpm);
        seek_.bpm = tempo ? transport.bpm : (seek_.reference ? seek_.bpm : 120.0);
        seek_.ppq = transport.ppq;
        seek_.at = w_;
        seek_.reference = true;
    }

    bool CorridorEngine::detectSeek(const DeckTransport& transport) noexcept
    {
        // 6.6.5 [rev-dsp F18]: a PPQ that left the expected trajectory by more than max(10 ms, 2.5 host ticks) is a
        // jump; it is a seek if it is not the host's loop wrap and the next block carries on from the new position.
        // Returns whether a seek was confirmed in this block.
        if (!transport.hasPpq || !std::isfinite(transport.ppq))
        {
            seek_.reference = false;
            seek_.pending = false;
            return false;
        }
        if (!seek_.reference)
        {
            acceptPosition(transport);
            return false;
        }
        const double beatsPerSample = seek_.bpm / (60.0 * fs_);
        const double expectedOld = seek_.ppq + static_cast<double>(w_ - seek_.at) * beatsPerSample;
        const double threshold = std::max(kSeekMinMs / 1000.0 * seek_.bpm / 60.0, kSeekTicks / ticksPerBeat_);
        const double ppq = transport.ppq;

        bool onOld = std::abs(ppq - expectedOld) <= threshold;
        if (!onOld && transport.looping && transport.loopEndPpq > transport.loopStartPpq && ppq < expectedOld)
        {
            // The known loop wrap: the expected position folded back into the loop.
            const double length = transport.loopEndPpq - transport.loopStartPpq;
            if (expectedOld >= transport.loopEndPpq - threshold)
            {
                const double folded =
                    transport.loopStartPpq + std::fmod(std::max(0.0, expectedOld - transport.loopStartPpq), length);
                const double distance = std::abs(ppq - folded);
                onOld = distance <= threshold || std::abs(distance - length) <= threshold;
            }
        }

        if (!seek_.pending)
        {
            if (onOld)
            {
                acceptPosition(transport);
                return false;
            }
            seek_.pending = true;
            seek_.pendingPpq = ppq;
            seek_.pendingBpm = transport.hasTempo && transport.bpm > 0.0 ? transport.bpm : seek_.bpm;
            seek_.pendingAt = w_;
            return false;
        }

        if (onOld)
        {
            // The old trajectory resumed: the jump was a one-block glitch.
            seek_.pending = false;
            acceptPosition(transport);
            return false;
        }
        const double expectedNew =
            seek_.pendingPpq + static_cast<double>(w_ - seek_.pendingAt) * seek_.pendingBpm / (60.0 * fs_);
        if (std::abs(ppq - expectedNew) <= threshold)
        {
            // The jump persisted into this block: a seek, at the sample where it happened.
            const std::int64_t at = seek_.pendingAt;
            seek_.pending = false;
            acceptPosition(transport);
            onSeek(at);
            return true;
        }
        // Yet another jump: it must persist in its turn.
        seek_.pendingPpq = ppq;
        seek_.pendingBpm = transport.hasTempo && transport.bpm > 0.0 ? transport.bpm : seek_.bpm;
        seek_.pendingAt = w_;
        return false;
    }

    void CorridorEngine::onStart(const DeckTransport& transport) noexcept
    {
        // 6.6.5: wD = w; the head sits at d0 and may read the d0 samples before wD (6.6.1 [rev-dsp F18]).
        ++status_.starts;
        wD_ = w_;
        seek_ = {};
        acceptPosition(transport);
        sag_ = {};
        if (tapeActive())
            requestRelocation(Relocation::Start);
    }

    void CorridorEngine::onStop() noexcept
    {
        // 6.6.5: a 10 ms fade, a flush, STOPPED.
        ++status_.stops;
        wD_ = w_;
        seek_ = {};
        sag_ = {};
        if (tapeActive())
            requestRelocation(Relocation::Flush);
    }

    void CorridorEngine::onSeek(std::int64_t at) noexcept
    {
        // A seek means resync: the lag returns to rest, and nothing older than wD - d0 is read (6.6.1, 6.6.5).
        ++status_.seeks;
        wD_ = at;
        if (tapeActive())
            requestRelocation(Relocation::Seek);
    }

    void CorridorEngine::requestRelocation(Relocation kind) noexcept
    {
        // One waits at a time: a RING FULL resync is never replaced; otherwise the latest request stands. All of them
        // go to the rest position current when they start.
        if (pending_ != Relocation::RingFull)
            pending_ = kind;
    }

    void CorridorEngine::startRelocation(Relocation kind, std::int64_t newest) noexcept
    {
        const Fix rest = fromInt(newest - restLag_);
        const std::int64_t floor = wD_ - restLag_;
        if (main_.p == rest)
        {
            // Already at rest: nothing to hear, only the new floor.
            main_.floor = floor;
            return;
        }
        old_ = main_;
        old_.step = lastStep_ < kZero ? kZero : lastStep_;
        oldActive_ = true;
        main_.p = rest;
        main_.floor = floor;
        main_.step = kOne;
        lastStep_ = kOne;
        sag_ = {};
        xfade_.active = true;
        xfade_.k = 0;
        xfade_.stopLaw = !playing_;
        xfade_.length = xfade_.stopLaw ? stopFade_ : resyncOut_;
        xfade_.ringFull = kind == Relocation::RingFull;
    }

    void CorridorEngine::restAll(std::int64_t newest) noexcept
    {
        main_.p = fromInt(newest - restLag_);
        main_.floor = wD_ - restLag_;
        main_.step = kOne;
        oldActive_ = false;
        xfade_ = {};
        pending_ = Relocation::None;
        sag_ = {};
        lastStep_ = kOne;
    }

    bool CorridorEngine::tapeActive() const noexcept
    {
        return ring_ != nullptr && (tapeWanted_ || modeCount_ > 0);
    }

    void CorridorEngine::noteState(CorridorState state, std::int64_t newest) noexcept
    {
        if (state != status_.state)
        {
            status_.state = state;
            status_.stateSince = newest;
        }
    }

    // ---- Per sample ----

    StereoFrame CorridorEngine::tapeSample(std::int64_t newest, double requested) noexcept
    {
        // Relocations: end a finished crossfade, meet the far wall, start what waits.
        if (xfade_.active && xfade_.k >= xfade_.length)
        {
            xfade_ = {};
            oldActive_ = false;
        }
        Fix d = sub(fromInt(newest), main_.p);
        if (playing_ && d >= fromInt(corridor_) && pending_ != Relocation::RingFull &&
            !(xfade_.active && xfade_.ringFull))
        {
            // RING FULL (6.6.3): d reached C. A resync to rest behind the crossfade, once.
            ++status_.ringFulls;
            pending_ = Relocation::RingFull;
        }
        if (!xfade_.active && pending_ != Relocation::None)
        {
            const Relocation kind = pending_;
            pending_ = Relocation::None;
            startRelocation(kind, newest);
            d = sub(fromInt(newest), main_.p);
        }

        // The main voice's step to the next sample, and the rate its kernel is read with.
        const Fix bank = sub(d, fromInt(kLatency));
        if (bank < kZero)
            ++status_.wallViolations; // never: the walls below keep d >= L_D
        Fix next;
        double rate = 1.0;
        CorridorState state = CorridorState::Locked;
        if (!playing_)
        {
            // STOPPED: the delayed input at 1.00x (6.6.3).
            next = add(main_.p, kOne);
            state = CorridorState::Stopped;
        }
        else if (requested > 1.0)
        {
            state = bank > kZero ? CorridorState::Bank : CorridorState::Starved;
            if (sag_.active)
            {
                const double sagRate = 1.0 + sagBank(sag_.bank0, sag_.k, sagLength_) -
                                       sagBank(sag_.bank0, sag_.k + 1, sagLength_);
                if (requested < sagRate)
                    sag_ = {}; // asked for less than the sag still spends: follow the request again
            }
            if (!sag_.active)
            {
                if (bank <= kZero)
                {
                    next = add(main_.p, kOne); // at the near wall: STARVED, copying samples
                }
                else if (toDouble(bank) <= (requested - 1.0) * 0.5 * static_cast<double>(sagLength_))
                {
                    // Exactly (r - 1) T / 2 left: the sag to 1.00x begins (6.6.3).
                    sag_ = {true, toDouble(bank), 0};
                    ++status_.sags;
                    status_.sagStartedAt = newest;
                }
                else
                {
                    next = add(main_.p, fromDouble(requested));
                    rate = requested;
                }
            }
            if (sag_.active)
            {
                // The closed-form trajectory: d = L_D + B(k), so the head lands on the wall, whole, at k = T.
                const double now = sagBank(sag_.bank0, sag_.k, sagLength_);
                const double after = sagBank(sag_.bank0, sag_.k + 1, sagLength_);
                rate = 1.0 + now - after;
                next = sub(fromInt(newest + 1 - kLatency), fromDouble(after));
                if (++sag_.k >= sagLength_)
                    sag_ = {};
            }
        }
        else
        {
            sag_ = {};
            if (requested == 1.0 && main_.p.f != 0)
            {
                // The unity micro-glide (6.4.4, [rev-dsp F15]): +2^-14 per sample until the position is whole, the
                // last step landing exactly on it. HOLDING then copies samples.
                const std::uint64_t toWhole = ~main_.p.f + 1;
                const Fix step{1, toWhole <= kMicroGlide ? toWhole : kMicroGlide};
                next = add(main_.p, step);
                rate = 1.0 + static_cast<double>(step.f) * 0x1p-64;
            }
            else
            {
                next = add(main_.p, fromDouble(requested));
                rate = requested;
            }
            if (requested < 1.0)
                state = CorridorState::Behind;
            else
                state = main_.p == fromInt(newest - restLag_) ? CorridorState::Locked : CorridorState::Holding;
        }
        if (xfade_.active && xfade_.ringFull)
            state = CorridorState::RingFull;
        noteState(state, newest);

        // Read: the main voice, and the old one while the crossfade runs.
        StereoFrame out = readVoice(main_, rate, newest);
        if (xfade_.active)
        {
            // The old voice keeps its rate, never nearer than L_D.
            const Fix oldBank = sub(sub(fromInt(newest), old_.p), fromInt(kLatency));
            Fix maxStep = add(kOne, oldBank);
            if (maxStep < kZero)
                maxStep = kZero;
            const Fix oldStep = old_.step < maxStep ? old_.step : maxStep;
            const StereoFrame fading = readVoice(old_, toDouble(oldStep), newest);
            const Gains g = xfade_.stopLaw ? stopGains(xfade_.k, xfade_.length)
                                           : resyncGains(xfade_.k, resyncIn_, resyncOut_);
            out.left = static_cast<float>(g.in * out.left + g.out * fading.left);
            out.right = static_cast<float>(g.in * out.right + g.out * fading.right);
            old_.p = add(old_.p, oldStep);
            ++xfade_.k;
        }

        lastStep_ = sub(next, main_.p);
        main_.p = next;
        return out;
    }

    StereoFrame CorridorEngine::readVoice(const Voice& voice, double rate, std::int64_t newest) noexcept
    {
        const Fix p = voice.p;
        const double halfWidth = reader_.halfWidth(rate);
        const auto reach = static_cast<std::int64_t>(std::ceil(halfWidth)) + 1;
        const std::int64_t oldest = newest - ring_->capacity() + 1;
        const std::int64_t floor = std::max({voice.floor, ringValidFrom_, oldest});
        const std::int64_t i = p.i;
        const float* const l = ring_->left(i);
        const float* const r = ring_->right(i);
        if (i - reach >= floor && i + reach <= newest)
            return reader_.read(l, r, p.f, rate);

        // Near an edge: the taps the kernel touches (ceil(f - W) .. floor(f + W) around i) from a copy, with
        // silence below the floor (wD - d0, 6.6.1) and beyond the newest input.
        const double f = static_cast<double>(p.f) * 0x1p-64;
        const auto first = static_cast<std::int64_t>(std::ceil(f - halfWidth));
        const auto last = static_cast<std::int64_t>(std::floor(f + halfWidth));
        if (i + first < oldest || i + last > newest)
            ++status_.wallViolations; // never: the walls keep every read inside the ring's newest frames
        if (i + first < std::max(voice.floor, ringValidFrom_))
            ++status_.floorReads;
        float windowL[2 * kMaxReach + 1];
        float windowR[2 * kMaxReach + 1];
        for (std::int64_t k = -reach; k <= reach; ++k)
        {
            const std::int64_t at = i + k;
            const bool inside = at >= floor && at <= newest;
            const auto slot = static_cast<std::size_t>(k + reach);
            windowL[slot] = inside ? l[k] : 0.0f;
            windowR[slot] = inside ? r[k] : 0.0f;
        }
        return reader_.read(windowL + reach, windowR + reach, p.f, rate);
    }

    void CorridorEngine::endBlock(double requested) noexcept
    {
        CorridorStatus& s = status_;
        s.tapeRequested = tapeWanted_;
        s.ringReady = ring_ != nullptr;
        s.playing = playing_;
        s.offline = offline_;
        s.crossfading = xfade_.active || pending_ != Relocation::None;
        s.lookaheadPending = lookaheadPending_;
        s.written = w_;
        s.lastDiscontinuity = wD_;
        s.restLag = restLag_;
        const Fix d = sub(fromInt(w_), main_.p);
        s.lag = toDouble(sub(d, fromInt(restLag_)));
        s.bank = toDouble(sub(d, fromInt(kLatency)));
        s.corridor = ring_ != nullptr ? corridor_ : 0;
        s.requestedRate = requested;
        s.playedRate = toDouble(lastStep_);
        s.sagLength = sagLength_;
    }
}
