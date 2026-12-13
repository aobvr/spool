#include "spool_core/CorridorEngine.h"

#include "spool_core/Units.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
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

        // A splice's checks read the audio one loop away with the sinc reader at rate 1, which reaches 33 samples either
        // side of a position; a few more for safety.
        constexpr std::int64_t kSpliceReach = 40;
        static_assert(kSpliceReach <= SourceRing::kGuard, "the ring's guard zone covers the splice reads");
        // A window quieter than -90 dBFS proves nothing (as the loop tracker's): silence onto silence is a match,
        // silence against sound a mismatch.
        constexpr double kQuietMeanSquare = 1e-9;
        // A splice candidate replaces the one chosen so far only when it measures higher by more than this, so an
        // exactly periodic loop keeps the exact Lambda, where its correlation is 1 to within the reader's floor.
        constexpr double kBetter = 1e-9;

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

        // A position rounded to the nearest whole sample, and rounded up.
        std::int64_t nearestWhole(Fix x) noexcept
        {
            return x.i + (x.f >= (std::uint64_t{1} << 63) ? 1 : 0);
        }

        std::int64_t ceilWhole(Fix x) noexcept
        {
            return x.i + (x.f != 0 ? 1 : 0);
        }

        // The host's transport as the tag table and the loop tracker read it.
        HostPosition hostOf(const DeckTransport& transport) noexcept
        {
            HostPosition host;
            host.playing = transport.playing;
            host.hasPpq = transport.hasPpq;
            host.ppq = transport.ppq;
            host.hasTempo = transport.hasTempo;
            host.bpm = transport.bpm;
            host.hasLoop = transport.looping;
            host.loopStartPpq = transport.loopStartPpq;
            host.loopEndPpq = transport.loopEndPpq;
            return host;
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
        case CorridorState::Priming:
            return "PRIMING";
        case CorridorState::Loop:
            return "LOOP";
        case CorridorState::PreRoll:
            return "PRE-ROLL";
        case CorridorState::Gesture:
            return "GESTURE";
        case CorridorState::Returning:
            return "RETURNING";
        }
        return "?";
    }

    double CorridorEngine::preRollSamples(double loopSamples, double beatSamples, double rate, double sampleRate) noexcept
    {
        // 6.6.4: (Lambda + 1 beat)(1 - 1/r) + 20 ms. Played at r from the first note, a bank of that much lasts until a
        // loop and a beat have been recorded, with the 20 ms over: room for the first splice's crossfade at the near
        // wall. Without the beat the head would meet the wall exactly as the loop completes [rev-pu PU4].
        if (!(rate > 1.0) || !std::isfinite(rate) || !(loopSamples > 0.0) || !std::isfinite(loopSamples) ||
            !(beatSamples >= 0.0) || !std::isfinite(beatSamples))
            return 0.0;
        return (loopSamples + beatSamples) * (1.0 - 1.0 / rate) + kPreRollMarginMs / 1000.0 * saneRate(sampleRate);
    }

    double CorridorEngine::bankLifetime(double bankSamples, double rate) noexcept
    {
        if (!(rate > 1.0))
            return std::numeric_limits<double>::infinity();
        return std::max(0.0, bankSamples) / (rate - 1.0);
    }

    std::int64_t CorridorEngine::lookaheadFill() const noexcept
    {
        // The lookahead part of the resting lag in this mode (6.6.1): LA playing in real time, and offline while it is
        // reported; 0 otherwise.
        return std::max<std::int64_t>(0, restLag_ - kLatency);
    }

    CorridorEngine::Fill CorridorEngine::loopPreRoll(const DeckTransport& transport,
                                                     const DeckControls& controls) const noexcept
    {
        // 6.6.4: a start at the remembered loop's start (within one tick, or up to 2.5 ticks early behind a latent
        // plugin [M20]) with the same host loop points (they stand for song or pattern mode), or any start with a typed
        // loop, at a ratio above 1. The loop must fit the ring with a second to spare, or slip could never use it.
        Fill none;
        if (controls.ignoreSpeed || !transport.playing || ring_ == nullptr)
            return none;
        const double cents = std::isfinite(controls.speedCents) ? controls.speedCents : 0.0;
        const double rate = std::clamp(units::ratioFromCents(cents), kMinRatio, kMaxRatio);
        if (!(rate > 1.0))
            return none;
        const double bpm = transport.hasTempo && transport.bpm > 0.0 && std::isfinite(transport.bpm) ? transport.bpm
                                                                                                    : 120.0;
        double beats = 0.0;
        double startPpq = transport.ppq;
        if (tracker_.setting() == LoopTracker::Setting::Typed)
        {
            beats = tracker_.lengthBeats();
        }
        else if (tracker_.setting() == LoopTracker::Setting::Auto && tracker_.startsAtMemory(hostOf(transport)))
        {
            beats = tracker_.memory().lengthBeats;
            startPpq = tracker_.memory().startPpq;
        }
        const double lambda = toDouble(LoopTracker::samplesFor(beats, fs_, bpm));
        if (!(lambda > 0.0) || lambda + LoopTracker::kRingSpareSeconds * fs_ > static_cast<double>(corridor_))
            return none;
        const double beat = 60.0 * fs_ / bpm;
        Fill fill;
        fill.length = static_cast<std::int64_t>(std::ceil(preRollSamples(lambda, beat, rate, fs_) - 1e-9));
        fill.loop = true;
        // The first note: where the PPQ reaches the loop's start. Behind a latent plugin FL sets the playing flag up to
        // two ticks before the song's audio arrives [M20].
        fill.from = w_;
        if (transport.hasPpq && std::isfinite(transport.ppq) && transport.ppq < startPpq)
            fill.from += static_cast<std::int64_t>(std::ceil((startPpq - transport.ppq) * 60.0 * fs_ / bpm - 1e-6));
        return fill;
    }

    double CorridorEngine::wallIn(double bank, double rate) const noexcept
    {
        // 6.6.3: the head spends the bank at r until (r - 1) T / 2 is left, then sags to the wall over T.
        if (sag_.active)
            return static_cast<double>(sagLength_ - sag_.k);
        if (!(bank > 0.0))
            return 0.0;
        const double lead = bank / (rate - 1.0) - 0.5 * static_cast<double>(sagLength_);
        return (lead > 0.0 ? lead : 0.0) + static_cast<double>(sagLength_);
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
        spliceFade_ = lengthOf(kSpliceMs, fs_);
        spliceLead_ = std::max(spliceFade_ + kWallMargin, (sagLength_ + 1) / 2);

        // The tag table covers the largest ring, so adopting a ring of any size later never allocates (6.6.1).
        const auto maxCorridor = static_cast<std::int64_t>(std::ceil(kMaxRingSeconds * fs_));
        if (tags_.capacity() != TagTable::entriesFor(maxCorridor) || tags_.sampleRate() != fs_)
            tags_ = TagTable(maxCorridor, fs_);
        tags_.restart(0);

        w_ = 0;
        wD_ = 0;
        playing_ = false;
        offline_ = false;
        playOut_ = false;
        lastSound_ = -1;
        tapeWanted_ = false;
        ignoreSpeed_ = false;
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
        tracker_.prepare(fs_, ring_ != nullptr ? corridor_ : 0);
        slip_ = {};
        loopConfirmed_ = false;
        loopConfirmedFrom_ = 0;
        refuteAt_ = -1;
        refuteWrap_ = 0;
        gestures_.prepare(fs_);
        gain_ = 1.0;
        oldGain_ = 1.0;
        startW_ = 0;
        dropReturn();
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

    CorridorEngine::Gains CorridorEngine::spliceGains(std::int64_t k, std::int64_t length, double correlation) noexcept
    {
        if (k <= 0)
            return {0.0, 1.0};
        if (k >= length)
            return {1.0, 0.0};
        // 7.4: the linear pair (1 - t, t) normalised so that ga^2 + gb^2 + 2 c ga gb = 1. For c = 1 the norm is 1 (a
        // linear fade, right for identical audio); for c = 0 it is sqrt(u^2 + v^2) (equal power, right for unrelated
        // audio).
        const double c = std::isnan(correlation) ? 0.0 : std::clamp(correlation, 0.0, 1.0);
        const double t = static_cast<double>(k) / static_cast<double>(length);
        const double u = 1.0 - t;
        const double v = t;
        const double norm = std::sqrt(u * u + v * v + 2.0 * c * u * v);
        return {v / norm, u / norm};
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

        beginBlock(transport, controls, frames);
        // The loop tracker's check reads this block's input before an in-place output can overwrite it.
        feedLoop(inLeft, inRight, frames);

        float* const delayL = delayLeft_.get();
        float* const delayR = delayRight_.get();
        double requested = lastRequested_;
        for (int n = 0; n < frames; ++n)
        {
            // Read the input before writing the output: the buffers may be the same.
            const float xl = inLeft[n];
            const float xr = inRight[n];
            const std::int64_t newest = w_;
            if (std::abs(xl) > kSilence || std::abs(xr) > kSilence)
                lastSound_ = newest; // the play-out's end (6.6.5)
            delayL[newest & kDelayMask] = xl;
            delayR[newest & kDelayMask] = xr;
            if (ring_ != nullptr)
                ring_->push(xl, xr);
            if (refuteAt_ >= 0 && newest >= refuteAt_)
                refute();

            // The rate the speed asks for (7.3), times the bend (6.7); the closed moves of 6.7 act on top of it. With the
            // speed ignored (a MASTER-role render, 6.8.4) it is exactly 1 before the bend; the pipeline runs on underneath.
            const double piped = std::clamp(pipeline_.next(), 0.0, kMaxRatio);
            const double bend = gestures_.nextBend();
            requested = std::clamp((ignoreSpeed_ ? 1.0 : piped) * bend, 0.0, kMaxRatio);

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

    void CorridorEngine::beginBlock(const DeckTransport& transport, const DeckControls& controls, int frames) noexcept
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
        // 6.6.5: in an EFFECT-role render a stop with slowed audio behind the head plays it out first. Decided before
        // the rest lag is recomputed, so the lag it looks at is the one the head played with. The flag clearing (the
        // host left offline mode or the role) or TAPE letting go ends a play-out with the stop's fade and flush.
        if (wasPlaying && !playing_)
            playOut_ = controls.playOut && backlogWaiting();
        else if (playOut_ && !playing_ && (!controls.playOut || !tapeWanted_))
            endPlayOut();
        applyLookahead(controls);
        restLag_ = computeRestLag();

        // The speed ignored from now on (a MASTER-role render found while TAPE plays, 6.8.4): back to rest behind the
        // fast-attack crossfade, so the output is the input d0 late. Asked for before the transport's own relocations,
        // so a start's (with its PRE-ROLL) replaces it; the first block after prepare is at rest already.
        if (controls.ignoreSpeed && !ignoreSpeed_ && w_ > 0 && wasPlaying && playing_ && tapeActive())
            requestRelocation(Relocation::Settle);
        ignoreSpeed_ = controls.ignoreSpeed;

        // The tag table and the loop tracker see the block first (6.6.1, 6.6.4): the seek detection needs to know
        // whether a jump was the loop's wrap.
        bool hostWrap = false;
        bool observedWrap = false;
        observeLoop(transport, controls, frames, hostWrap, observedWrap);

        // A discontinuity for the ratio pipeline (7.3): a transport start, a seek confirmed in this block, a host
        // reset or a gap in calls. A stop is none: the head plays 1.00x while stopped, and the next start is one.
        bool discontinuity = false;
        if (wasPlaying && !playing_)
            onStop();
        else if (!wasPlaying && playing_)
        {
            onStart(transport, controls);
            discontinuity = true;
        }
        else if (playing_)
            discontinuity = detectSeek(transport, hostWrap, observedWrap);

        if (controls.discontinuity)
        {
            // A host reset or a gap in calls: a seek at once (6.6.5). Stopped, the head is at rest anyway, or goes there
            // now from a play-out, as the stop would have taken it.
            seek_ = {};
            acceptPosition(transport);
            if (playing_)
                onSeek(w_);
            else if (playOut_)
                endPlayOut();
            else
                wD_ = w_;
            discontinuity = true;
        }

        if (controls.reprime)
            reprime();

        if (controls.returnToRest)
        {
            ++status_.returns;
            if (tapeActive())
                requestRelocation(Relocation::Return);
        }

        // The gestures (6.7): this block's parameters, presses and settings. They act only while TAPE plays; otherwise
        // a press is dropped. A Return pressed waits for the next beat or bar as heard (armReturn).
        bpm_ = transport.hasTempo && transport.bpm > 0.0 && std::isfinite(transport.bpm) ? transport.bpm : 120.0;
        beatsPerBar_ = controls.beatsPerBar > 0.0 && std::isfinite(controls.beatsPerBar) ? controls.beatsPerBar : 4.0;
        returnQuant_ = controls.gestures.returnQuant;
        gestures_.control(controls.gestures, bpm_);
        if (!running() || !tapeActive())
        {
            gestures_.reset();
            dropReturn();
        }
        else if (controls.gestures.returnPressed)
        {
            armReturn(returnQuant_, w_);
        }
        returnSearch_ = returnArmed_; // this block's tags may hold the grid line now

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
            // the old ring: IDLE, or stopped with the flush over (and no play-out, 6.6.5).
            const bool quiet = !tapeActive() || (!running() && !xfade_.active && pending_ == Relocation::None);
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
        // The ring holds nothing from before now, so the loop tracker starts its play over (it keeps its memory).
        tracker_.setCorridor(corridor_);
        tracker_.restart(w_);
        slip_ = {};
        loopConfirmed_ = false;
        refuteAt_ = -1;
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
        // 6.6.2 [FL 26.2 M5]: while reported, the lookahead stays far below any loop length.
        const bool finite = std::isfinite(controls.lookaheadSeconds);
        const double limit = controls.reportLookahead ? kMaxReportedLookaheadSeconds : kMaxLookaheadSeconds;
        const double seconds = finite ? std::clamp(controls.lookaheadSeconds, 0.0, limit) : 0.0;
        const bool capped = finite && controls.reportLookahead && controls.lookaheadSeconds > limit;
        const std::int64_t samples = std::llround(seconds * fs_);
        const bool changed = samples != lookahead_ || controls.reportLookahead != reportLookahead_ ||
                             capped != lookaheadCapped_;
        // 6.6.2: a change applies only while the transport is stopped, and a play-out is over (6.6.5); until then it is
        // PENDING. The first block after prepare has played nothing yet, so it takes the setting at once (a Deck
        // prepared while the host plays).
        const bool hold = running() && w_ > 0;
        lookaheadPending_ = changed && hold;
        if (!changed || hold)
            return;
        lookahead_ = samples;
        reportLookahead_ = controls.reportLookahead;
        lookaheadCapped_ = capped;
        // Stopped, a reported lookahead moves the resting head: it settles there behind the stop fade.
        if (tapeActive())
            requestRelocation(Relocation::Settle);
    }

    std::int64_t CorridorEngine::computeRestLag() const noexcept
    {
        // 6.6.1: L_D + LA playing in real time. Offline, L_D + LA while the lookahead is reported, because FL removes
        // exactly the reported latency from the export's head [FL 26.2 M5], and L_D while it is not, so an export is
        // never shifted by a lookahead left set for auditioning. Stopped, L_D unless the lookahead is reported. A play-out
        // after a stop (6.6.5) keeps the playing rest.
        std::int64_t lag = kLatency;
        if (running() ? (!offline_ || reportLookahead_) : reportLookahead_)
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

    bool CorridorEngine::detectSeek(const DeckTransport& transport, bool hostWrap, bool observedWrap) noexcept
    {
        // 6.6.5 [rev-dsp F18]: a PPQ that left the expected trajectory by more than max(10 ms, 2.5 host ticks) is a
        // jump; it is a seek if it is not the loop's wrap and the next block carries on from the new position. The
        // host's loop wrap (the tag table's: a jump by its loop points' length, also seen L early behind a latent
        // plugin [FL 26.2 M20], or inside the last block) counts at once. A backward jump the loop tracker took for a
        // loop's wrap without loop points is a provisional loop (6.6.4): it never counts as a seek, but it must persist
        // like one, so a one-block glitch backwards stays a glitch. Returns whether a seek was confirmed in this block.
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
        const bool onOld = std::abs(ppq - expectedOld) <= threshold;

        const auto hold = [&]
        {
            seek_.pending = true;
            seek_.pendingWrap = observedWrap;
            seek_.pendingPpq = ppq;
            seek_.pendingBpm = transport.hasTempo && transport.bpm > 0.0 ? transport.bpm : seek_.bpm;
            seek_.pendingAt = w_;
        };

        if (!seek_.pending)
        {
            if (onOld || hostWrap)
                acceptPosition(transport);
            else
                hold();
            return false;
        }

        // The old trajectory folded back into the host's loop: the host wrapped in the block after a one-block glitch.
        // The tag table measures that wrap from the glitched position, so it is no loop wrap there; from the position
        // before the glitch it is (as MS1 folded every jump).
        bool onOldThroughWrap = false;
        if (!onOld && transport.looping && transport.loopEndPpq > transport.loopStartPpq && ppq < expectedOld
            && expectedOld >= transport.loopEndPpq - threshold)
        {
            const double length = transport.loopEndPpq - transport.loopStartPpq;
            const double folded =
                transport.loopStartPpq + std::fmod(std::max(0.0, expectedOld - transport.loopStartPpq), length);
            const double distance = std::abs(ppq - folded);
            onOldThroughWrap = distance <= threshold || std::abs(distance - length) <= threshold;
        }
        if (onOld || onOldThroughWrap)
        {
            // The old trajectory resumed, perhaps through the loop's wrap: the jump was a one-block glitch.
            seek_.pending = false;
            acceptPosition(transport);
            return false;
        }
        const double expectedNew =
            seek_.pendingPpq + static_cast<double>(w_ - seek_.pendingAt) * seek_.pendingBpm / (60.0 * fs_);
        if (std::abs(ppq - expectedNew) <= threshold || hostWrap)
        {
            // The jump persisted into this block (and may have wrapped since): a seek, at the sample where it happened;
            // or a loop's wrap seen without loop points, which stands.
            const std::int64_t at = seek_.pendingAt;
            const bool wrap = seek_.pendingWrap;
            seek_.pending = false;
            acceptPosition(transport);
            if (wrap)
                return false;
            onSeek(at);
            return true;
        }
        // Yet another jump: it must persist in its turn.
        hold();
        return false;
    }

    void CorridorEngine::onStart(const DeckTransport& transport, const DeckControls& controls) noexcept
    {
        // 6.6.5: wD = w; then a pre-roll (6.6.4), silence for LA (6.6.2), or straight audio. Straight audio: the head
        // sits at d0 and may read the d0 samples before wD, the delayed input THRU plays too (6.6.1 [rev-dsp F18]). A
        // bank to fill (the larger of the lookahead's and the loop's pre-roll): PRE-ROLL, L_D + F behind the newest
        // input, waiting for the song's first note. A play-out still under way (6.6.5) ends here: its backlog goes
        // behind the start's crossfade, as the flush it waited for.
        ++status_.starts;
        playOut_ = false;
        wD_ = w_;
        startW_ = w_;
        seek_ = {};
        acceptPosition(transport);
        sag_ = {};
        slip_ = {};
        refuteAt_ = -1;
        gestures_.reset();
        dropReturn();
        status_.preRoll = 0;
        status_.preRollLoop = false;
        if (!tapeActive())
            return;
        Fill fill;
        fill.length = lookaheadFill();
        fill.from = std::max(w_, tracker_.audioStart());
        if (const Fill loop = loopPreRoll(transport, controls); loop.length > fill.length)
        {
            fill.length = loop.length;
            fill.from = std::max(fill.from, loop.from);
            fill.loop = true;
            ++status_.preRolls;
        }
        status_.preRoll = fill.length;
        status_.preRollLoop = fill.loop;
        requestRelocation(Relocation::Start, fill);
    }

    void CorridorEngine::onStop() noexcept
    {
        // 6.6.5: a 10 ms fade, a flush, STOPPED. In an EFFECT-role render with slowed audio behind the head (beginBlock
        // decided it), the head plays that out first, a move of 6.7 finishing as it would play; loop slip stops
        // planning, as the transport no longer loops. The fade and flush come where it has passed the last sound.
        ++status_.stops;
        seek_ = {};
        slip_ = {};
        refuteAt_ = -1;
        if (playOut_)
        {
            ++status_.playOuts;
            status_.playOutAt = w_;
            status_.playOutBacklog = toDouble(sub(fromInt(lastSound_ + 1), main_.p));
            return;
        }
        wD_ = w_;
        sag_ = {};
        gestures_.reset();
        dropReturn();
        if (tapeActive())
            requestRelocation(Relocation::Flush);
    }

    bool CorridorEngine::backlogWaiting() const noexcept
    {
        // Slowed audio waits behind the head: it plays at a ratio of at most 1 (BEHIND, or HOLDING's lag), behind its
        // rest, and has not passed the last input sample with sound. A speed-up has none to play out (6.6.5).
        return tapeActive() && lastRequested_ <= 1.0 && lagExact() > kZero && !(fromInt(lastSound_) < main_.p);
    }

    void CorridorEngine::endPlayOut() noexcept
    {
        // The play-out is over (6.6.5): the stop's 10 ms fade and flush from here, wD here, STOPPED.
        playOut_ = false;
        wD_ = w_;
        sag_ = {};
        gestures_.reset();
        dropReturn();
        restLag_ = computeRestLag();
        if (tapeActive())
            requestRelocation(Relocation::Flush);
    }

    void CorridorEngine::onSeek(std::int64_t at) noexcept
    {
        // A seek means resync: the lag returns to rest and the bank refills (6.6.5). Nothing older than wD - d0 is read
        // (6.6.1); with a lookahead nothing older than the new place's first sample, which the head waits for in silence
        // (6.6.2): the audio before it belongs to the old place.
        ++status_.seeks;
        wD_ = at;
        slip_ = {};
        refuteAt_ = -1;
        requestSeekRelocation(Relocation::Seek, at);
    }

    void CorridorEngine::requestSeekRelocation(Relocation kind, std::int64_t at) noexcept
    {
        Fill fill;
        fill.length = lookaheadFill();
        // Behind a latent plugin the new place's audio arrives L after the PPQ's jump, once a wrap has shown L [M20].
        fill.from = std::max(at, tracker_.audioStart());
        status_.preRoll = tapeActive() ? fill.length : 0;
        status_.preRollLoop = false;
        if (tapeActive())
            requestRelocation(kind, fill);
    }

    void CorridorEngine::requestRelocation(Relocation kind, Fill fill) noexcept
    {
        // One waits at a time: a RING FULL resync is never replaced; otherwise the latest request stands, with the bank
        // it fills. All of them go to the rest position current when they start, or to L_D + F with a bank to fill.
        if (pending_ != Relocation::RingFull)
        {
            pending_ = kind;
            pendingFill_ = fill;
        }
    }

    void CorridorEngine::startRelocation(Relocation kind, std::int64_t newest) noexcept
    {
        // Every relocation goes to rest: it ends a gesture's move (the outgoing voice keeps the gain it had, so a
        // stopped head stays silent as it fades) and an armed Return (6.7).
        oldGain_ = gain_;
        gain_ = 1.0;
        gestures_.cancel();
        dropReturn();
        if (kind == Relocation::Return)
            status_.lastReturnAt = newest;
        const Fill fill = pendingFill_;
        pendingFill_ = {};
        const bool fills = fill.length > 0;
        const std::int64_t lag = fills ? kLatency + fill.length : restLag_;
        const Fix target = fromInt(newest - lag);
        const Fix from = fromInt(fill.from);
        // A bank to fill: the head reads nothing older than the new place's first sample, and waits for it (PRE-ROLL).
        const std::int64_t floor = fills ? fill.from : wD_ - restLag_;
        filling_ = fills && target < from;
        fillUntil_ = fill.from;
        // At rest the head is no longer where a splice moved it, and its plans and rise are void.
        slip_.planned = false;
        slip_.rising = false;
        slip_.spliced = false;
        if (main_.p == target && (!fills || !(main_.p < from)))
        {
            // Already there, and nothing it reads goes silent: only the new floor.
            main_.floor = floor;
            return;
        }
        old_ = main_;
        old_.step = lastStep_ < kZero ? kZero : lastStep_;
        old_.ceiling = kNoCeiling;
        // A play-out's own relocations (RING FULL, Return) are a playing head's; its end's flush is a stop's (6.6.5).
        std::int64_t length = running() ? resyncOut_ : stopFade_;
        if (fills && old_.p < from)
        {
            // The old voice fades out before it reaches the new place's audio, which the head plays after its
            // PRE-ROLL: a stopped head L_D behind has L_D samples left before the song. Nothing of it is read.
            old_.ceiling = fill.from;
            const double step = toDouble(old_.step);
            if (step > 0.0)
            {
                const double toNew = toDouble(sub(from, old_.p)) / step;
                length = std::clamp<std::int64_t>(static_cast<std::int64_t>(std::ceil(toNew)), 1, length);
            }
        }
        oldActive_ = true;
        main_.p = target;
        main_.floor = floor;
        main_.ceiling = kNoCeiling;
        main_.step = kOne;
        lastStep_ = kOne;
        sag_ = {};
        xfade_ = {};
        xfade_.active = true;
        xfade_.k = 0;
        xfade_.law = running() ? Law::Resync : Law::Stop;
        xfade_.length = length;
        xfade_.ringFull = kind == Relocation::RingFull;
    }

    void CorridorEngine::restAll(std::int64_t newest) noexcept
    {
        main_.p = fromInt(newest - restLag_);
        main_.floor = wD_ - restLag_;
        main_.ceiling = kNoCeiling;
        main_.step = kOne;
        oldActive_ = false;
        xfade_ = {};
        pending_ = Relocation::None;
        pendingFill_ = {};
        filling_ = false;
        sag_ = {};
        lastStep_ = kOne;
        slip_.planned = false;
        slip_.rising = false;
        slip_.spliced = false;
        slip_.notRepeating = false;
        gestures_.cancel();
        gain_ = 1.0;
        oldGain_ = 1.0;
        dropReturn();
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

    // ---- Loop slip, per block (6.6.4) ----

    void CorridorEngine::observeLoop(const DeckTransport& transport, const DeckControls& controls, int frames,
                                     bool& hostWrap, bool& observedWrap) noexcept
    {
        const bool wasLooping = tracker_.looping();
        const double wasBeats = tracker_.lengthBeats();
        const LoopSource wasSource = tracker_.source();
        tracker_.setSetting(controls.loop, controls.typedLoopBars, controls.beatsPerBar);
        tracker_.setHostTicksPerBeat(ticksPerBeat_);

        const HostPosition host = hostOf(transport);

        const std::int64_t wrapsBefore = tracker_.wraps();
        const std::int64_t lastWrapBefore = tracker_.lastAudioWrap();
        const TagTable::Change change = tags_.write(w_, frames, host);
        tracker_.observe(change, host, frames);

        const bool jump = change.kind == TagTable::Change::Kind::Jump;
        hostWrap = jump && change.hostLoopWrap;
        observedWrap = jump && !hostWrap && tracker_.looping() &&
                       (tracker_.wraps() != wrapsBefore || tracker_.lastAudioWrap() != lastWrapBefore);

        // The loop dropped or changed (a seek, another span, the host's loop points changed, the position ran past its
        // end, the setting changed): loop mode drops (6.6.4).
        if (wasLooping &&
            (!tracker_.looping() || tracker_.lengthBeats() != wasBeats || tracker_.source() != wasSource))
            dropLoop();
        if (tracker_.status() != LoopStatus::Confirmed)
            loopConfirmed_ = false;
    }

    void CorridorEngine::feedLoop(const float* inLeft, const float* inRight, int frames) noexcept
    {
        if (ring_ == nullptr)
            return; // nothing to compare with yet: the tracker's loop stays provisional
        const LoopStatus before = tracker_.status();
        const LoopSource source = tracker_.source();
        const std::int64_t wrap = tracker_.lastAudioWrap();
        tracker_.feed(w_, frames, inLeft, inRight, *ring_);
        const LoopStatus after = tracker_.status();
        if (after == LoopStatus::Confirmed && !loopConfirmed_)
        {
            // Slip may use the loop from the sample its decision fell on, whatever the blocks (6.6.5).
            loopConfirmed_ = true;
            loopConfirmedFrom_ = tracker_.decidedAt();
        }
        // A backward jump without loop points was taken for a loop's wrap and did not resync; the audio after it did
        // not match the audio one span earlier, so it was a seek after all: dropped, and resynced where the tracker
        // decided, with wD at the jump (6.6.4).
        if (playing_ && before == LoopStatus::Provisional && source == LoopSource::ObservedWrap &&
            after != LoopStatus::Provisional && after != LoopStatus::Confirmed && tracker_.cause() == LoopCause::NoMatch)
        {
            refuteAt_ = tracker_.decidedAt();
            refuteWrap_ = wrap;
        }
    }

    void CorridorEngine::dropLoop() noexcept
    {
        // Loop mode drops; a head that a splice has moved resyncs, and detection starts again (6.6.4).
        if (slip_.spliced && playing_ && tapeActive())
            requestRelocation(Relocation::LoopDrop);
        slip_ = {};
        loopConfirmed_ = false;
    }

    void CorridorEngine::reprime() noexcept
    {
        // Re-prime (6.6.4, anti-goal X2): flush and start loop detection over. Playing, the head resyncs to rest behind
        // the fast-attack crossfade (7.4); nothing recorded before now is read again.
        ++status_.reprimes;
        wD_ = w_;
        tracker_.reprime(w_);
        slip_ = {};
        loopConfirmed_ = false;
        refuteAt_ = -1;
        if (tapeActive() && playing_)
            requestSeekRelocation(Relocation::Reprime, w_);
        else if (playOut_)
            endPlayOut(); // a play-out (6.6.5) is flushed too
    }

    void CorridorEngine::refute() noexcept
    {
        refuteAt_ = -1;
        if (!playing_)
            return;
        ++status_.seeks;
        wD_ = std::max(wD_, refuteWrap_);
        slip_ = {};
        requestSeekRelocation(Relocation::Seek, wD_);
    }

    bool CorridorEngine::slipReady(std::int64_t newest) const noexcept
    {
        // 6.6.4's permission: a confirmed loop (from its decision's sample), that fits in the ring with a second to
        // spare, with the tempo steady for the last pass; not while a jump waits to show whether it is a seek. Whether
        // enough is recorded for a splice is checked where it is placed.
        return ring_ != nullptr && loopConfirmed_ && newest >= loopConfirmedFrom_ &&
               tracker_.status() == LoopStatus::Confirmed && tracker_.fitsRing() && tracker_.tempoSteady(newest) &&
               !seek_.pending;
    }

    bool CorridorEngine::loopExpected() const noexcept
    {
        // PRIMING rather than STARVED: a loop that would fit the ring is known or seeded, and not refuted.
        const LoopStatus s = tracker_.status();
        return tracker_.setting() != LoopTracker::Setting::Off && tracker_.lengthBeats() > 0.0 &&
               tracker_.fitsRing() && s != LoopStatus::None && s != LoopStatus::NotRepeating;
    }

    std::int64_t CorridorEngine::recordedFrom() const noexcept
    {
        // The oldest sample of this play's loop audio: after the last discontinuity, after the song's audio arrived
        // behind a latent plugin (the tracker's audio start, M20), and held by the ring.
        return std::max({wD_, tracker_.audioStart(), ringValidFrom_});
    }

    double CorridorEngine::beatSamples() const noexcept
    {
        const double beats = tracker_.lengthBeats();
        return beats > 0.0 ? toDouble(tracker_.lambda()) / beats : 0.5 * fs_;
    }

    std::int64_t CorridorEngine::spliceSpan(double rate) const noexcept
    {
        // The source samples a voice reads through a splice's crossfade at this rate, rounded up, plus one.
        return static_cast<std::int64_t>(std::ceil(std::max(rate, 0.0) * static_cast<double>(spliceFade_))) + 1;
    }

    double CorridorEngine::nearLatest(double rate) const noexcept
    {
        // The bank at the near wall's latest splice start: room for the crossfade and the 64-sample margin, for the
        // sag if the splice is refused (6.6.3), and for the head's own audio through the crossfade to be recorded.
        return std::max((rate - 1.0) * static_cast<double>(spliceLead_),
                        static_cast<double>(spliceSpan(rate) + 2 - kLatency));
    }

    double CorridorEngine::farOpening(double rate) const noexcept
    {
        // The lag at which a forward splice opens: one loop plus the search, landing no nearer than rest and far
        // enough behind the newest input for the new voice's audio through the crossfade to be recorded.
        const std::int64_t whole = nearestWhole(tracker_.lambda());
        return static_cast<double>(whole + kSpliceSearch + std::max(restLag_, spliceSpan(rate) + kSpliceReach + 1));
    }

    // ---- Loop slip, per sample (6.6.4) ----

    void CorridorEngine::slipAt(std::int64_t newest, double requested, Fix d) noexcept
    {
        const Fix p = main_.p;
        const auto beat = static_cast<std::int64_t>(beatSamples());
        if (requested > 1.0)
        {
            // The near wall: a speed-up jumps back by a loop.
            const double bank = toDouble(d) - static_cast<double>(kLatency);
            const double latest = nearLatest(requested);
            if (slip_.planned && !slip_.back)
                slip_.planned = false;
            if (slip_.planned)
            {
                if (p >= fromInt(slip_.at) || (!slip_.wall && bank <= latest))
                    attemptSplice(newest, true, slip_.wall);
                return;
            }
            if (p < fromInt(slip_.retryFrom))
                return; // after a refusal the next try is a beat on
            if (bank <= 0.0)
            {
                // At the wall at 1.00x (PRIMING, STARVED, or after a refusal): the quietest window of the next beat.
                planSplice(newest, true, true, p.i + 1, p.i + beat, spliceSpan(1.0));
                return;
            }
            if (bank <= latest || sag_.active)
                return; // too near the wall for a crossfade checked over its own audio: the wall comes first
            // In the last beat before the latest start, the quietest window of what the head reads until then.
            const double source = requested * (bank - latest) / (requested - 1.0);
            if (source <= static_cast<double>(beat))
                planSplice(newest, true, false, ceilWhole(p), p.i + static_cast<std::int64_t>(std::floor(source)),
                           spliceSpan(requested));
            return;
        }
        if (requested < 1.0)
        {
            // The far wall: a slow-down jumps forward by a loop once the head is a loop behind.
            if (slip_.planned && slip_.back)
                slip_.planned = false;
            if (slip_.planned)
            {
                if (p >= fromInt(slip_.at))
                    attemptSplice(newest, false, false);
                return;
            }
            if (p < fromInt(slip_.retryFrom))
                return;
            if (toDouble(d) >= farOpening(requested))
                planSplice(newest, false, false, p.i + 1, p.i + beat, spliceSpan(requested));
            return;
        }
        slip_.planned = false;
    }

    void CorridorEngine::planSplice(std::int64_t newest, bool back, bool wall, std::int64_t from, std::int64_t to,
                                    std::int64_t span) noexcept
    {
        // The splice goes in the quietest window of `span` samples starting in [from, to], measured on audio already in
        // the ring: one loop back at the near wall (the head's own is not recorded yet), the head's own at the far
        // wall. Only places whose checks read this play's recorded audio count.
        const std::int64_t whole = nearestWhole(tracker_.lambda());
        const std::int64_t floorAt = recordedFrom();
        if (back)
            from = std::max(from, floorAt + whole + kSpliceSearch + kSpliceReach + (wall ? span : 0));
        else
            from = std::max(from, floorAt + kSpliceReach);
        const std::int64_t shift = back ? -whole : 0;
        to = std::min(to, newest - span - shift);
        if (to < from)
            return; // not recorded yet: try again at the next sample
        const auto energy = [&](std::int64_t i)
        {
            const double l = *ring_->left(i);
            const double r = *ring_->right(i);
            return l * l + r * r;
        };
        double sum = 0.0;
        for (std::int64_t i = from + shift; i < from + shift + span; ++i)
            sum += energy(i);
        double best = sum;
        std::int64_t bestAt = from;
        for (std::int64_t q = from + 1; q <= to; ++q)
        {
            sum += energy(q + shift + span - 1) - energy(q + shift - 1);
            if (sum < best)
            {
                best = sum;
                bestAt = q;
            }
        }
        slip_.planned = true;
        slip_.back = back;
        slip_.wall = wall;
        slip_.at = bestAt;
    }

    void CorridorEngine::attemptSplice(std::int64_t newest, bool back, bool wall) noexcept
    {
        slip_.planned = false;
        const auto beat = static_cast<std::int64_t>(beatSamples());
        const double rate = std::max(0.0, toDouble(lastStep_)); // both voices run at the head's rate through the fade
        const SpliceChoice choice = searchSplice(newest, back, wall, rate);
        if (!choice.valid)
        {
            slip_.retryFrom = main_.p.i + beat;
            return;
        }
        if (choice.correlation < kSpliceCorrelation)
        {
            // LOOP NOT REPEATING (6.6.4): at the near wall the head goes on to the wall (STARVED) and tries again a beat
            // on; at the far wall it resyncs.
            noteSplice(newest, choice, back, true, rate);
            slip_.notRepeating = true;
            slip_.retryFrom = main_.p.i + beat;
            if (!back)
                requestRelocation(Relocation::Refused);
            return;
        }
        startSplice(newest, choice, back, rate);
    }

    double CorridorEngine::correlationOf(double ab, double aa, double bb, std::int64_t length) const noexcept
    {
        const double quiet = kQuietMeanSquare * 2.0 * static_cast<double>(length);
        const bool quietA = aa < quiet;
        const bool quietB = bb < quiet;
        if (quietA && quietB)
            return 1.0; // silence onto silence
        if (quietA || quietB)
            return 0.0;
        return ab / std::sqrt(aa * bb);
    }

    double CorridorEngine::fractionalCorrelation(std::int64_t first, std::int64_t end, bool back, Fix jump,
                                                 double aa) const noexcept
    {
        // The audio one loop away read with the sinc reader at rate 1, at a jump between samples.
        double ab = 0.0;
        double bb = 0.0;
        for (std::int64_t i = first; i < end; ++i)
        {
            const Fix at = back ? sub(fromInt(i), jump) : add(fromInt(i), jump);
            const StereoFrame b = reader_.read(ring_->left(at.i), ring_->right(at.i), at.f, 1.0);
            ab += static_cast<double>(*ring_->left(i)) * b.left + static_cast<double>(*ring_->right(i)) * b.right;
            bb += static_cast<double>(b.left) * b.left + static_cast<double>(b.right) * b.right;
        }
        return correlationOf(ab, aa, bb, end - first);
    }

    CorridorEngine::SpliceChoice CorridorEngine::searchSplice(std::int64_t newest, bool back, bool wall,
                                                              double rate) const noexcept
    {
        // 6.6.4: the two segments, now and one loop away, are compared over the crossfade window; from the wall at
        // 1.00x, where the head's audio after the place is not recorded yet, over the span before it. The jump is moved
        // within +/-2 samples of round(Lambda) to the best normalised correlation, with the exact fractional Lambda and
        // the parabolic peak around the best whole lag as candidates too.
        SpliceChoice none;
        const Fix lambda = tracker_.lambda();
        const std::int64_t whole = nearestWhole(lambda);
        const std::int64_t n = spliceSpan(rate);
        const std::int64_t i0 = main_.p.i;
        const std::int64_t first = wall ? i0 - n : i0;
        const std::int64_t end = first + n;
        const std::int64_t sign = back ? -1 : 1;
        const std::int64_t lowest = std::max(recordedFrom(), newest - ring_->capacity() + 1);
        const std::int64_t bFirst = first + sign * whole - kSpliceSearch - kSpliceReach;
        const std::int64_t bLast = end - 1 + sign * whole + kSpliceSearch + kSpliceReach;
        if (whole <= 2 * (kSpliceSearch + 1) || first < lowest || end - 1 > newest || bFirst < lowest ||
            bLast > newest)
            return none;

        constexpr int lags = 2 * kSpliceSearch + 1;
        std::array<double, lags> ab{};
        std::array<double, lags> bb{};
        double aa = 0.0;
        for (std::int64_t i = first; i < end; ++i)
        {
            const double al = *ring_->left(i);
            const double ar = *ring_->right(i);
            aa += al * al + ar * ar;
            for (int k = 0; k < lags; ++k)
            {
                const std::int64_t j = i + sign * (whole - kSpliceSearch + k);
                const double bl = *ring_->left(j);
                const double br = *ring_->right(j);
                const auto slot = static_cast<std::size_t>(k);
                ab[slot] += al * bl + ar * br;
                bb[slot] += bl * bl + br * br;
            }
        }

        // The exact Lambda first: an exactly periodic loop keeps it. A whole lag, then the parabolic peak, replace it
        // only by measuring higher. The whole lags go nearest round(Lambda) first, so a tie (silence one loop apart,
        // where every lag matches) goes to the jump nearest the nominal one.
        SpliceChoice best;
        best.valid = true;
        best.jump = lambda;
        best.jumpSamples = toDouble(lambda);
        best.correlation = fractionalCorrelation(first, end, back, lambda, aa);
        std::array<double, lags> c{};
        for (int k = 0; k < lags; ++k)
        {
            const auto slot = static_cast<std::size_t>(k);
            c[slot] = correlationOf(ab[slot], aa, bb[slot], n);
        }
        int top = kSpliceSearch;
        for (int step = 0; step < lags; ++step)
        {
            const int k = kSpliceSearch + (step % 2 == 1 ? -1 : 1) * ((step + 1) / 2);
            const auto slot = static_cast<std::size_t>(k);
            if (c[slot] > c[static_cast<std::size_t>(top)])
                top = k;
            if (c[slot] > best.correlation + kBetter)
            {
                const std::int64_t j = whole - kSpliceSearch + k;
                best.jump = fromInt(j);
                best.jumpSamples = static_cast<double>(j);
                best.correlation = c[slot];
            }
        }
        if (top > 0 && top < lags - 1)
        {
            const double cm = c[static_cast<std::size_t>(top - 1)];
            const double c0 = c[static_cast<std::size_t>(top)];
            const double cp = c[static_cast<std::size_t>(top + 1)];
            const double curvature = cm - 2.0 * c0 + cp;
            if (curvature < 0.0)
            {
                const double delta = std::clamp(0.5 * (cm - cp) / curvature, -0.5, 0.5);
                if (std::abs(delta) > 1e-6)
                {
                    const double j = static_cast<double>(whole - kSpliceSearch + top) + delta;
                    const Fix jump = fromDouble(j);
                    const double cj = fractionalCorrelation(first, end, back, jump, aa);
                    if (cj > best.correlation + kBetter)
                    {
                        best.jump = jump;
                        best.jumpSamples = j;
                        best.correlation = cj;
                    }
                }
            }
        }
        return best;
    }

    void CorridorEngine::noteSplice(std::int64_t newest, const SpliceChoice& choice, bool back, bool refused,
                                    double rate) noexcept
    {
        if (refused)
            ++status_.refusals;
        else
            ++status_.splices;
        status_.lastSpliceAt = newest;
        status_.lastSpliceRefused = refused;
        status_.lastSpliceCorrelation = choice.correlation;
        status_.lastSpliceJump = back ? -choice.jumpSamples : choice.jumpSamples;
        status_.lastSpliceFrom = main_.p;
        status_.lastSpliceRate = rate;
    }

    void CorridorEngine::startSplice(std::int64_t newest, const SpliceChoice& choice, bool back, double rate) noexcept
    {
        // The old voice fades out where it was, at its rate; the new one starts a loop away and keeps that rate through
        // the fade, with the gains of 7.4 for the measured c.
        noteSplice(newest, choice, back, false, rate);
        old_ = main_;
        old_.step = lastStep_ < kZero ? kZero : lastStep_;
        oldActive_ = true;
        oldGain_ = gain_;
        // The head jumps a loop: an armed Return looks its grid line up again from where the head now is (6.7).
        if (returnArmed_ && returnByPpq_)
        {
            returnAt_ = -1;
            returnSearch_ = true;
        }
        main_.p = back ? sub(main_.p, choice.jump) : add(main_.p, choice.jump);
        main_.step = old_.step;
        sag_ = {};
        xfade_ = {};
        xfade_.active = true;
        xfade_.law = Law::Splice;
        xfade_.correlation = choice.correlation;
        xfade_.k = 0;
        xfade_.length = spliceFade_;
        slip_.planned = false;
        slip_.notRepeating = false;
        slip_.spliced = true;
        slip_.rising = false;
    }

    // ---- Per sample ----

    StereoFrame CorridorEngine::tapeSample(std::int64_t newest, double requested) noexcept
    {
        // Relocations and splices: end a finished crossfade, meet the far wall, start what waits.
        if (xfade_.active && xfade_.k >= xfade_.length)
        {
            const bool splice = xfade_.law == Law::Splice;
            xfade_ = {};
            oldActive_ = false;
            if (splice && requested > 1.0 && std::abs(toDouble(old_.step) - requested) > 1e-12)
            {
                // The new voice ran at the old one's rate through the fade (1.00x after a splice from the wall); now it
                // rises linearly to the requested rate over T, the sag's mirror.
                slip_.rising = true;
                slip_.riseFrom = toDouble(old_.step);
                slip_.riseK = 0;
            }
        }
        // A play-out (6.6.5) ends where the head has passed the last input sample with sound: the stop's fade and flush
        // start with this sample.
        if (playOut_ && fromInt(lastSound_) < main_.p)
            endPlayOut();
        Fix d = sub(fromInt(newest), main_.p);
        if (running() && d >= fromInt(corridor_) && pending_ != Relocation::RingFull &&
            !(xfade_.active && xfade_.ringFull))
        {
            // RING FULL (6.6.3): d reached C. A resync to rest behind the crossfade, once.
            ++status_.ringFulls;
            pending_ = Relocation::RingFull;
        }
        // An armed Return (6.7) starts where the head reaches the grid line as heard.
        if (returnArmed_ && running() && pending_ == Relocation::None)
        {
            if (returnAt_ < 0 && returnSearch_)
                resolveReturn();
            if (returnAt_ >= 0 && !(main_.p < fromInt(returnAt_)))
            {
                returnArmed_ = false;
                requestRelocation(Relocation::Return);
            }
        }
        if (!xfade_.active && pending_ != Relocation::None)
        {
            const Relocation kind = pending_;
            pending_ = Relocation::None;
            startRelocation(kind, newest);
            d = sub(fromInt(newest), main_.p);
        }
        // PRE-ROLL ends where the head reaches the new place's first sample: the first note.
        if (filling_ && !(main_.p < fromInt(fillUntil_)))
            filling_ = false;

        // Gestures (6.7): a closed move (stop, start, dip, catch-up) runs where nothing else moves the head; a press
        // waits for that. A start places the head (silently: it was stopped).
        GesturePlan::Step move;
        bool moving = false;
        if (running() && !xfade_.active && pending_ == Relocation::None && !filling_ && gestures_.busy())
        {
            GesturePlan::Bounds bounds;
            bounds.wall = fromInt(newest + 1 - kLatency);
            bounds.rest = fromInt(newest + 1 - restLag_);
            bounds.farWall = fromInt(newest + 1 - corridor_);
            moving = gestures_.advance(requested, main_.p, bounds, move);
            if (moving)
            {
                main_.p = move.at;
                d = sub(fromInt(newest), main_.p);
                slip_.planned = false;
                slip_.rising = false;
                sag_ = {};
            }
        }

        // Loop slip (6.6.4): place, check and make the next splice.
        const bool ready = playing_ && slipReady(newest);
        if (playing_ && !xfade_.active && pending_ == Relocation::None && !filling_ && !moving)
        {
            if (ready)
            {
                slipAt(newest, requested, d);
                d = sub(fromInt(newest), main_.p);
            }
            else
                slip_.planned = false;
        }

        // The main voice's step to the next sample, and the rate its kernel is read with.
        const Fix bank = sub(d, fromInt(kLatency));
        if (bank < kZero)
            ++status_.wallViolations; // never: the walls below keep d >= L_D
        Fix next;
        double rate = 1.0;
        CorridorState state = CorridorState::Locked;
        if (!running())
        {
            // STOPPED: the delayed input at 1.00x (6.6.3). A play-out (6.6.5) moves on below, as if playing.
            next = add(main_.p, kOne);
            state = CorridorState::Stopped;
        }
        else if (filling_)
        {
            // PRE-ROLL (6.6.2, 6.6.4): the head waits at 1.00x, reading silence, while the bank fills; it reaches the
            // first note whole, with the bank it was placed for.
            next = add(main_.p, kOne);
            state = CorridorState::PreRoll;
            sag_ = {};
            slip_.rising = false;
        }
        else if (xfade_.active && xfade_.law == Law::Splice)
        {
            // Through a splice the new voice keeps the old one's rate, so the two read the same music (6.6.4).
            next = add(main_.p, old_.step);
            rate = toDouble(old_.step);
            state = CorridorState::Loop;
        }
        else if (moving)
        {
            // GESTURE (6.7): the planner's step, its rate, and its gain below 5 % speed.
            next = move.next;
            rate = move.rate;
            state = CorridorState::Gesture;
        }
        else if (requested > 1.0)
        {
            bool sagged = false;
            if (slip_.rising && toDouble(bank) <= (requested - 1.0) * static_cast<double>(sagLength_))
                slip_.rising = false; // never after a splice, which leaves a loop banked
            if (slip_.rising)
            {
                ++slip_.riseK;
                const double t = static_cast<double>(slip_.riseK) / static_cast<double>(sagLength_);
                rate = t >= 1.0 ? requested : slip_.riseFrom + (requested - slip_.riseFrom) * t;
                if (t >= 1.0)
                    slip_.rising = false;
                next = add(main_.p, fromDouble(rate));
                sag_ = {};
            }
            else
            {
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
                        next = add(main_.p, kOne); // at the near wall: STARVED or PRIMING, copying samples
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
                    sagged = true;
                    const double now = sagBank(sag_.bank0, sag_.k, sagLength_);
                    const double after = sagBank(sag_.bank0, sag_.k + 1, sagLength_);
                    rate = 1.0 + now - after;
                    next = sub(fromInt(newest + 1 - kLatency), fromDouble(after));
                    if (++sag_.k >= sagLength_)
                        sag_ = {};
                }
            }
            if (bank > kZero)
                state = ready && !slip_.notRepeating && !sagged ? CorridorState::Loop : CorridorState::Bank;
            else if (slip_.notRepeating)
                state = CorridorState::Starved;
            else
                state = ready ? CorridorState::Loop : loopExpected() ? CorridorState::Priming : CorridorState::Starved;
        }
        else
        {
            sag_ = {};
            slip_.rising = false;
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
                state = ready ? CorridorState::Loop : CorridorState::Behind;
            else
                state = main_.p == fromInt(newest - restLag_) ? CorridorState::Locked : CorridorState::Holding;
        }
        if (xfade_.active && xfade_.ringFull)
            state = CorridorState::RingFull;
        else if (returnArmed_ && running() && state != CorridorState::Gesture && state != CorridorState::PreRoll)
            state = CorridorState::Returning; // "RETURN in 0.4 bar" (6.7)
        noteState(state, newest);

        // Read: the main voice (silent while a stop has it stopped), and the old one while the crossfade runs.
        const double gain = moving ? move.gain : 1.0;
        StereoFrame out{};
        if (gain != 0.0)
        {
            out = readVoice(main_, rate, newest);
            if (gain != 1.0)
            {
                out.left = static_cast<float>(gain * out.left);
                out.right = static_cast<float>(gain * out.right);
            }
        }
        gain_ = gain;
        if (xfade_.active)
        {
            // The old voice keeps its rate, never nearer than L_D.
            const Fix oldBank = sub(sub(fromInt(newest), old_.p), fromInt(kLatency));
            Fix maxStep = add(kOne, oldBank);
            if (maxStep < kZero)
                maxStep = kZero;
            const Fix oldStep = old_.step < maxStep ? old_.step : maxStep;
            // It keeps the gain it had when its crossfade began: a stopped head (6.7) fades out silent.
            StereoFrame fading{};
            if (oldGain_ != 0.0)
            {
                fading = readVoice(old_, toDouble(oldStep), newest);
                if (oldGain_ != 1.0)
                {
                    fading.left = static_cast<float>(oldGain_ * fading.left);
                    fading.right = static_cast<float>(oldGain_ * fading.right);
                }
            }
            Gains g;
            switch (xfade_.law)
            {
            case Law::Stop:
                g = stopGains(xfade_.k, xfade_.length);
                break;
            case Law::Splice:
                g = spliceGains(xfade_.k, xfade_.length, xfade_.correlation);
                break;
            case Law::Resync:
                // The fade's length is resyncOut_, or less where the old voice must be gone before a PRE-ROLL's new
                // place (startRelocation).
                g = resyncGains(xfade_.k, std::min(resyncIn_, xfade_.length), xfade_.length);
                break;
            }
            out.left = static_cast<float>(g.in * out.left + g.out * fading.left);
            out.right = static_cast<float>(g.in * out.right + g.out * fading.right);
            old_.p = add(old_.p, oldStep);
            ++xfade_.k;
        }

        lastStep_ = sub(next, main_.p);
        main_.p = next;

        // A move landed (6.7). A start that landed late, for want of bank, hands over to Return.
        if (moving && move.landed)
        {
            status_.lastLandingAt = newest;
            if (move.kind == GestureKind::Start)
            {
                status_.lastLate = move.late;
                if (move.late > 0.0)
                {
                    ++status_.lateStarts;
                    armReturn(returnQuant_, newest + 1);
                }
            }
        }
        return out;
    }

    // ---- Gestures: Return (6.7) ----

    void CorridorEngine::armReturn(ReturnQuant quant, std::int64_t newest) noexcept
    {
        ++status_.returns;
        if (!running() || !tapeActive() || ring_ == nullptr)
            return;
        // A head at rest with no move running is where Return would take it.
        if (main_.p == fromInt(newest - restLag_) && !gestures_.moving() && pending_ == Relocation::None)
            return;
        if (quant == ReturnQuant::Off)
        {
            dropReturn();
            requestRelocation(Relocation::Return);
            return;
        }
        returnGrid_ = quant == ReturnQuant::Beat ? 1.0 : beatsPerBar_;
        returnAt_ = -1;
        const TagTable::Tag heard = tags_.at(main_.p);
        if (heard.known && heard.hasPpq && heard.playing && std::isfinite(heard.ppq))
        {
            // The next grid line of the audio under the head; the tag table says where the head meets it.
            returnByPpq_ = true;
            returnBoundary_ = GesturePlan::nextGridLine(heard.ppq, returnGrid_);
            returnSearch_ = true;
        }
        else
        {
            // No PPQ (8.8): whole beats or bars of the tempo, counted from the transport start.
            returnByPpq_ = false;
            const double bpm = heard.known && heard.bpm > 0.0 && std::isfinite(heard.bpm) ? heard.bpm : bpm_;
            const double grid = returnGrid_ * 60.0 * fs_ / bpm;
            const double from = toDouble(sub(main_.p, fromInt(startW_)));
            const double lines = std::ceil(from / grid - 1e-9);
            returnAt_ = startW_ + static_cast<std::int64_t>(std::ceil(lines * grid - 1e-9));
            returnSearch_ = false;
        }
        returnArmed_ = true;
    }

    void CorridorEngine::resolveReturn() noexcept
    {
        returnSearch_ = false;
        if (returnByPpq_)
            returnAt_ = GesturePlan::findReturnPoint(tags_, main_.p.i, tags_.next(), returnBoundary_);
    }

    void CorridorEngine::dropReturn() noexcept
    {
        returnArmed_ = false;
        returnAt_ = -1;
        returnSearch_ = false;
    }

    StereoFrame CorridorEngine::readVoice(const Voice& voice, double rate, std::int64_t newest) noexcept
    {
        const Fix p = voice.p;
        const double halfWidth = reader_.halfWidth(rate);
        const auto reach = static_cast<std::int64_t>(std::ceil(halfWidth)) + 1;
        const std::int64_t oldest = newest - ring_->capacity() + 1;
        const std::int64_t floor = std::max({voice.floor, ringValidFrom_, oldest});
        const std::int64_t top = voice.ceiling == kNoCeiling ? newest : std::min(newest, voice.ceiling - 1);
        const std::int64_t i = p.i;
        const float* const l = ring_->left(i);
        const float* const r = ring_->right(i);
        if (i - reach >= floor && i + reach <= top)
            return reader_.read(l, r, p.f, rate);

        // Near an edge: the taps the kernel touches (ceil(f - W) .. floor(f + W) around i) from a copy, with
        // silence below the floor (wD - d0, 6.6.1), beyond the newest input, and from an outgoing voice's ceiling on.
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
            const bool inside = at >= floor && at <= top;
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
        s.lookahead = lookahead_;
        s.lookaheadCapped = lookaheadCapped_;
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
        s.playingOut = playOut_;
        s.lastSound = lastSound_;

        // Loop slip (6.6.4) for the window: the loop, PRIMING's remaining recording, and the next splice.
        s.loopStatus = tracker_.status();
        s.loopSource = tracker_.source();
        s.loopCause = tracker_.cause();
        s.loopCheck = tracker_.lastCheck();
        s.loopBeats = tracker_.lengthBeats();
        s.loopSamples = toDouble(tracker_.lambda());
        s.loopFitsRing = tracker_.fitsRing();
        s.loopTempoSteady = tracker_.tempoSteady(w_);
        s.slipReady = playing_ && slipReady(w_);
        s.notRepeating = slip_.notRepeating;
        s.primingLeft = 0;
        if (s.loopSamples > 0.0)
        {
            // The first splice, from the wall, checks the span before its place a loop away: until the head reaches the
            // earliest such place, PRIMING waits for recording.
            const std::int64_t earliest = recordedFrom() + nearestWhole(tracker_.lambda()) + kSpliceSearch +
                                          kSpliceReach + spliceSpan(1.0) + kLatency;
            s.primingLeft = std::max<std::int64_t>(0, earliest - w_);
        }
        s.nextSpliceIn = -1;
        if (s.slipReady && requested > 1.0)
        {
            const double until = slip_.planned ? toDouble(sub(fromInt(slip_.at), main_.p)) / requested
                                                : (s.bank - nearLatest(requested)) / (requested - 1.0);
            s.nextSpliceIn = std::llround(std::max(0.0, until));
        }
        else if (s.slipReady && requested < 1.0 && requested > 0.0)
        {
            const double until = slip_.planned ? toDouble(sub(fromInt(slip_.at), main_.p)) / requested
                                                : (farOpening(requested) - toDouble(d)) / (1.0 - requested);
            s.nextSpliceIn = std::llround(std::max(0.0, until));
        }
        s.heard = ring_ != nullptr ? tags_.at(main_.p) : TagTable::Tag{};

        // PRE-ROLL: output samples until the first note; the head steps one sample at a time from a whole position.
        const bool tape = ring_ != nullptr && tapeActive() && playing_;
        s.preRollLeft = tape && filling_ ? std::max<std::int64_t>(0, fillUntil_ - main_.p.i) : 0;

        // The fader's reach (6.6.3, 8.8 [rev-pu PU16]): above 1.00x needs a bank (a PRE-ROLL's counts, it is there
        // from the first note) or loop slip; below it needs room before the far wall, unless slip is ready.
        s.reachUnlimited = s.slipReady;
        s.reachMaxRate = (s.slipReady || s.bank > 0.0) ? kMaxRatio : 1.0;
        s.bankLeft = -1;
        s.ringFullIn = -1;
        if (tape && !s.slipReady && requested > 1.0)
        {
            // In PRE-ROLL the head waits at a constant lag, so the bank it will spend from the first note is the bank now.
            s.bankLeft = std::llround(static_cast<double>(s.preRollLeft) + wallIn(s.bank, requested));
        }
        else if (tape && !s.slipReady && requested < 1.0 && requested > 0.0)
        {
            const double room = static_cast<double>(corridor_) - toDouble(d);
            s.ringFullIn = std::llround(std::max(0.0, room) / (1.0 - requested));
        }

        // Gestures (6.7): the move, the bend, and Return's wait ("RETURN in 0.4 bar").
        s.gesture = gestures_.kind();
        s.gestureFactor = gestures_.moving() ? gestures_.factor() : 1.0;
        s.gestureLeft = gestures_.moving() ? gestures_.remaining() : -1;
        s.bendFactor = gestures_.bendFactor();
        s.gestureStops = gestures_.stops();
        s.gestureStarts = gestures_.starts();
        s.dips = gestures_.dips();
        s.returnPending = returnArmed_;
        s.returnBeatsLeft = 0.0;
        s.returnIn = -1;
        if (returnArmed_ && ring_ != nullptr)
        {
            const double beat = 60.0 * fs_ / bpm_;
            if (returnByPpq_)
            {
                const TagTable::Tag heard = tags_.at(main_.p);
                if (heard.known && heard.hasPpq)
                    s.returnBeatsLeft = std::max(0.0, returnBoundary_ - heard.ppq);
            }
            else
                s.returnBeatsLeft = std::max(0.0, toDouble(sub(fromInt(returnAt_), main_.p))) / beat;
            // Output samples at the head's rate now: exact once the tag table holds the line, else from the beats left.
            const double ahead = returnAt_ >= 0 ? std::max(0.0, toDouble(sub(fromInt(returnAt_), main_.p)))
                                                : s.returnBeatsLeft * beat;
            const double rate = std::max(s.playedRate, 1e-3);
            s.returnIn = std::llround(ahead / rate);
        }
    }
}
