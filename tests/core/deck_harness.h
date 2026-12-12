#pragma once

// A core-level transport harness for the Deck engine (T1.07; DESIGN 6.6, 13.3 "Corridor"). A Session scripts what
// a host would do (play and stop, seek, glitch its PPQ, loop, render offline) and what the user would do (speed,
// TAPE, Return, lookahead, a host reset); run() plays it through a CorridorEngine over any block partition and
// records the output, the engine's status where the script asks for it, and the allocations made inside process().
//
// Every scripted change happens at a block start, so run() first adds a block edge at each event's sample. Around
// a speed change it also makes [sample - kSpeedGuard, sample) one block, so the two knots around the change sit at
// the same samples in every partition: the knots' straight line between block starts is the ratio pipeline's one
// inherent block dependence (7.3), and with it fixed, different partitions must give bit-identical output. A seek is
// confirmed by the block after the jump (6.6.5), so where that block starts depends on the partition; Session::seekBlock
// fixes the jump block's length, so the seek's resync and its speed step come at the same sample in every partition.

#include "alloc_counter.h"

#include "spool_core/CorridorEngine.h"
#include "spool_core/SourceRing.h"

#include "spool_testaudio/Blocks.h"
#include "spool_testaudio/Samples.h"
#include "spool_testaudio/Signals.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <set>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace spool::test::deck
{
    inline constexpr double kFs = 48000.0;
    inline constexpr std::size_t kSpeedGuard = 64;
    inline constexpr std::size_t kNone = std::numeric_limits<std::size_t>::max();

    struct Stereo
    {
        std::vector<float> left;
        std::vector<float> right;

        Stereo() = default;
        explicit Stereo(std::size_t frames) : left(frames, 0.0f), right(frames, 0.0f) {}

        [[nodiscard]] std::size_t size() const noexcept { return left.size(); }
    };

    // Uniform noise in [-amplitude, amplitude), different on the two channels.
    inline Stereo noise(std::size_t frames, std::uint64_t seed, double amplitude = 0.5)
    {
        Stereo s;
        s.left = spool::testaudio::toFloat(spool::testaudio::whiteNoise(frames, amplitude, seed));
        s.right = spool::testaudio::toFloat(spool::testaudio::whiteNoise(frames, amplitude, seed ^ 0x9E3779B97F4A7C15ull));
        return s;
    }

    // A sine on the left and its cosine on the right.
    inline Stereo tone(std::size_t frames, double hz, double amplitude = 0.5, double fs = kFs)
    {
        Stereo s(frames);
        for (std::size_t n = 0; n < frames; ++n)
        {
            const double theta = 2.0 * 3.14159265358979323846 * hz * static_cast<double>(n) / fs;
            s.left[n] = static_cast<float>(amplitude * std::sin(theta));
            s.right[n] = static_cast<float>(amplitude * std::cos(theta));
        }
        return s;
    }

    // The input delayed by d samples, zeros before it: what THRU plays.
    inline Stereo delayed(const Stereo& in, std::size_t d)
    {
        Stereo out(in.size());
        for (std::size_t n = d; n < in.size(); ++n)
        {
            out.left[n] = in.left[n - d];
            out.right[n] = in.right[n - d];
        }
        return out;
    }

    inline bool sameBits(float a, float b) noexcept
    {
        return std::bit_cast<std::uint32_t>(a) == std::bit_cast<std::uint32_t>(b);
    }

    // The first frame in [begin, end) at which the two differ bit for bit on either channel, or kNone.
    inline std::size_t firstDifference(const Stereo& a, const Stereo& b, std::size_t begin = 0, std::size_t end = kNone)
    {
        end = std::min({end, a.size(), b.size()});
        for (std::size_t n = begin; n < end; ++n)
            if (!sameBits(a.left[n], b.left[n]) || !sameBits(a.right[n], b.right[n]))
                return n;
        return kNone;
    }

    template <typename T>
    struct At
    {
        std::size_t sample = 0;
        T value{};
    };

    // The host reports its PPQ off by `offset` beats for one block, [sample, sample + length).
    struct Glitch
    {
        std::size_t sample = 0;
        std::size_t length = 1;
        double offset = 0.0;
    };

    struct Session
    {
        double fs = kFs;
        int maxBlock = 2048;
        std::size_t frames = 0;

        // The host.
        double bpm = 140.0;
        bool hasTempo = true;
        bool hasPpq = true;
        bool quantisePpq = false;      // report the PPQ floored to the host's tick grid
        double ticksPerBeat = 96.0;    // the grid, also passed as controls.hostTicksPerBeat
        bool offline = false;
        bool loop = false;             // the host loops [loopStart, loopEnd) and reports the points
        double loopStart = 0.0;
        double loopEnd = 0.0;
        bool playing0 = true;          // the transport at sample 0
        std::vector<At<bool>> transport;  // the transport starts (true) or stops (false) at a sample
        std::vector<At<double>> seeks;    // the host's position jumps to a PPQ at a sample
        // > 0: the block that starts at each seek is this long in every partition (only another scripted event or a
        // probe inside it can cut it), so the next block, which confirms the seek (6.6.5), starts at seek + seekBlock
        // whatever the partition. 0: the partition decides.
        std::size_t seekBlock = 0;
        std::vector<Glitch> glitches;

        // The user.
        double glideMs = 80.0;
        double speed0 = 0.0;
        std::vector<At<double>> speeds;   // the speed in cents from a sample on
        bool tape0 = true;
        std::vector<At<bool>> tape;
        std::vector<std::size_t> returns;
        std::vector<std::size_t> resets;  // a host reset (a discontinuity) before the block at the sample
        double lookahead0 = 0.0;
        bool report = false;
        std::vector<At<double>> lookaheads;
        bool ignoreSpeed = false;          // DeckControls::ignoreSpeed in every block (a MASTER-role render, T3.03)
        bool playOut = false;              // DeckControls::playOut in every block (an EFFECT-role render, 6.6.5)
        std::vector<At<bool>> playOuts;    // DeckControls::playOut from a sample on (the render ends, or begins)
        LoopTracker::Setting loopSetting = LoopTracker::Setting::Auto;  // DeckControls::loop (the window's control)
        double typedLoopBars = 4.0;        // DeckControls::typedLoopBars

        // Gestures (6.7, T3.04). Every parameter change goes through a GestureLatch before the block at its sample, as
        // the processor's parameters do, so a rising edge becomes a press that block takes.
        GestureControls gestures0;              // the settings, and the stop level and the bend at sample 0
        std::vector<At<bool>> stopLevels;       // the stop parameter from a sample on: on stops the tape, off starts it
        std::vector<std::size_t> stopPulses;    // stop switched on and off again before the block at the sample: a
                                                // pulse shorter than a block
        std::vector<std::size_t> dipPresses;    // dip switched on and off before the block at the sample
        std::vector<std::size_t> returnPresses; // return switched on and off before the block at the sample
        std::vector<At<double>> bends;          // bend (-1 .. +1) from a sample on
        double beatsPerBar = 4.0;               // DeckControls::beatsPerBar (a bar for Return)

        // The ring: offered before the block that starts at ringAt. corridorFrames > 0 sets C exactly;
        // otherwise ringSeconds (clamped to 10 .. 300) does; both 0 offer none.
        double ringSeconds = CorridorEngine::kDefaultRingSeconds;
        std::int64_t corridorFrames = 0;
        std::size_t ringAt = 0;

        // Samples at which a block must end, so a test can read the status there.
        std::vector<std::size_t> probes;
        // Keep a compact record of every block (use with short sessions, or with long blocks).
        bool trace = false;
    };

    struct Record
    {
        std::size_t end = 0; // the block ended just before this sample
        CorridorStatus status;
    };

    // One block's end, compactly.
    struct Trace
    {
        std::size_t end = 0;
        CorridorState state = CorridorState::Idle;
        bool crossfading = false;
        double lag = 0.0;
        double bank = 0.0;
        double requestedRate = 1.0;
        double playedRate = 1.0;
    };

    struct Result
    {
        Stereo out;
        std::vector<Record> records; // at every scripted edge and probe, and after the last block
        std::vector<Trace> trace;    // every block, when the session asks for it
        std::uint64_t allocations = 0; // inside process(), on the calling thread
        Fix finalPosition;
        std::int64_t finalWritten = 0;

        // The status after the block that ended just before `end` (an event, a probe, or the end).
        [[nodiscard]] const CorridorStatus& at(std::size_t end) const
        {
            for (const Record& r : records)
                if (r.end == end)
                    return r.status;
            throw std::logic_error("no status recorded at sample " + std::to_string(end) + "; add it to the probes");
        }

        [[nodiscard]] const CorridorStatus& last() const { return records.back().status; }
    };

    // Every sample at which a block must start.
    inline std::set<std::size_t> requiredEdges(const Session& s)
    {
        std::set<std::size_t> edges;
        for (const auto& e : s.transport)
            edges.insert(e.sample);
        for (const auto& e : s.seeks)
        {
            edges.insert(e.sample);
            if (s.seekBlock > 0)
                edges.insert(e.sample + s.seekBlock);
        }
        for (const auto& g : s.glitches)
        {
            edges.insert(g.sample);
            edges.insert(g.sample + g.length);
        }
        for (const auto& e : s.speeds)
        {
            edges.insert(e.sample);
            edges.insert(e.sample >= kSpeedGuard ? e.sample - kSpeedGuard : 0);
        }
        for (const auto& e : s.tape)
            edges.insert(e.sample);
        for (const auto& e : s.playOuts)
            edges.insert(e.sample);
        for (const auto n : s.returns)
            edges.insert(n);
        for (const auto n : s.resets)
            edges.insert(n);
        for (const auto& e : s.lookaheads)
            edges.insert(e.sample);
        for (const auto& e : s.stopLevels)
            edges.insert(e.sample);
        for (const auto n : s.stopPulses)
            edges.insert(n);
        for (const auto n : s.dipPresses)
            edges.insert(n);
        for (const auto n : s.returnPresses)
            edges.insert(n);
        for (const auto& e : s.bends)
            edges.insert(e.sample);
        edges.insert(s.ringAt);
        for (const auto n : s.probes)
            edges.insert(n);
        std::erase_if(edges, [&](std::size_t n) { return n == 0 || n >= s.frames; });
        return edges;
    }

    // The partition with the session's required edges added and no other edge inside a speed guard.
    inline std::vector<std::size_t> aligned(const Session& s, std::span<const std::size_t> blocks)
    {
        std::set<std::size_t> edges;
        std::size_t at = 0;
        for (const std::size_t b : blocks)
        {
            at += b;
            if (at < s.frames)
                edges.insert(at);
        }
        for (const auto& e : s.speeds)
        {
            const std::size_t guard = e.sample >= kSpeedGuard ? e.sample - kSpeedGuard : 0;
            for (auto it = edges.upper_bound(guard); it != edges.end() && *it < e.sample;)
                it = edges.erase(it);
        }
        // A glitch is one block long, whatever the partition; so is a seek's jump block when the session sets one.
        for (const auto& g : s.glitches)
            for (auto it = edges.upper_bound(g.sample); it != edges.end() && *it < g.sample + g.length;)
                it = edges.erase(it);
        if (s.seekBlock > 0)
            for (const auto& e : s.seeks)
                for (auto it = edges.upper_bound(e.sample); it != edges.end() && *it < e.sample + s.seekBlock;)
                    it = edges.erase(it);
        std::set<std::size_t> required = requiredEdges(s);
        edges.merge(required);
        std::vector<std::size_t> out;
        std::size_t previous = 0;
        for (const std::size_t e : edges)
        {
            out.push_back(e - previous);
            previous = e;
        }
        out.push_back(s.frames - previous);
        return out;
    }

    // The five partitions of 13.4 #2 for a session: fixed 512, the prepared maximum, FL-like ticks plus 512-sample
    // buffers at the session's tempo, random lengths from 1 to the maximum, and one-sample blocks.
    inline std::vector<std::vector<std::size_t>> fivePartitions(const Session& s, std::uint64_t seed = 7)
    {
        namespace ta = spool::testaudio;
        const double bpm = s.bpm;
        const auto max = static_cast<std::size_t>(s.maxBlock);
        return {ta::fixedBlocks(s.frames, 512), ta::fixedBlocks(s.frames, max),
                ta::flLikeBlocks(s.frames, s.fs, [bpm](std::size_t) { return bpm; }, 96, 512),
                ta::randomBlocks(s.frames, 1, max, seed), ta::fixedBlocks(s.frames, 1)};
    }

    inline const char* partitionName(std::size_t i)
    {
        static const char* const names[] = {"fixed 512", "fixed maximum", "FL-like", "random", "one-sample"};
        return i < 5 ? names[i] : "?";
    }

    // A ring for the session, built on the calling thread (the worker is tested on its own).
    inline std::unique_ptr<SourceRing> makeRing(const Session& s)
    {
        if (s.corridorFrames > 0)
            return std::make_unique<SourceRing>(s.corridorFrames + CorridorEngine::ringSlackFrames(s.fs));
        if (s.ringSeconds > 0.0)
            return std::make_unique<SourceRing>(CorridorEngine::ringFramesFor(s.ringSeconds, s.fs));
        return nullptr;
    }

    // Plays the session through `engine` (prepared here) over the partition, after aligning it.
    inline Result run(CorridorEngine& engine, const Session& s, const Stereo& in, std::span<const std::size_t> partition)
    {
        if (in.size() < s.frames)
            throw std::invalid_argument("the input is shorter than the session");
        const std::vector<std::size_t> blocks = aligned(s, partition);
        const std::set<std::size_t> recordAt = requiredEdges(s);
        engine.prepare(s.fs, s.maxBlock);
        std::unique_ptr<SourceRing> ring = makeRing(s);

        Result result;
        result.out = Stereo(s.frames);
        result.records.reserve(recordAt.size() + 1);
        if (s.trace)
            result.trace.reserve(blocks.size());

        // The host's timeline: the PPQ at a sample is the anchor plus the elapsed playing time, wrapped into the
        // loop when the host loops.
        bool playing = s.playing0;
        double anchorPpq = 0.0;
        std::size_t anchorSample = 0;
        const double beatsPerSample = s.bpm / (60.0 * s.fs);
        auto ppqAt = [&](std::size_t n) {
            double ppq = anchorPpq + (playing ? static_cast<double>(n - anchorSample) * beatsPerSample : 0.0);
            if (s.loop && ppq >= s.loopEnd)
                ppq = s.loopStart + std::fmod(ppq - s.loopStart, s.loopEnd - s.loopStart);
            return ppq;
        };

        double speed = s.speed0;
        bool tape = s.tape0;
        bool playOut = s.playOut;
        double lookahead = s.lookahead0;
        GestureLatch latch;
        latch.mute(); // the levels at sample 0 are no press
        latch.note(GestureLatch::Trigger::Stop, s.gestures0.stop);
        latch.unmute();
        double bend = s.gestures0.bend;
        std::size_t start = 0;
        for (const std::size_t frames : blocks)
        {
            for (const auto& e : s.transport)
                if (e.sample == start && e.value != playing)
                {
                    anchorPpq = ppqAt(start);
                    anchorSample = start;
                    playing = e.value;
                }
            for (const auto& e : s.seeks)
                if (e.sample == start)
                {
                    anchorPpq = e.value;
                    anchorSample = start;
                }
            for (const auto& e : s.speeds)
                if (e.sample == start)
                    speed = e.value;
            for (const auto& e : s.tape)
                if (e.sample == start)
                    tape = e.value;
            for (const auto& e : s.playOuts)
                if (e.sample == start)
                    playOut = e.value;
            for (const auto& e : s.lookaheads)
                if (e.sample == start)
                    lookahead = e.value;
            if (ring && start == s.ringAt)
                engine.ringMailbox().offer(std::move(ring));

            DeckTransport t;
            t.playing = playing;
            t.offline = s.offline;
            t.hasTempo = s.hasTempo;
            t.bpm = s.bpm;
            t.hasPpq = s.hasPpq;
            double ppq = ppqAt(start);
            for (const auto& g : s.glitches)
                if (start >= g.sample && start < g.sample + g.length)
                    ppq += g.offset;
            if (s.quantisePpq)
                ppq = std::floor(ppq * s.ticksPerBeat + 1e-9) / s.ticksPerBeat;
            t.ppq = ppq;
            t.looping = s.loop;
            t.loopStartPpq = s.loopStart;
            t.loopEndPpq = s.loopEnd;

            DeckControls c;
            c.speedCents = speed;
            c.tape = tape;
            c.glideMs = s.glideMs;
            c.returnToRest = std::find(s.returns.begin(), s.returns.end(), start) != s.returns.end();
            c.discontinuity = std::find(s.resets.begin(), s.resets.end(), start) != s.resets.end();
            c.lookaheadSeconds = lookahead;
            c.reportLookahead = s.report;
            c.ignoreSpeed = s.ignoreSpeed;
            c.playOut = playOut;
            c.loop = s.loopSetting;
            c.typedLoopBars = s.typedLoopBars;
            c.hostTicksPerBeat = s.ticksPerBeat;
            c.beatsPerBar = s.beatsPerBar;

            for (const auto& e : s.stopLevels)
                if (e.sample == start)
                    latch.note(GestureLatch::Trigger::Stop, e.value);
            for (const auto n : s.stopPulses)
                if (n == start)
                {
                    latch.note(GestureLatch::Trigger::Stop, true);
                    latch.note(GestureLatch::Trigger::Stop, false);
                }
            for (const auto n : s.dipPresses)
                if (n == start)
                {
                    latch.note(GestureLatch::Trigger::Dip, true);
                    latch.note(GestureLatch::Trigger::Dip, false);
                }
            for (const auto n : s.returnPresses)
                if (n == start)
                {
                    latch.note(GestureLatch::Trigger::Return, true);
                    latch.note(GestureLatch::Trigger::Return, false);
                }
            for (const auto& e : s.bends)
                if (e.sample == start)
                    bend = e.value;
            const GestureLatch::Edges edges = latch.take();
            c.gestures = s.gestures0;
            c.gestures.stop = latch.level(GestureLatch::Trigger::Stop);
            c.gestures.stopPressed = edges.stopPressed;
            c.gestures.dipPressed = edges.dipPressed;
            c.gestures.returnPressed = edges.returnPressed;
            c.gestures.bend = bend;

            {
                AllocationCounter counter;
                engine.process(in.left.data() + start, in.right.data() + start, result.out.left.data() + start,
                               result.out.right.data() + start, static_cast<int>(frames), t, c);
                result.allocations += counter.allocations();
            }
            start += frames;
            const CorridorStatus& st = engine.status();
            if (recordAt.contains(start) || start == s.frames)
                result.records.push_back({start, st});
            if (s.trace)
                result.trace.push_back({start, st.state, st.crossfading, st.lag, st.bank, st.requestedRate,
                                        st.playedRate});
        }
        result.finalPosition = engine.readPosition();
        result.finalWritten = engine.written();
        return result;
    }

    inline Result run(const Session& s, const Stereo& in, std::span<const std::size_t> partition)
    {
        auto engine = std::make_unique<CorridorEngine>();
        return run(*engine, s, in, partition);
    }

    // The status after every sample: the session over one-sample blocks (a block of kSpeedGuard samples before
    // each speed change), traced. Keep such sessions short.
    inline Result runPerSample(Session s, const Stereo& in)
    {
        s.trace = true;
        const auto blocks = spool::testaudio::fixedBlocks(s.frames, 1);
        return run(s, in, blocks);
    }

    // 10 log10 of the mean of x^2 over [begin, end), both channels.
    inline double powerDb(const Stereo& x, std::size_t begin, std::size_t end)
    {
        double sum = 0.0;
        for (std::size_t n = begin; n < end; ++n)
            sum += static_cast<double>(x.left[n]) * x.left[n] + static_cast<double>(x.right[n]) * x.right[n];
        const double mean = sum / (2.0 * static_cast<double>(end - begin));
        return mean > 0.0 ? 10.0 * std::log10(mean) : -400.0;
    }
}
