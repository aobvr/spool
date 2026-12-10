#include "fakehost/Transport.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <stdexcept>
#include <string>

namespace spool::fakehost
{
    using Steinberg::Vst::ProcessContext;

    namespace
    {
        // The timeline is resolved at least this far ahead, and twice as far each time a query passes it.
        constexpr std::int64_t kMinimumHorizon = std::int64_t{1} << 20;

        void requireTempo(double bpm, const char* what)
        {
            if (!(std::isfinite(bpm) && bpm > 0.0))
                throw std::invalid_argument(std::string("Transport::") + what + ": the tempo must be a positive number of BPM");
        }

        void requireSample(std::int64_t at, const char* what)
        {
            if (at < 0)
                throw std::invalid_argument(std::string("Transport::") + what + ": the sample must not be negative");
        }

        void requireFinite(double value, const char* what)
        {
            if (!std::isfinite(value))
                throw std::invalid_argument(std::string("Transport::") + what + ": the position must be finite");
        }
    }

    Transport::Transport(double sampleRate) : sampleRate_(sampleRate)
    {
        if (!(std::isfinite(sampleRate) && sampleRate > 0.0))
            throw std::invalid_argument("Transport: the sample rate must be positive");
    }

    Transport::Transport(const Transport& other) : sampleRate_(other.sampleRate_), script_(other.script_)
    {
    }

    Transport& Transport::operator=(const Transport& other)
    {
        if (this != &other)
        {
            sampleRate_ = other.sampleRate_;
            script_ = other.script_;
            invalidate();
        }
        return *this;
    }

    // --- The script ------------------------------------------------------------------------------

    Transport& Transport::tempo(double bpm)
    {
        requireTempo(bpm, "tempo");
        script_.initialBpm = bpm;
        invalidate();
        return *this;
    }

    Transport& Transport::tempoStep(std::int64_t at, double bpm)
    {
        requireSample(at, "tempoStep");
        requireTempo(bpm, "tempoStep");
        script_.tempoChanges.push_back({at, at, bpm});
        invalidate();
        return *this;
    }

    Transport& Transport::tempoRamp(std::int64_t from, std::int64_t to, double toBpm)
    {
        requireSample(from, "tempoRamp");
        requireTempo(toBpm, "tempoRamp");
        if (to <= from)
            throw std::invalid_argument("Transport::tempoRamp: the ramp must end after it starts");
        script_.tempoChanges.push_back({from, to, toBpm});
        invalidate();
        return *this;
    }

    Transport& Transport::startAt(double ppq)
    {
        requireFinite(ppq, "startAt");
        script_.startPpq = ppq;
        invalidate();
        return *this;
    }

    Transport& Transport::play(std::int64_t at)
    {
        requireSample(at, "play");
        script_.events.push_back({at, EventKind::Play, 0.0});
        invalidate();
        return *this;
    }

    Transport& Transport::stop(std::int64_t at)
    {
        requireSample(at, "stop");
        script_.events.push_back({at, EventKind::Stop, 0.0});
        invalidate();
        return *this;
    }

    Transport& Transport::seek(std::int64_t at, double ppq)
    {
        requireSample(at, "seek");
        requireFinite(ppq, "seek");
        script_.events.push_back({at, EventKind::Seek, ppq});
        invalidate();
        return *this;
    }

    Transport& Transport::loop(double startPpq, double endPpq, LoopReport report)
    {
        requireFinite(startPpq, "loop");
        requireFinite(endPpq, "loop");
        if (endPpq <= startPpq)
            throw std::invalid_argument("Transport::loop: the loop must end after it starts");
        script_.loopStart = startPpq;
        script_.loopEnd = endPpq;
        script_.loopReport = report;
        invalidate();
        return *this;
    }

    Transport& Transport::timeSignature(int numerator, int denominator)
    {
        if (numerator <= 0 || denominator <= 0)
            throw std::invalid_argument("Transport::timeSignature: both parts must be positive");
        script_.timeSigNumerator = numerator;
        script_.timeSigDenominator = denominator;
        return *this;
    }

    Transport& Transport::quantisePpq(int ticksPerBeat)
    {
        if (ticksPerBeat < 0)
            throw std::invalid_argument("Transport::quantisePpq: the tick count must not be negative");
        script_.quantiseTicks = ticksPerBeat;
        return *this;
    }

    Transport& Transport::clearFlags(std::uint32_t mask)
    {
        script_.clearedFlags |= mask;
        return *this;
    }

    Transport& Transport::addFlags(std::uint32_t mask)
    {
        script_.addedFlags |= mask;
        return *this;
    }

    Transport& Transport::continuousTimeZero(bool zero)
    {
        script_.continuousTimeZero = zero;
        return *this;
    }

    // --- Resolving the timeline ----------------------------------------------------------------------

    void Transport::invalidate()
    {
        std::scoped_lock lock(mutex_);
        tempoBuilt_ = false;
        pieces_.clear();
        horizon_ = 0;
        segments_.clear();
        jumps_.clear();
    }

    void Transport::ensure(std::int64_t n) const
    {
        if (!tempoBuilt_)
            buildTempo();
        if (n >= horizon_)
            buildSegments(std::max({n + 1, horizon_ * 2, kMinimumHorizon}));
    }

    void Transport::buildTempo() const
    {
        auto changes = script_.tempoChanges;
        std::stable_sort(changes.begin(), changes.end(),
                         [](const TempoChange& a, const TempoChange& b) { return a.from < b.from; });

        pieces_.assign(1, TempoPiece{0, script_.initialBpm, 0.0, 0.0});
        const double beatsPerBpmSample = 1.0 / (60.0 * sampleRate_);

        const auto push = [&](std::int64_t begin, double bpm, double slope) {
            TempoPiece& last = pieces_.back();
            if (begin == last.begin)
            {
                last.bpm = bpm;
                last.slope = slope;
                return;
            }
            const auto k = static_cast<double>(begin - last.begin);
            const double beats = (k * last.bpm + last.slope * k * (k - 1.0) / 2.0) * beatsPerBpmSample;
            pieces_.push_back({begin, bpm, slope, last.beatsAtBegin + beats});
        };

        std::int64_t previousEnd = 0;
        for (const TempoChange& change : changes)
        {
            if (change.from < previousEnd)
                throw std::invalid_argument("Transport: tempo changes overlap; give them in time order");
            const TempoPiece& last = pieces_.back();
            const double bpmAtFrom = last.bpm + last.slope * static_cast<double>(change.from - last.begin);
            if (change.to == change.from)
            {
                push(change.from, change.bpm, 0.0);
            }
            else
            {
                push(change.from, bpmAtFrom, (change.bpm - bpmAtFrom) / static_cast<double>(change.to - change.from));
                push(change.to, change.bpm, 0.0);
            }
            previousEnd = change.to;
        }
        tempoBuilt_ = true;
    }

    const Transport::TempoPiece& Transport::pieceAt(std::int64_t n) const
    {
        const auto it = std::upper_bound(pieces_.begin(), pieces_.end(), n,
                                         [](std::int64_t value, const TempoPiece& p) { return value < p.begin; });
        return it == pieces_.begin() ? pieces_.front() : *std::prev(it);
    }

    double Transport::beatsAt(std::int64_t n) const
    {
        const TempoPiece& p = pieceAt(n);
        const auto k = static_cast<double>(n - p.begin);
        return p.beatsAtBegin + (k * p.bpm + p.slope * k * (k - 1.0) / 2.0) / (60.0 * sampleRate_);
    }

    const Transport::Segment& Transport::segmentAt(std::int64_t n) const
    {
        const auto it = std::upper_bound(segments_.begin(), segments_.end(), n,
                                         [](std::int64_t value, const Segment& s) { return value < s.begin; });
        return it == segments_.begin() ? segments_.front() : *std::prev(it);
    }

    double Transport::ppqIn(const Segment& segment, std::int64_t n) const
    {
        return segment.playing ? segment.ppqAtBegin + (beatsAt(n) - beatsAt(segment.begin)) : segment.ppqAtBegin;
    }

    void Transport::buildSegments(std::int64_t horizon) const
    {
        auto events = script_.events;
        std::stable_sort(events.begin(), events.end(), [](const Event& a, const Event& b) { return a.at < b.at; });

        const bool looping = loopSet();
        const double loopLength = script_.loopEnd - script_.loopStart;
        bool reported = looping && script_.loopReport == LoopReport::Always;

        segments_.assign(1, Segment{0, false, script_.startPpq, reported});
        jumps_.clear();

        std::size_t next = 0;           // the next event
        std::int64_t searchFrom = 1;    // no wrap below this sample
        for (;;)
        {
            const std::int64_t nextEvent = next < events.size() ? events[next].at : horizon;
            const std::int64_t limit = std::min(nextEvent, horizon);
            const Segment& segment = segments_.back();

            // A wrap before the next event: the first sample whose position reaches the loop end.
            if (looping && segment.playing && segment.ppqAtBegin < script_.loopEnd && searchFrom < limit
                && ppqIn(segment, limit - 1) >= script_.loopEnd)
            {
                std::int64_t lo = searchFrom;
                std::int64_t hi = limit - 1;
                while (lo < hi)
                {
                    const std::int64_t mid = lo + (hi - lo) / 2;
                    if (ppqIn(segment, mid) >= script_.loopEnd)
                        hi = mid;
                    else
                        lo = mid + 1;
                }
                const double wrapped = ppqIn(segment, lo) - loopLength;
                if (script_.loopReport == LoopReport::AfterFirstWrap)
                    reported = true;
                segments_.push_back(Segment{lo, true, wrapped, reported});
                jumps_.push_back({lo, Jump::Wrap});
                searchFrom = lo + 1;
                continue;
            }

            if (nextEvent >= horizon)
                break;

            const std::int64_t at = nextEvent;
            double ppq = ppqIn(segment, at);
            bool playing = segment.playing;
            bool changed = false;
            for (; next < events.size() && events[next].at == at; ++next)
            {
                const Event& event = events[next];
                switch (event.kind)
                {
                case EventKind::Play:
                    if (!playing)
                    {
                        playing = true;
                        changed = true;
                        jumps_.push_back({at, Jump::Start});
                    }
                    break;
                case EventKind::Stop:
                    if (playing)
                    {
                        playing = false;
                        changed = true;
                        jumps_.push_back({at, Jump::Stop});
                    }
                    break;
                case EventKind::Seek:
                    ppq = event.ppq;
                    changed = true;
                    jumps_.push_back({at, Jump::Seek});
                    break;
                }
            }

            if (changed)
            {
                const Segment updated{at, playing, ppq, reported};
                if (segments_.back().begin == at)
                    segments_.back() = updated;
                else
                    segments_.push_back(updated);
                searchFrom = at + 1;
            }
            else
            {
                searchFrom = at;
            }
        }
        horizon_ = horizon;
    }

    // --- Queries -----------------------------------------------------------------------------------

    TransportState Transport::stateLocked(std::int64_t n) const
    {
        ensure(n);
        const Segment& segment = segmentAt(n);
        TransportState state;
        state.playing = segment.playing;
        state.ppq = ppqIn(segment, n);
        const TempoPiece& piece = pieceAt(n);
        state.tempo = piece.bpm + piece.slope * static_cast<double>(n - piece.begin);
        state.loopActive = loopSet();
        state.loopReported = segment.loopReported;
        return state;
    }

    double Transport::reportedLocked(double ppq) const
    {
        if (script_.quantiseTicks <= 0)
            return ppq;
        return static_cast<double>(tickIndex(ppq, script_.quantiseTicks)) / static_cast<double>(script_.quantiseTicks);
    }

    std::int64_t Transport::tickIndex(double ppq, int ticksPerBeat) noexcept
    {
        return static_cast<std::int64_t>(std::floor(ppq * static_cast<double>(ticksPerBeat) + 1e-9));
    }

    double Transport::tempoAt(std::int64_t n) const
    {
        std::scoped_lock lock(mutex_);
        return stateLocked(n).tempo;
    }

    double Transport::ppqAt(std::int64_t n) const
    {
        std::scoped_lock lock(mutex_);
        return stateLocked(n).ppq;
    }

    bool Transport::playingAt(std::int64_t n) const
    {
        std::scoped_lock lock(mutex_);
        return stateLocked(n).playing;
    }

    TransportState Transport::stateAt(std::int64_t n) const
    {
        std::scoped_lock lock(mutex_);
        return stateLocked(n);
    }

    double Transport::reportedPpqAt(std::int64_t n) const
    {
        std::scoped_lock lock(mutex_);
        return reportedLocked(stateLocked(n).ppq);
    }

    std::vector<TransportJump> Transport::jumps(std::int64_t begin, std::int64_t end) const
    {
        std::scoped_lock lock(mutex_);
        ensure(end);
        std::vector<TransportJump> out;
        for (const TransportJump& jump : jumps_)
            if (jump.sample >= begin && jump.sample < end)
                out.push_back(jump);
        return out;
    }

    std::vector<std::int64_t> Transport::tickEdges(std::int64_t begin, std::int64_t end, int ticksPerBeat) const
    {
        if (ticksPerBeat <= 0)
            throw std::invalid_argument("Transport::tickEdges: the tick count must be positive");
        std::scoped_lock lock(mutex_);
        ensure(end);
        std::vector<std::int64_t> edges;
        for (std::size_t i = 0; i < segments_.size(); ++i)
        {
            const Segment& segment = segments_[i];
            const std::int64_t segmentEnd = i + 1 < segments_.size() ? segments_[i + 1].begin : horizon_;
            if (!segment.playing || segmentEnd <= begin || segment.begin >= end)
                continue;
            // Both n - 1 and n lie in this segment.
            const std::int64_t first = std::max(segment.begin + 1, begin + 1);
            const std::int64_t last = std::min(segmentEnd, end);
            if (first >= last)
                continue;
            std::int64_t previous = tickIndex(ppqIn(segment, first - 1), ticksPerBeat);
            for (std::int64_t n = first; n < last; ++n)
            {
                const std::int64_t tick = tickIndex(ppqIn(segment, n), ticksPerBeat);
                if (tick > previous)
                    edges.push_back(n);
                previous = tick;
            }
        }
        return edges;
    }

    ProcessContext Transport::context(std::int64_t n, std::int64_t continuousSamples) const
    {
        std::scoped_lock lock(mutex_);
        const TransportState state = stateLocked(n);
        const double ppq = reportedLocked(state.ppq);

        ProcessContext c{};
        c.state = ProcessContext::kTempoValid | ProcessContext::kTimeSigValid | ProcessContext::kProjectTimeMusicValid
                  | ProcessContext::kBarPositionValid | ProcessContext::kSystemTimeValid;
        if (!script_.continuousTimeZero)
            c.state |= ProcessContext::kContTimeValid;
        if (state.playing)
            c.state |= ProcessContext::kPlaying;
        if (state.loopReported)
        {
            c.state |= ProcessContext::kCycleActive | ProcessContext::kCycleValid;
            c.cycleStartMusic = script_.loopStart;
            c.cycleEndMusic = script_.loopEnd;
        }
        c.state |= script_.addedFlags;
        c.state &= ~script_.clearedFlags;

        c.sampleRate = sampleRate_;
        c.tempo = state.tempo;
        c.projectTimeMusic = ppq;
        const double quartersPerBar = 4.0 * script_.timeSigNumerator / script_.timeSigDenominator;
        c.barPositionMusic = std::floor(ppq / quartersPerBar + 1e-12) * quartersPerBar;
        c.timeSigNumerator = script_.timeSigNumerator;
        c.timeSigDenominator = script_.timeSigDenominator;
        // The sample position a host derives from the musical position: it jumps when the tempo
        // changes, as Live's does (DESIGN 4.6). Spool never uses it.
        c.projectTimeSamples = std::llround(ppq * 60.0 / state.tempo * sampleRate_);
        c.continousTimeSamples = script_.continuousTimeZero ? 0 : continuousSamples;
        c.systemTime = std::chrono::duration_cast<std::chrono::nanoseconds>(
                           std::chrono::steady_clock::now().time_since_epoch())
                           .count();
        return c;
    }
}
