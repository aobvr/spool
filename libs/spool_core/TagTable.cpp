#include "spool_core/TagTable.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <limits>

namespace spool
{
    namespace
    {
        constexpr std::int64_t kNone = std::numeric_limits<std::int64_t>::max();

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
    }

    TagTable::TagTable(std::int64_t corridorFrames, double sampleRate)
        : entries_(std::make_unique<Entry[]>(static_cast<std::size_t>(entriesFor(corridorFrames)))),
          capacity_(entriesFor(corridorFrames)), fs_(saneRate(sampleRate))
    {
    }

    std::int64_t TagTable::entriesFor(std::int64_t corridorFrames) noexcept
    {
        const std::int64_t frames = std::max<std::int64_t>(0, corridorFrames);
        return (frames + kStride - 1) / kStride + kDiscontinuityEntries;
    }

    void TagTable::restart(std::int64_t w) noexcept
    {
        head_ = 0;
        count_ = 0;
        start_ = w;
        next_ = w;
        haveLast_ = false;
        last_ = {};
        offset_ = 0.0;
        offsetUntil_ = 0;
        offsetActive_ = false;
        tagW_ = w;
        tagBpm_ = 0.0;
    }

    std::int64_t TagTable::physical(std::int64_t index) const noexcept
    {
        const std::int64_t slot = head_ + index;
        return slot >= capacity_ ? slot - capacity_ : slot;
    }

    const TagTable::Entry& TagTable::entry(std::int64_t index) const noexcept
    {
        return entries_[static_cast<std::size_t>(physical(index))];
    }

    void TagTable::push(std::int64_t w, double ppq, double bpm, bool playing, bool hasPpq) noexcept
    {
        // The stride clock and the tempo in force move even when nothing is stored, so an empty table classifies
        // blocks the same way.
        tagW_ = w;
        tagBpm_ = static_cast<double>(static_cast<float>(bpm));
        if (capacity_ == 0)
            return;
        if (count_ == capacity_)
        {
            // Full: the oldest entry goes, so the table always covers the newest audio.
            head_ = head_ + 1 == capacity_ ? 0 : head_ + 1;
            --count_;
        }
        Entry& e = entries_[static_cast<std::size_t>(physical(count_))];
        e.w = w;
        e.ppq = ppq;
        e.bpm = static_cast<float>(bpm);
        e.flags = static_cast<std::uint8_t>((playing ? kPlaying : 0) | (hasPpq ? kHasPpq : 0));
        ++count_;
    }

    void TagTable::popFrom(std::int64_t w) noexcept
    {
        while (count_ > 0 && entry(count_ - 1).w >= w)
            --count_;
        if (count_ > 0)
        {
            tagW_ = entry(count_ - 1).w;
            tagBpm_ = static_cast<double>(entry(count_ - 1).bpm);
        }
    }

    std::int64_t TagTable::find(std::int64_t w) const noexcept
    {
        // The last entry at or before w: entries are in write order.
        if (count_ == 0 || w < entry(0).w)
            return -1;
        std::int64_t lo = 0;
        std::int64_t hi = count_ - 1;
        while (lo < hi)
        {
            const std::int64_t mid = lo + (hi - lo + 1) / 2;
            if (entry(mid).w <= w)
                lo = mid;
            else
                hi = mid - 1;
        }
        return lo;
    }

    TagTable::Tag TagTable::tagOf(const Entry& e, double offsetSamples) const noexcept
    {
        Tag tag;
        tag.known = true;
        tag.hasPpq = (e.flags & kHasPpq) != 0;
        tag.playing = (e.flags & kPlaying) != 0;
        tag.bpm = static_cast<double>(e.bpm);
        // Inside a stride the PPQ follows the entry's tempo; while stopped it is the restart position (M2).
        const double slope = tag.playing && tag.hasPpq ? tag.bpm / (60.0 * fs_) : 0.0;
        tag.ppq = e.ppq + offsetSamples * slope;
        return tag;
    }

    TagTable::Tag TagTable::at(std::int64_t w) const noexcept
    {
        if (w >= next_)
            return {};
        const std::int64_t i = find(w);
        if (i < 0)
            return {};
        const Entry& e = entry(i);
        return tagOf(e, static_cast<double>(w - e.w));
    }

    TagTable::Tag TagTable::at(Fix position) const noexcept
    {
        if (position.i >= next_)
            return {};
        const std::int64_t i = find(position.i);
        if (i < 0)
            return {};
        const Entry& e = entry(i);
        return tagOf(e, static_cast<double>(position.i - e.w) + static_cast<double>(position.f) * 0x1p-64);
    }

    std::int64_t TagTable::oldest() const noexcept
    {
        return count_ > 0 ? entry(0).w : next_;
    }

    std::int64_t TagTable::findPpq(double target, std::int64_t from, std::int64_t to,
                                   double toleranceBeats) const noexcept
    {
        if (count_ == 0 || !std::isfinite(target))
            return -1;
        from = std::max(from, entry(0).w);
        to = std::min(to, next_);
        if (from >= to)
            return -1;
        const double goal = target - (std::isfinite(toleranceBeats) ? std::abs(toleranceBeats) : 0.0);
        for (std::int64_t i = find(from); i < count_; ++i)
        {
            const Entry& e = entry(i);
            const std::int64_t segmentEnd = std::min(i + 1 < count_ ? entry(i + 1).w : next_, to);
            const std::int64_t segmentFrom = std::max(from, e.w);
            if (segmentFrom < segmentEnd && (e.flags & kPlaying) != 0 && (e.flags & kHasPpq) != 0)
            {
                const double slope = static_cast<double>(e.bpm) / (60.0 * fs_);
                const auto ppqAt = [&](std::int64_t w) { return e.ppq + static_cast<double>(w - e.w) * slope; };
                if (ppqAt(segmentFrom) >= goal)
                    return segmentFrom;
                if (slope > 0.0)
                {
                    const double need = (goal - e.ppq) / slope; // samples from e.w
                    if (need < static_cast<double>(segmentEnd - e.w))
                    {
                        std::int64_t w = std::max(segmentFrom, e.w + static_cast<std::int64_t>(std::ceil(need)));
                        while (w > segmentFrom && ppqAt(w - 1) >= goal)
                            --w;
                        while (w < segmentEnd && ppqAt(w) < goal)
                            ++w;
                        if (w < segmentEnd)
                            return w;
                    }
                }
            }
            if (segmentEnd >= to)
                break;
        }
        return -1;
    }

    TagTable::Change TagTable::write(std::int64_t w0, int frames, const HostPosition& host) noexcept
    {
        Change change;
        change.at = w0;
        change.audioAt = w0;
        if (frames <= 0)
            return change;
        if (w0 != next_)
            restart(w0); // blocks come in order; anything else starts afresh

        const bool tempoValid = host.hasTempo && host.bpm > 0.0 && std::isfinite(host.bpm);
        const double bpm = tempoValid ? host.bpm : (haveLast_ ? last_.bpm : 120.0);
        const bool ppqValid = host.hasPpq && std::isfinite(host.ppq);
        const double reported = ppqValid ? host.ppq : 0.0;
        const double slope = bpm / (60.0 * fs_); // beats per sample at this block's tempo
        change.reportedPpq = reported;

        // What happened at w0, against the host's own last report.
        bool entryHere = !haveLast_;
        bool jumped = false;
        if (!haveLast_)
        {
            change.kind = host.playing ? Change::Kind::Start : Change::Kind::None;
        }
        else if (host.playing != last_.playing)
        {
            change.kind = host.playing ? Change::Kind::Start : Change::Kind::Stop;
            entryHere = true;
        }
        else if (ppqValid != last_.hasPpq)
        {
            entryHere = true; // the position appeared or went
        }
        else if (ppqValid)
        {
            const double lastSlope = last_.playing ? last_.bpm / (60.0 * fs_) : 0.0;
            const double expected = last_.ppq + static_cast<double>(w0 - last_.w) * lastSlope;
            if (std::abs(reported - expected) > kJumpSamples * std::max(lastSlope, slope))
            {
                // While stopped a moved position is only a new tag (6.6.5); while playing it is a jump.
                entryHere = true;
                if (host.playing)
                {
                    jumped = true;
                    change.kind = Change::Kind::Jump;
                    change.expectedPpq = expected;
                    classifyJump(change, host, slope, w0 - last_.w);
                }
            }
        }
        if (haveLast_ && std::abs(bpm - tagBpm_) > kTempoStepBpm)
        {
            change.tempoStep = true;
            entryHere = true;
        }

        // Rule 2 ends early when anything else happens before the audio's wrap.
        if (offsetActive_ && change.kind != Change::Kind::None)
            offsetActive_ = false;
        if (change.earlyWrap)
        {
            // Until the audio wraps, the samples hold the old pass: the host's PPQ plus the loop length. The wrap
            // block itself needs no entry: the old trajectory runs on.
            offsetActive_ = true;
            offset_ = change.expectedPpq - change.reportedPpq;
            offsetUntil_ = change.audioAt;
            entryHere = change.tempoStep;
        }

        // The stored PPQ of sample w for this block: the host's report at w0 extrapolated with this block's tempo
        // (backwards too, for a wrap moved back into the last block), plus the rule-2 offset before the audio's wrap.
        const bool moving = host.playing && ppqValid;
        const double storedSlope = moving ? slope : 0.0;
        const auto storedPpq = [&](std::int64_t w)
        {
            const double base = reported + static_cast<double>(w - w0) * storedSlope;
            return offsetActive_ && w < offsetUntil_ ? base + offset_ : base;
        };

        if (jumped && change.hostLoopWrap && change.audioAt < w0)
        {
            // A wrap the host did not split at: the entries written past it in the last block go, and the wrap is
            // tagged where it happened. The strides between it and w0 follow below.
            popFrom(change.audioAt);
            push(change.audioAt, storedPpq(change.audioAt), bpm, host.playing, ppqValid);
            entryHere = false;
        }
        if (entryHere)
            push(w0, storedPpq(w0), bpm, host.playing, ppqValid);

        // Strides, and the audio's wrap of rule 2, up to the block's end.
        const std::int64_t end = w0 + frames;
        for (;;)
        {
            const std::int64_t stride = tagW_ + kStride;
            const std::int64_t wrap = offsetActive_ ? offsetUntil_ : kNone;
            const std::int64_t at = std::min(stride, wrap);
            if (at >= end)
                break;
            if (wrap <= stride)
            {
                // The audio wraps here: tagged with the host's own PPQ from now on. An entry already made at this
                // sample (this block's own) carries it.
                offsetActive_ = false;
                if (wrap <= tagW_)
                    continue;
            }
            push(at, storedPpq(at), bpm, host.playing, ppqValid);
        }

        last_.w = w0;
        last_.ppq = reported;
        last_.bpm = bpm;
        last_.playing = host.playing;
        last_.hasPpq = ppqValid;
        haveLast_ = true;
        next_ = end;
        return change;
    }

    void TagTable::classifyJump(Change& change, const HostPosition& host, double slope,
                                std::int64_t lastBlockFrames) const noexcept
    {
        const double reported = change.reportedPpq;
        const double span = change.expectedPpq - reported;
        if (!(span > 0.0) || !(slope > 0.0))
            return; // a forward jump: a seek
        const bool loopValid = host.hasLoop && std::isfinite(host.loopStartPpq) && std::isfinite(host.loopEndPpq) &&
                               host.loopEndPpq > host.loopStartPpq;
        if (loopValid)
        {
            const double loopStart = host.loopStartPpq;
            if (std::abs(span - (host.loopEndPpq - loopStart)) > kLoopLengthTolerance)
                return; // not by the loop's length: a seek
            const double below = loopStart - reported;
            if (below > kJumpSamples * slope)
            {
                // Rule 2: landed L below the loop start. The audio wraps where the PPQ reaches the start again.
                change.hostLoopWrap = true;
                change.earlyWrap = true;
                change.latencySamples = below / slope;
                change.audioAt = change.at + ceilSamples(change.latencySamples);
                return;
            }
            // Landed at the start, 0 to 0.43 sample past it (FL), or further in when the wrap fell inside the last
            // block: then it happened at the first sample of the last block whose position reached the start.
            const double past = std::max(0.0, (reported - loopStart) / slope);
            const auto back = static_cast<std::int64_t>(std::floor(past + 1e-9));
            if (back < lastBlockFrames)
            {
                change.hostLoopWrap = true;
                change.audioAt = change.at - back;
            }
            return;
        }
        if (reported < -kJumpSamples * slope)
        {
            // Rule 2 without loop points: a backward jump to a negative PPQ; the loop starts at 0.
            change.earlyWrap = true;
            change.latencySamples = -reported / slope;
            change.audioAt = change.at + ceilSamples(change.latencySamples);
        }
    }

    double barOf(double ppq, double beatsPerBar) noexcept
    {
        const double perBar = beatsPerBar > 0.0 && std::isfinite(beatsPerBar) ? beatsPerBar : 4.0;
        return 1.0 + ppq / perBar;
    }

    namespace
    {
        std::string barText(double bar)
        {
            if (!std::isfinite(bar))
                return "-";
            // Rounded down to a tenth, so a bar is never shown before it starts; the slack absorbs 37.2 stored as
            // 37.19999999999999.
            const double tenths = std::floor(bar * 10.0 + 1e-7);
            char text[48];
            std::snprintf(text, sizeof text, "%.1f", tenths / 10.0);
            return text;
        }
    }

    std::string hearingText(const TagTable::Tag& heard, const HostPosition& host, double beatsPerBar,
                            const char* hostName)
    {
        const std::string heardBar = heard.known && heard.hasPpq ? barText(barOf(heard.ppq, beatsPerBar)) : "-";
        const std::string hostBar =
            host.hasPpq && std::isfinite(host.ppq) ? barText(barOf(host.ppq, beatsPerBar)) : "-";
        return "hearing bar " + heardBar + ", " + std::string(hostName != nullptr ? hostName : "FL") + " at " +
               hostBar;
    }
}
