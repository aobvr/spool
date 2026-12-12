#pragma once

// Test support for loop slip (T3.02; DESIGN 4.2, 6.6.4, 7.4, 13.3 "Loop slip", 13.4 #5): looping hosts that stream their
// blocks and audio, so a run of minutes needs no per-sample tables, and a driver that plays blocks through a
// CorridorEngine and keeps the output, the status after each block, and every splice the engine made or refused.
//
// LoopHost loops [0, loopBeats) at a constant tempo, playing from sample 0:
//   - split = true is FL 26.2 (fl-26.2.md M4): each pass starts on the whole sample nearest its exact time, the host
//     cuts its block there, and the first block of a pass reports the loop start, or the exact position when the pass
//     started after its exact time (up to 0.5 sample in). A clip restarted at each pass start is then exactly what
//     FL's passes were: whole-sample copies, round(Lambda) or one sample less apart.
//   - split = false cuts fixed blocks and wraps inside one at the exact fractional time, reported at the next block;
//     its audio can be exactly periodic (harmonics of fs / Lambda).
// loop_test_support.h's generator covers what these hosts leave out (latency, seeks, pattern switches, Live's Session
// view) for runs short enough to tabulate.

#include "alloc_counter.h"
#include "loop_test_support.h"

#include "spool_core/CorridorEngine.h"
#include "spool_core/Fix.h"
#include "spool_core/LoopTracker.h"
#include "spool_core/SincReader.h"
#include "spool_core/SincTable.h"
#include "spool_core/SourceRing.h"
#include "spool_core/TagTable.h"

#include "spool_testaudio/Samples.h"
#include "spool_testaudio/Signals.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <numbers>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace spool::test::slip
{
    inline constexpr double kFs = 48000.0;

    inline std::int64_t seconds(double s, double fs = kFs)
    {
        return static_cast<std::int64_t>(std::llround(s * fs));
    }

    struct LoopHost
    {
        double fs = kFs;
        double bpm = 140.0;
        double loopBeats = 4.0;
        bool split = true;
        bool points = true;
        int block = 1024;
        std::int64_t total = 0;

        [[nodiscard]] double beatsPerSample() const { return bpm / (60.0 * fs); }
        [[nodiscard]] double lambda() const { return loopBeats * 60.0 * fs / bpm; }
        [[nodiscard]] double beat() const { return 60.0 * fs / bpm; }
        [[nodiscard]] Fix lambdaFix() const { return LoopTracker::samplesFor(loopBeats, fs, bpm); }

        // Where pass k starts: on the whole sample nearest its exact time (split), else at the exact time.
        [[nodiscard]] std::int64_t passStart(std::int64_t k) const
        {
            return static_cast<std::int64_t>(std::llround(static_cast<double>(k) * lambda()));
        }

        // The pass sample w belongs to: by its whole-sample start (split), else by the exact time.
        [[nodiscard]] std::int64_t passOf(std::int64_t w) const
        {
            std::int64_t k = static_cast<std::int64_t>(std::floor(static_cast<double>(w) / lambda()));
            if (!split)
                return k;
            while (k > 0 && passStart(k) > w)
                --k;
            while (passStart(k + 1) <= w)
                ++k;
            return k;
        }

        [[nodiscard]] std::vector<loop::Block> blocks() const
        {
            std::vector<loop::Block> out;
            out.reserve(static_cast<std::size_t>(total / std::max(1, block / 2) + 16));
            const double bps = beatsPerSample();
            for (std::int64_t w = 0; w < total;)
            {
                const std::int64_t k = passOf(w);
                std::int64_t end = std::min(total, w + block);
                if (split)
                    end = std::min(end, passStart(k + 1));
                loop::Block b;
                b.w0 = w;
                b.frames = static_cast<int>(end - w);
                b.host.playing = true;
                b.host.hasTempo = true;
                b.host.bpm = bpm;
                b.host.hasPpq = true;
                const double exact = (static_cast<double>(w) - static_cast<double>(k) * lambda()) * bps;
                b.host.ppq = std::max(0.0, exact); // a pass that started early is clamped to the loop start (M4)
                b.host.hasLoop = points;
                b.host.loopStartPpq = 0.0;
                b.host.loopEndPpq = loopBeats;
                out.push_back(b);
                w = end;
            }
            return out;
        }
    };

    // A clip of uniform noise, one pass long (plus a little), restarted at every pass start of a split host.
    struct ClipAudio
    {
        LoopHost host;
        std::vector<float> clip;

        ClipAudio(const LoopHost& h, double amplitude, std::uint64_t seed) : host(h)
        {
            clip = testaudio::toFloat(testaudio::whiteNoise(static_cast<std::size_t>(std::ceil(h.lambda())) + 8,
                                                            amplitude, seed));
        }

        [[nodiscard]] float operator()(std::int64_t w) const
        {
            const std::int64_t offset = w - host.passStart(host.passOf(w));
            return clip[static_cast<std::size_t>(offset)];
        }
    };

    // Exactly periodic audio for a host: `count` harmonics of fs / period, spread log-uniformly over [minHz, maxHz],
    // amplitude 0.04 each, random phases. period defaults to the host's Lambda.
    inline std::vector<float> periodic(std::int64_t frames, double period, double minHz, double maxHz, int count,
                                       std::uint64_t seed, double fs = kFs)
    {
        std::uint64_t state = seed;
        std::vector<double> harmonic;
        std::vector<double> phase;
        const double f0 = fs / period;
        for (int k = 0; k < count; ++k)
        {
            const double hz = minHz * std::pow(maxHz / minHz, testaudio::nextUniform(state));
            harmonic.push_back(std::max(1.0, std::round(hz / f0)));
            phase.push_back(2.0 * std::numbers::pi * testaudio::nextUniform(state));
        }
        std::vector<float> out(static_cast<std::size_t>(frames));
        for (std::int64_t n = 0; n < frames; ++n)
        {
            double x = 0.0;
            for (std::size_t k = 0; k < harmonic.size(); ++k)
                x += 0.04 * std::sin(2.0 * std::numbers::pi * harmonic[k] * static_cast<double>(n) / period + phase[k]);
            out[static_cast<std::size_t>(n)] = static_cast<float>(x);
        }
        return out;
    }

    struct Options
    {
        double fs = kFs;
        int maxBlock = 2048;
        double speedCents = 0.0;          // from before the first block, so the ratio pipeline starts settled
        std::vector<std::pair<std::int64_t, double>> speeds; // the speed from the block that starts there
        double corridorSeconds = 20.0;    // C
        bool tape = true;
        LoopTracker::Setting loop = LoopTracker::Setting::Auto;
        double typedBars = 4.0;
        std::vector<std::int64_t> reprimes; // a Re-prime with the block that starts there
        bool keepOutput = true;
        bool keepBlocks = true;
    };

    // A splice the engine made, or refused, as its status reported it.
    struct Splice
    {
        std::int64_t at = 0;
        bool refused = false;
        double correlation = 0.0;
        double jump = 0.0;  // negative back (the near wall), positive forward (the far wall)
        Fix from;           // the head's position where it began
        double rate = 1.0;  // both voices' rate through its crossfade
        double bank = 0.0;  // d - L_D of the head just before it, at the sample it began
    };

    // The status after the block that ended just before `end`, and the head's position for sample `end`.
    struct After
    {
        std::int64_t end = 0;
        CorridorStatus status;
        Fix position;
    };

    struct Result
    {
        std::vector<float> left;
        std::vector<float> right;
        std::vector<After> after;
        std::vector<Splice> splices;
        std::uint64_t allocations = 0;
        CorridorStatus last;
        Fix finalPosition;
        double maxLag = 0.0;     // the largest d (lag + rest) after any block
        std::size_t blocks = 0;

        // The status after the last block that ended at or before w.
        [[nodiscard]] const After& upTo(std::int64_t w) const
        {
            const After* found = nullptr;
            for (const After& a : after)
                if (a.end <= w)
                    found = &a;
            if (found == nullptr)
                throw std::logic_error("no block ended by sample " + std::to_string(w));
            return *found;
        }

        // The status after the block that holds sample w (the first block ending after it).
        [[nodiscard]] const After& holding(std::int64_t w) const
        {
            for (const After& a : after)
                if (a.end > w)
                    return a;
            throw std::logic_error("no block holds sample " + std::to_string(w));
        }

        [[nodiscard]] std::vector<Splice> made() const
        {
            std::vector<Splice> out;
            for (const Splice& s : splices)
                if (!s.refused)
                    out.push_back(s);
            return out;
        }

        [[nodiscard]] std::size_t refusedCount() const
        {
            std::size_t n = 0;
            for (const Splice& s : splices)
                n += s.refused ? 1 : 0;
            return n;
        }
    };

    inline DeckTransport transportOf(const HostPosition& h)
    {
        DeckTransport t;
        t.playing = h.playing;
        t.hasPpq = h.hasPpq;
        t.ppq = h.ppq;
        t.hasTempo = h.hasTempo;
        t.bpm = h.bpm;
        t.looping = h.hasLoop;
        t.loopStartPpq = h.loopStartPpq;
        t.loopEndPpq = h.loopEndPpq;
        return t;
    }

    // Plays the blocks through `engine` (prepared here, with a ring of the options' corridor offered before the first
    // block). audio(w) gives the mono input at sample w, fed to both channels.
    template <typename AudioFn>
    Result play(CorridorEngine& engine, const std::vector<loop::Block>& blocks, AudioFn&& audio, const Options& o)
    {
        engine.prepare(o.fs, o.maxBlock);
        const auto corridor = static_cast<std::int64_t>(std::llround(o.corridorSeconds * o.fs));
        engine.ringMailbox().offer(std::make_unique<SourceRing>(corridor + CorridorEngine::ringSlackFrames(o.fs)));

        Result r;
        const std::int64_t total = blocks.empty() ? 0 : blocks.back().w0 + blocks.back().frames;
        if (o.keepOutput)
        {
            r.left.assign(static_cast<std::size_t>(total), 0.0f);
            r.right.assign(static_cast<std::size_t>(total), 0.0f);
        }
        if (o.keepBlocks)
            r.after.reserve(blocks.size());
        std::vector<float> in(static_cast<std::size_t>(o.maxBlock));
        std::vector<float> outL(static_cast<std::size_t>(o.maxBlock));
        std::vector<float> outR(static_cast<std::size_t>(o.maxBlock));
        double speed = o.speedCents;
        std::uint64_t splices = 0;
        std::uint64_t refusals = 0;
        std::int64_t expected = 0;
        for (const loop::Block& b : blocks)
        {
            if (b.w0 != expected || b.frames <= 0 || b.frames > o.maxBlock)
                throw std::logic_error("blocks must follow each other and fit the prepared size");
            expected = b.w0 + b.frames;
            for (const auto& [at, cents] : o.speeds)
                if (at == b.w0)
                    speed = cents;
            for (int n = 0; n < b.frames; ++n)
                in[static_cast<std::size_t>(n)] = audio(b.w0 + n);
            DeckControls c;
            c.speedCents = speed;
            c.tape = o.tape;
            c.loop = o.loop;
            c.typedLoopBars = o.typedBars;
            c.reprime = std::find(o.reprimes.begin(), o.reprimes.end(), b.w0) != o.reprimes.end();
            const DeckTransport t = transportOf(b.host);
            {
                AllocationCounter counter;
                engine.process(in.data(), in.data(), outL.data(), outR.data(), b.frames, t, c);
                r.allocations += counter.allocations();
            }
            ++r.blocks;
            if (o.keepOutput)
            {
                std::copy_n(outL.begin(), b.frames, r.left.begin() + b.w0);
                std::copy_n(outR.begin(), b.frames, r.right.begin() + b.w0);
            }
            const CorridorStatus& st = engine.status();
            const std::uint64_t events = (st.splices - splices) + (st.refusals - refusals);
            if (events > 1)
                throw std::logic_error("more than one splice decided in one block");
            if (events == 1)
            {
                Splice s;
                s.at = st.lastSpliceAt;
                s.refused = st.lastSpliceRefused;
                s.correlation = st.lastSpliceCorrelation;
                s.jump = st.lastSpliceJump;
                s.from = st.lastSpliceFrom;
                s.rate = st.lastSpliceRate;
                s.bank = toDouble(sub(sub(fromInt(st.lastSpliceAt), st.lastSpliceFrom),
                                      fromInt(CorridorEngine::kLatency)));
                r.splices.push_back(s);
            }
            splices = st.splices;
            refusals = st.refusals;
            r.maxLag = std::max(r.maxLag, st.lag + static_cast<double>(st.restLag));
            if (o.keepBlocks)
                r.after.push_back({b.w0 + b.frames, st, engine.readPosition()});
        }
        r.last = engine.status();
        r.finalPosition = engine.readPosition();
        return r;
    }

    // 10 log10 of sum (a - b)^2 over sum a^2; -300 for an exact match.
    inline double residualDb(const std::vector<double>& a, const std::vector<double>& b)
    {
        double diff = 0.0;
        double ref = 0.0;
        for (std::size_t n = 0; n < a.size(); ++n)
        {
            diff += (a[n] - b[n]) * (a[n] - b[n]);
            ref += a[n] * a[n];
        }
        if (diff == 0.0)
            return -300.0;
        return 10.0 * std::log10(diff / ref);
    }

    // The two voices of a splice as the input holds them: `length` samples read from `from` and from `from` moved by
    // `jump` (back for a negative jump), each advancing fromDouble(rate) per sample, with the live sinc reader.
    struct Voices
    {
        std::vector<double> a;
        std::vector<double> b;
    };

    inline Voices voicesOf(const std::vector<float>& input, Fix from, Fix jumpMagnitude, bool back, double rate,
                           std::int64_t length)
    {
        const SincReader reader(SincTable::live());
        const StereoSpan span{input.data(), input.data(), static_cast<std::int64_t>(input.size())};
        const Fix step = fromDouble(rate);
        Fix pa = from;
        Fix pb = back ? sub(from, jumpMagnitude) : add(from, jumpMagnitude);
        Voices v;
        for (std::int64_t k = 0; k < length; ++k)
        {
            v.a.push_back(reader.read(span, pa, rate).left);
            v.b.push_back(reader.read(span, pb, rate).left);
            pa = add(pa, step);
            pb = add(pb, step);
        }
        return v;
    }
}
