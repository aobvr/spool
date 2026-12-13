#include "spool_core/LoopTracker.h"

#include "spool_core/SincTable.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>

namespace spool
{
    namespace
    {
        double saneRate(double fs) noexcept
        {
            return fs > 0.0 && std::isfinite(fs) ? fs : 48000.0;
        }

        // The first whole sample at or after x samples, with a millionth of a sample of slack for rounding.
        std::int64_t ceilSamples(double x) noexcept
        {
            const double c = std::ceil(x - 1e-6);
            return c < 0.0 ? 0 : static_cast<std::int64_t>(std::min(c, 9.0e15));
        }

        // Lambda rounded to the nearest whole sample, and rounded up.
        std::int64_t nearest(Fix lambda) noexcept
        {
            return lambda.i + (lambda.f >= (std::uint64_t{1} << 63) ? 1 : 0);
        }

        std::int64_t ceiling(Fix lambda) noexcept
        {
            return lambda.i + (lambda.f != 0 ? 1 : 0);
        }
    }

    const char* toString(LoopSource source) noexcept
    {
        switch (source)
        {
        case LoopSource::None:
            return "none";
        case LoopSource::HostPoints:
            return "loop points";
        case LoopSource::ObservedWrap:
            return "wrap";
        case LoopSource::Typed:
            return "typed";
        }
        return "?";
    }

    const char* toString(LoopStatus status) noexcept
    {
        switch (status)
        {
        case LoopStatus::None:
            return "none";
        case LoopStatus::Seeded:
            return "loop not yet known";
        case LoopStatus::Provisional:
            return "provisional";
        case LoopStatus::Confirmed:
            return "confirmed";
        case LoopStatus::NotRepeating:
            return "LOOP NOT REPEATING";
        }
        return "?";
    }

    const char* toString(LoopCause cause) noexcept
    {
        switch (cause)
        {
        case LoopCause::None:
            return "";
        case LoopCause::Seek:
            return "seek";
        case LoopCause::SpanChanged:
            return "loop length changed";
        case LoopCause::HostLoopChanged:
            return "pattern changed";
        case LoopCause::NoMatch:
            return "loop not repeating";
        case LoopCause::NoWrap:
            return "loop ended";
        case LoopCause::Reprime:
            return "re-primed";
        }
        return "?";
    }

    LoopTracker::LoopTracker() : reader_(SincTable::live()) {}

    void LoopTracker::prepare(double sampleRate, std::int64_t corridorFrames) noexcept
    {
        fs_ = saneRate(sampleRate);
        window_ = std::max<std::int64_t>(1, std::llround(kWindowMs / 1000.0 * fs_));
        corridor_ = std::max<std::int64_t>(0, corridorFrames);
        haveTempo_ = false;
        bpm_ = 120.0;
        restart(0);
    }

    void LoopTracker::setCorridor(std::int64_t corridorFrames) noexcept
    {
        corridor_ = std::max<std::int64_t>(0, corridorFrames);
        if (!fitsRing())
            check_ = {};
    }

    void LoopTracker::setSetting(Setting setting, double typedBars, double beatsPerBar) noexcept
    {
        const double beats = typedBars > 0.0 && std::isfinite(typedBars) && beatsPerBar > 0.0 &&
                                     std::isfinite(beatsPerBar)
                                 ? snap(typedBars * beatsPerBar)
                                 : typedBeats_;
        if (setting == setting_ && beats == typedBeats_)
            return;
        setting_ = setting;
        typedBeats_ = beats;
        // Whatever loop there was belongs to the old setting. A jump held for the next block stays: a seek is a seek
        // whatever the setting.
        check_ = {};
        wraps_ = 0;
        decidedAt_ = -1;
        correlation_ = 0.0;
        if (setting_ == Setting::Typed)
        {
            source_ = LoopSource::Typed;
            setLength(typedBeats_);
            status_ = LoopStatus::Provisional;
            if (playing_)
                schedule(audioStart_);
        }
        else
        {
            source_ = LoopSource::None;
            setLength(0.0);
            status_ = LoopStatus::None;
            if (setting_ == Setting::Auto && playing_ && haveHostLoop_)
            {
                source_ = LoopSource::HostPoints;
                setLength(snap(hostLoopEnd_ - hostLoopStart_));
                startPpq_ = hostLoopStart_;
                endPpq_ = hostLoopEnd_;
                status_ = LoopStatus::Seeded;
            }
        }
    }

    void LoopTracker::setHostTicksPerBeat(double ticksPerBeat) noexcept
    {
        if (ticksPerBeat > 0.0 && std::isfinite(ticksPerBeat))
            ticksPerBeat_ = ticksPerBeat;
    }

    void LoopTracker::restart(std::int64_t w) noexcept
    {
        playing_ = false;
        status_ = setting_ == Setting::Typed ? LoopStatus::Provisional : LoopStatus::None;
        source_ = setting_ == Setting::Typed ? LoopSource::Typed : LoopSource::None;
        cause_ = LoopCause::None;
        setLength(setting_ == Setting::Typed ? typedBeats_ : 0.0);
        startPpq_ = 0.0;
        endPpq_ = 0.0;
        playStart_ = w;
        audioStart_ = w;
        lastAudioWrap_ = -1;
        wraps_ = 0;
        lastBlockStart_ = w;
        lastBlockFrames_ = 0;
        tempoEverChanged_ = false;
        tempoChangedAt_ = w;
        haveHostLoop_ = false;
        check_ = {};
        pending_ = {};
        decidedAt_ = -1;
        correlation_ = 0.0;
    }

    void LoopTracker::reprime(std::int64_t w) noexcept
    {
        // Re-prime: the engine flushes; the loop and the memory go, and detection starts over from w.
        memory_ = {};
        check_ = {};
        pending_ = {};
        wraps_ = 0;
        lastAudioWrap_ = -1;
        decidedAt_ = -1;
        correlation_ = 0.0;
        playStart_ = w;
        audioStart_ = w;
        cause_ = LoopCause::Reprime;
        if (setting_ == Setting::Typed)
        {
            status_ = LoopStatus::Provisional;
            if (playing_)
                schedule(audioStart_);
            return;
        }
        status_ = LoopStatus::None;
        source_ = LoopSource::None;
        setLength(0.0);
        if (setting_ == Setting::Auto && playing_ && haveHostLoop_)
        {
            source_ = LoopSource::HostPoints;
            setLength(snap(hostLoopEnd_ - hostLoopStart_));
            startPpq_ = hostLoopStart_;
            endPpq_ = hostLoopEnd_;
            status_ = LoopStatus::Seeded;
        }
    }

    double LoopTracker::beatsPerSample() const noexcept
    {
        return bpm_ / (60.0 * fs_);
    }

    double LoopTracker::seekThresholdBeats() const noexcept
    {
        // 6.6.5: the larger of 10 ms and 2.5 host ticks.
        return std::max(kSeekMinMs / 1000.0 * bpm_ / 60.0, kSeekTicks / ticksPerBeat_);
    }

    bool LoopTracker::hostLoopValid(const HostPosition& host) const noexcept
    {
        return host.hasLoop && std::isfinite(host.loopStartPpq) && std::isfinite(host.loopEndPpq) &&
               host.loopEndPpq > host.loopStartPpq;
    }

    LoopStatus LoopTracker::idleStatus() const noexcept
    {
        return haveHostLoop_ && setting_ == Setting::Auto ? LoopStatus::Seeded : LoopStatus::None;
    }

    void LoopTracker::noteTempo(std::int64_t w, double bpm) noexcept
    {
        if (haveTempo_ && std::abs(bpm - bpm_) <= kTempoChangeBpm)
            return;
        if (haveTempo_)
        {
            tempoEverChanged_ = true;
            tempoChangedAt_ = w;
        }
        haveTempo_ = true;
        bpm_ = bpm;
        setLength(lengthBeats_); // Lambda follows the tempo
    }

    void LoopTracker::setLength(double beats) noexcept
    {
        lengthBeats_ = beats > 0.0 && std::isfinite(beats) ? beats : 0.0;
        lambda_ = lengthBeats_ > 0.0 ? samplesFor(lengthBeats_, fs_, bpm_) : Fix{};
    }

    void LoopTracker::newPlay(std::int64_t at, const HostPosition& host) noexcept
    {
        // A start behind a latent plugin comes with a negative PPQ for 214 to 429 samples: the song's audio arrives
        // where the PPQ reaches 0 (M20).
        playStart_ = at;
        audioStart_ = at;
        if (host.hasPpq && std::isfinite(host.ppq) && host.ppq < 0.0)
            audioStart_ = at + ceilSamples(-host.ppq / beatsPerSample());
        lastAudioWrap_ = -1;
        wraps_ = 0;
    }

    void LoopTracker::seed(const HostPosition& host) noexcept
    {
        // Source 1: the host's loop points give a length, and nothing more until a wrap matches them (M4).
        if (setting_ == Setting::Auto && hostLoopValid(host))
        {
            source_ = LoopSource::HostPoints;
            setLength(snap(host.loopEndPpq - host.loopStartPpq));
            startPpq_ = host.loopStartPpq;
            endPpq_ = host.loopEndPpq;
            status_ = LoopStatus::Seeded;
            return;
        }
        source_ = LoopSource::None;
        setLength(0.0);
        status_ = LoopStatus::None;
    }

    void LoopTracker::observe(const TagTable::Change& change, const HostPosition& host, int frames) noexcept
    {
        const std::int64_t w0 = change.at;
        if (host.hasTempo && host.bpm > 0.0 && std::isfinite(host.bpm))
            noteTempo(w0, host.bpm);

        const bool stop = change.kind == TagTable::Change::Kind::Stop || (!host.playing && playing_);
        const bool start = change.kind == TagTable::Change::Kind::Start || (host.playing && !playing_);

        // 6.6.5: a jump held from the last block is a seek only if the mismatch persists into this one. Back on the
        // old trajectory, it was a one-block glitch, and this block's jump is its return.
        bool glitchReturn = false;
        if (pending_.active)
        {
            const PendingSeek held = pending_;
            pending_ = {};
            if (host.playing) // a stop makes it moot
            {
                if (resumesOld(held, w0, host))
                    glitchReturn = true;
                else
                    onSeek(held.change, host); // dated at the jump
            }
        }

        if (setting_ == Setting::Off)
        {
            if (start)
                newPlay(w0, host);
            playing_ = host.playing;
            status_ = LoopStatus::None;
        }
        else if (stop)
        {
            onStop();
        }
        else if (start)
        {
            onStart(change, host);
        }
        else if (host.playing)
        {
            const double jump = std::abs(change.expectedPpq - change.reportedPpq);
            const bool loopChanged =
                hostLoopValid(host) != haveHostLoop_ ||
                (haveHostLoop_ && (std::abs(host.loopStartPpq - hostLoopStart_) > 1e-9 ||
                                   std::abs(host.loopEndPpq - hostLoopEnd_) > 1e-9));
            if (change.kind == TagTable::Change::Kind::Jump && jump > seekThresholdBeats() && !glitchReturn)
            {
                onJump(change, host);
            }
            else if (loopChanged && setting_ == Setting::Auto)
            {
                // FL's pattern switch: the loop points change and the position stays (M4).
                if (looping() && source_ == LoopSource::HostPoints)
                    drop(LoopCause::HostLoopChanged);
                if (!looping())
                    seed(host);
            }
            // The position ran past the loop's end without the wrap it should have made. Not while a jump is held:
            // its position may be a glitch, and a seek past the end is dropped as a seek.
            if (!pending_.active && looping() && source_ != LoopSource::Typed && host.hasPpq &&
                std::isfinite(host.ppq) && host.ppq > endPpq_ + seekThresholdBeats())
            {
                drop(LoopCause::NoWrap);
                seed(host);
            }
        }

        if (host.playing)
        {
            haveHostLoop_ = hostLoopValid(host);
            hostLoopStart_ = haveHostLoop_ ? host.loopStartPpq : 0.0;
            hostLoopEnd_ = haveHostLoop_ ? host.loopEndPpq : 0.0;
        }
        lastBlockStart_ = w0;
        lastBlockFrames_ = frames;
    }

    void LoopTracker::pend(const TagTable::Change& change) noexcept
    {
        // 6.6.5: a jump that is not a wrap is a seek only if the mismatch persists into the next block. Until then the
        // loop stands, and the comparison takes no audio from the new place (feed stops at audioAt).
        pending_.active = true;
        pending_.change = change;
        pending_.beatsPerSample = beatsPerSample();
        pending_.audioAt = seekAudioAt(change.at);
    }

    bool LoopTracker::resumesOld(const PendingSeek& held, std::int64_t w, const HostPosition& host) const noexcept
    {
        // Within the seek threshold of the trajectory the jump left: the mismatch did not persist.
        if (!host.hasPpq || !std::isfinite(host.ppq))
            return false;
        const double old = held.change.expectedPpq + static_cast<double>(w - held.change.at) * held.beatsPerSample;
        return std::abs(host.ppq - old) <= seekThresholdBeats();
    }

    std::int64_t LoopTracker::seekAudioAt(std::int64_t at) const noexcept
    {
        // Behind a latent plugin the audio of the new place arrives L after the PPQ's jump (M20), when L is known.
        return at + (upstreamLatency_ > 0.0 ? ceilSamples(upstreamLatency_) : 0);
    }

    void LoopTracker::onStart(const TagTable::Change& change, const HostPosition& host) noexcept
    {
        playing_ = true;
        cause_ = LoopCause::None;
        check_ = {};
        pending_ = {};
        decidedAt_ = -1;
        correlation_ = 0.0;
        newPlay(change.at, host);
        haveHostLoop_ = hostLoopValid(host);
        hostLoopStart_ = haveHostLoop_ ? host.loopStartPpq : 0.0;
        hostLoopEnd_ = haveHostLoop_ ? host.loopEndPpq : 0.0;
        if (setting_ == Setting::Typed)
        {
            // A typed length pre-rolls every start (6.6.4); the audio checks it once a loop has been recorded.
            source_ = LoopSource::Typed;
            setLength(typedBeats_);
            startPpq_ = host.hasPpq && std::isfinite(host.ppq) ? host.ppq : 0.0;
            endPpq_ = startPpq_ + typedBeats_;
            status_ = LoopStatus::Provisional;
            schedule(audioStart_);
            return;
        }
        seed(host);
    }

    void LoopTracker::onStop() noexcept
    {
        // The stop flushes the ring (6.6.5): nothing recorded so far can be spliced. The memory stays.
        playing_ = false;
        check_ = {};
        pending_ = {};
        cause_ = LoopCause::None;
        wraps_ = 0;
        if (setting_ == Setting::Typed)
        {
            status_ = LoopStatus::Provisional;
            return;
        }
        status_ = LoopStatus::None;
        source_ = LoopSource::None;
        setLength(0.0);
    }

    void LoopTracker::onJump(const TagTable::Change& change, const HostPosition& host) noexcept
    {
        // A wrap counts at once; anything else is a seek once it persists into the next block (pend, 6.6.5).
        const double span = change.expectedPpq - change.reportedPpq;
        if (setting_ == Setting::Typed)
        {
            if (span > 0.0 && std::abs(span - typedBeats_) <= std::max(kSnapBeats, seekThresholdBeats()))
                onWrap(change, typedBeats_, LoopSource::Typed, change.reportedPpq, change.expectedPpq);
            else
                pend(change);
            return;
        }
        if (span <= 0.0)
        {
            pend(change); // forward: a seek
            return;
        }
        if (hostLoopValid(host))
        {
            // Source 1 confirmed by a wrap: the jump is the loop points' own wrap (also seen L early, or inside the
            // last block). Any other backward jump is the user's seek.
            if (change.hostLoopWrap)
                onWrap(change, snap(host.loopEndPpq - host.loopStartPpq), LoopSource::HostPoints, host.loopStartPpq,
                       host.loopEndPpq);
            else
                pend(change);
            return;
        }
        // Source 2: with no loop points a backward jump is a provisional loop of its own span. Seen L early, its
        // positions are the audio's once moved by L (M20).
        const double shift = change.earlyWrap ? change.latencySamples * beatsPerSample() : 0.0;
        double start = change.reportedPpq + shift;
        // A wrap inside the last block lands past the loop's start; a 16th-note start within that block is it.
        const double startOnGrid = std::floor(start / kSixteenth + 1e-9) * kSixteenth;
        if (start - startOnGrid <= static_cast<double>(change.at - lastBlockStart_) * beatsPerSample() + 1e-9)
            start = startOnGrid;
        const double beats = snap(span);
        onWrap(change, beats, LoopSource::ObservedWrap, start, change.expectedPpq + shift);
    }

    void LoopTracker::onWrap(const TagTable::Change& change, double beats, LoopSource source, double startPpq,
                             double endPpq) noexcept
    {
        if (change.earlyWrap)
            upstreamLatency_ = std::round(change.latencySamples); // whole samples; the rest is FL's pass offset
        if (looping() && source_ == source && std::abs(beats - lengthBeats_) <= kSnapBeats)
        {
            // The next pass of the same loop.
            ++wraps_;
            lastAudioWrap_ = change.audioAt;
            endPpq_ = std::max(endPpq_, endPpq);
            if (status_ == LoopStatus::Provisional && !check_.active)
                schedule(change.audioAt);
            return;
        }
        if (looping())
            drop(LoopCause::SpanChanged); // the next wrap shows another span (6.6.4)
        source_ = source;
        setLength(beats);
        startPpq_ = startPpq;
        endPpq_ = endPpq;
        status_ = LoopStatus::Provisional;
        wraps_ = 1;
        lastAudioWrap_ = change.audioAt;
        decidedAt_ = -1;
        correlation_ = 0.0;
        schedule(change.audioAt);
    }

    void LoopTracker::onSeek(const TagTable::Change& change, const HostPosition& host) noexcept
    {
        // A seek that persisted, dated at its jump: change is the jump's block, host the block that confirmed it.
        if (looping())
            drop(LoopCause::Seek);
        check_ = {};
        playStart_ = change.at;
        audioStart_ = seekAudioAt(change.at);
        lastAudioWrap_ = -1;
        wraps_ = 0;
        if (setting_ == Setting::Typed)
        {
            status_ = LoopStatus::Provisional;
            schedule(audioStart_);
            return;
        }
        seed(host);
    }

    void LoopTracker::drop(LoopCause cause) noexcept
    {
        // Loop mode drops, the reader resyncs (the engine's part) and detection starts again (6.6.4).
        cause_ = cause;
        check_ = {};
        wraps_ = 0;
        status_ = idleStatus();
        if (status_ == LoopStatus::Seeded)
        {
            source_ = LoopSource::HostPoints;
            setLength(snap(hostLoopEnd_ - hostLoopStart_));
            startPpq_ = hostLoopStart_;
            endPpq_ = hostLoopEnd_;
        }
        else
        {
            source_ = LoopSource::None;
            setLength(0.0);
        }
    }

    bool LoopTracker::fitsRing() const noexcept
    {
        if (lambda_ == Fix{})
            return false;
        return toDouble(lambda_) + kRingSpareSeconds * fs_ <= static_cast<double>(corridor_);
    }

    bool LoopTracker::tempoSteady(std::int64_t w) const noexcept
    {
        return !tempoEverChanged_ || w - tempoChangedAt_ >= ceiling(lambda_);
    }

    void LoopTracker::schedule(std::int64_t audioWrap) noexcept
    {
        // The window starts after the audio's own wrap (never the wrap block, M20), and once the audio one loop back
        // lies inside this play: after a start inside the loop the first pass is partial, and behind a latent plugin
        // the song's audio arrives up to two ticks after the PPQ reaches it. The 50 ms margin covers both, the
        // +/-2-sample search and the sinc reader's reach.
        check_ = {};
        if (!fitsRing())
            return;
        const std::int64_t wholeLag = nearest(lambda_);
        const std::int64_t afterWrap = audioWrap + kSearch + 1;
        const std::int64_t afterStart = audioStart_ + ceiling(lambda_) + kSearch + 1 + window_ + 64;
        check_.active = true;
        check_.from = std::max(afterWrap, afterStart);
        check_.wholeLag = wholeLag;
        check_.exactUsable = true;
    }

    void LoopTracker::feed(std::int64_t w0, int frames, const float* left, const float* right,
                           const SourceRing& ring) noexcept
    {
        if (frames <= 0)
            return;
        const std::int64_t end = w0 + frames;
        // A sample by absolute index: the ring holds the past (and this block once pushed), the input this block.
        const auto sample = [&](std::int64_t i, float& l, float& r)
        {
            if (i >= ring.oldestIndex() && i < ring.nextIndex())
            {
                l = *ring.left(i);
                r = *ring.right(i);
                return true;
            }
            if (i >= w0 && i < end)
            {
                l = left[i - w0];
                r = right[i - w0];
                return true;
            }
            return false;
        };
        const std::int64_t exactReach = static_cast<std::int64_t>(std::ceil(reader_.halfWidth(1.0))) + 1;
        // While a jump waits to show whether it is a seek, the window takes no audio from the new place (6.6.5). After
        // a glitch the next block catches up from the ring, so the decision still falls on the window's last sample.
        const std::int64_t limit = pending_.active ? std::min(end, pending_.audioAt) : end;

        while (check_.active)
        {
            const std::int64_t windowEnd = check_.from + window_;
            std::int64_t n = check_.from + check_.done;
            if (n >= limit)
                return; // the window has not started, or waits for the next block
            for (; n < limit && n < windowEnd; ++n)
            {
                float al = 0.0f;
                float ar = 0.0f;
                if (!sample(n, al, ar))
                {
                    check_ = {}; // the window's audio is gone: no decision this time
                    return;
                }
                const double a0 = al;
                const double a1 = ar;
                check_.aa += a0 * a0 + a1 * a1;
                for (int k = 0; k <= 2 * kSearch; ++k)
                {
                    float bl = 0.0f;
                    float br = 0.0f;
                    if (!sample(n - (check_.wholeLag - kSearch + k), bl, br))
                    {
                        check_ = {};
                        return;
                    }
                    const auto slot = static_cast<std::size_t>(k);
                    check_.ab[slot] += a0 * bl + a1 * br;
                    check_.bb[slot] += static_cast<double>(bl) * bl + static_cast<double>(br) * br;
                }
                if (check_.exactUsable)
                {
                    // Exactly one loop back, between samples: the live sinc reader at rate 1 (6.6.4).
                    const Fix back = sub(fromInt(n), lambda_);
                    if (back.i - exactReach >= ring.oldestIndex() && back.i + exactReach < ring.nextIndex())
                    {
                        const StereoFrame b = reader_.read(ring.left(back.i), ring.right(back.i), back.f, 1.0);
                        constexpr auto slot = static_cast<std::size_t>(kLags - 1);
                        check_.ab[slot] += a0 * b.left + a1 * b.right;
                        check_.bb[slot] += static_cast<double>(b.left) * b.left + static_cast<double>(b.right) * b.right;
                    }
                    else
                    {
                        check_.exactUsable = false;
                    }
                }
                ++check_.done;
            }
            if (n < windowEnd)
                return; // more of the window comes with the next block
            wideBest_ = -2.0;
            wideOffset_ = 0;
            if (diagnostics_)
            {
                // Development only: where, within +/- kWideSearch samples, the pass before matches this window best.
                constexpr std::int64_t step = 8;
                double aa = 0.0;
                bool whole = true;
                for (std::int64_t i = check_.from; i < windowEnd && whole; i += step)
                {
                    float al = 0.0f;
                    float ar = 0.0f;
                    whole = sample(i, al, ar);
                    aa += static_cast<double>(al) * al + static_cast<double>(ar) * ar;
                }
                const std::int64_t oldest = check_.from - (check_.wholeLag + kWideSearch);
                if (whole && aa > 0.0 && oldest >= ring.oldestIndex())
                {
                    for (std::int64_t d = -kWideSearch; d <= kWideSearch; ++d)
                    {
                        double ab = 0.0;
                        double bb = 0.0;
                        for (std::int64_t i = check_.from; i < windowEnd; i += step)
                        {
                            float al = 0.0f;
                            float ar = 0.0f;
                            sample(i, al, ar);
                            const std::int64_t back = i - (check_.wholeLag + d);
                            const double bl = *ring.left(back);
                            const double br = *ring.right(back);
                            ab += al * bl + ar * br;
                            bb += bl * bl + br * br;
                        }
                        if (bb <= 0.0)
                            continue;
                        const double c = ab / std::sqrt(aa * bb);
                        if (c > wideBest_)
                        {
                            wideBest_ = c;
                            wideOffset_ = static_cast<std::int32_t>(d);
                        }
                    }
                }
            }
            decide(windowEnd);
        }
    }

    void LoopTracker::decide(std::int64_t at) noexcept
    {
        const double quiet = kQuietMeanSquare * 2.0 * static_cast<double>(window_);
        const bool quietNow = check_.aa < quiet;
        bool conclusive = false;
        double best = -1.0;
        std::array<double, kLags> each;
        each.fill(-2.0);
        for (int k = 0; k < kLags; ++k)
        {
            if (k == kLags - 1 && !check_.exactUsable)
                continue;
            const auto slot = static_cast<std::size_t>(k);
            const bool quietBack = check_.bb[slot] < quiet;
            if (quietNow && quietBack)
                continue;
            conclusive = true;
            const double c =
                quietNow || quietBack ? 0.0 : check_.ab[slot] / std::sqrt(check_.aa * check_.bb[slot]);
            each[slot] = c;
            best = std::max(best, c);
        }
        if (!conclusive)
        {
            // Silence one loop apart proves nothing: try the next window.
            const std::int64_t wholeLag = check_.wholeLag;
            check_ = {};
            check_.active = true;
            check_.from = at;
            check_.wholeLag = wholeLag;
            check_.exactUsable = true;
            return;
        }
        lastCheck_.count += 1;
        lastCheck_.at = at;
        lastCheck_.from = check_.from;
        lastCheck_.wholeLag = check_.wholeLag;
        lastCheck_.lambda = toDouble(lambda_);
        lastCheck_.c = each;
        lastCheck_.best = best;
        lastCheck_.exactUsable = check_.exactUsable;
        lastCheck_.confirmed = best >= kConfirmCorrelation;
        lastCheck_.wraps = wraps_;
        lastCheck_.wideOffset = wideOffset_;
        lastCheck_.wideBest = wideBest_;
        check_ = {};
        decidedAt_ = at;
        correlation_ = best;
        if (best >= kConfirmCorrelation)
        {
            status_ = LoopStatus::Confirmed;
            cause_ = LoopCause::None;
            memory_.valid = true;
            memory_.startPpq = startPpq_;
            memory_.lengthBeats = lengthBeats_;
            memory_.source = source_;
            memory_.hostLoop = haveHostLoop_;
            memory_.hostLoopStartPpq = hostLoopStart_;
            memory_.hostLoopEndPpq = hostLoopEnd_;
            return;
        }
        if (source_ == LoopSource::Typed)
        {
            status_ = LoopStatus::NotRepeating; // LOOP NOT REPEATING (6.6.4)
            cause_ = LoopCause::NoMatch;
            return;
        }
        drop(LoopCause::NoMatch);
    }

    bool LoopTracker::startsAtMemory(const HostPosition& host) const noexcept
    {
        if (!memory_.valid || !host.hasPpq || !std::isfinite(host.ppq))
            return false;
        const double tick = 1.0 / ticksPerBeat_;
        const double offset = host.ppq - memory_.startPpq;
        if (offset > tick + 1e-9 || offset < -2.5 * tick - 1e-9)
            return false;
        const bool loop = hostLoopValid(host);
        if (loop != memory_.hostLoop)
            return false;
        return !loop || (std::abs(host.loopStartPpq - memory_.hostLoopStartPpq) <= 1e-9 &&
                         std::abs(host.loopEndPpq - memory_.hostLoopEndPpq) <= 1e-9);
    }

    Fix LoopTracker::samplesFor(double beats, double sampleRate, double bpm) noexcept
    {
        if (!(beats > 0.0) || !(sampleRate > 0.0) || !(bpm > 0.0) || !std::isfinite(beats) ||
            !std::isfinite(sampleRate) || !std::isfinite(bpm))
            return {};
        // beats * 60 * fs is exact for 16th notes at the usual rates. The quotient's whole part comes from a division
        // checked by its remainder (one fused rounding), the fraction from that remainder, so the result is good to
        // a few units of 2^-53 of a sample rather than to the quotient's own rounding.
        const double num = beats * 60.0 * sampleRate;
        double whole = std::floor(num / bpm);
        double rest = std::fma(-whole, bpm, num);
        if (rest < 0.0)
        {
            whole -= 1.0;
            rest += bpm;
        }
        else if (rest >= bpm)
        {
            whole += 1.0;
            rest -= bpm;
        }
        if (whole >= 9.0e15)
            return {};
        Fix out = fromInt(static_cast<std::int64_t>(whole));
        const double fraction = rest / bpm;
        if (fraction >= 1.0)
            return fromInt(out.i + 1);
        out.f = fromDouble(fraction).f;
        return out;
    }

    double LoopTracker::snap(double beats) noexcept
    {
        if (!std::isfinite(beats) || beats <= 0.0)
            return beats;
        const double sixteenths = std::round(beats / kSixteenth) * kSixteenth;
        return std::abs(beats - sixteenths) <= kSnapBeats ? sixteenths : beats;
    }
}
