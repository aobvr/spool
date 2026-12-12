#pragma once

// Test support for the tag table and the loop tracker (T3.01; DESIGN 6.6.1, 6.6.4): a transport and its audio as FL
// Studio 26.2 delivers them to a plugin on the Master, built from the measurements in docs\measurements\fl-26.2.md.
//
//   - M4: a song loop's passes start on whole samples, at the sample nearest the exact pass start (round(T_k)), and
//     FL splits its block there. The first block of a pass reports the loop start plus 0 to 0.43 sample, or the loop
//     start itself when the pass starts before its exact time (clamped); the next block then reports the running
//     position again, 0.143 to 0.429 sample below the clamped value. Loop points come in every playing block, and the
//     cycle flag is the play flag. A looping clip restarts at each pass start, on the same whole samples.
//   - M2, M15: blocks are cut at the tick grid and at the buffer edges; while stopped the PPQ is the restart position.
//   - M20, M5: behind a plugin of latency L the Deck's PPQ is the song's minus L samples in every block. It wraps when
//     the song wraps, to the loop start minus L, L samples before its audio. Its playing flag rises 381 to 429 samples
//     before the song's audio reaches it (the PPQ is negative until then) and clears 202 to 422 samples before the
//     song's last audio has played out; until then its PPQ keeps running.
//
// A second kind of host, `split = false`, cuts fixed blocks and wraps inside them at the exact fractional time; its
// audio can then be exactly periodic (harmonics of fs / Lambda).

#include "spool_core/LoopTracker.h"
#include "spool_core/SourceRing.h"
#include "spool_core/TagTable.h"

#include "spool_testaudio/Signals.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numbers>
#include <set>
#include <vector>

namespace spool::test::loop
{
    struct Block
    {
        std::int64_t w0 = 0;
        int frames = 0;
        HostPosition host;
    };

    struct Seek
    {
        std::int64_t at = 0;   // the sample, in the song's own slot, where the position jumps
        double toPpq = 0.0;    // inside the loop
    };

    struct Song
    {
        double fs = 48000.0;
        double bpm = 140.0;
        double loopStart = 0.0;           // beats
        double loopEnd = 16.0;
        bool looping = true;              // false: the song plays straight on (no wraps); loop points are still sent
        bool ppqWraps = true;             // false: the audio loops but the PPQ runs straight on (Live's Session view)
        bool loopPoints = true;           // the host sends loop points while playing
        double pointsStart = -1.0;        // the loop points sent; < 0: the loop itself
        double pointsEnd = -1.0;
        bool split = true;                // FL: passes on whole samples, blocks split there. false: fixed blocks and
                                          // exact fractional wraps inside them
        int buffer = 1024;                // FL's buffer (block edges); the fixed block for split = false
        double ticksPerBeat = 96.0;
        std::int64_t latency = 0;         // L of the plugins before the Deck (M20)
        std::int64_t flagEarly = 429;     // behind a latent slot the playing flag rises this long before the song's
                                          // audio, and clears this long before it has played out (clamped to L)
        std::int64_t start = 0;           // the sample where the song starts, in its own slot
        double startPpq = -1.0;           // where it starts; < 0: the loop start
        std::int64_t stop = -1;           // the sample where it stops in its own slot; -1: never
        std::int64_t total = 0;           // samples to generate, from w = 0
        std::vector<Seek> seeks;          // user seeks while playing, in the song's slot
        std::vector<std::int64_t> extraEdges; // more block edges, e.g. random splits
        std::int64_t switchAt = -1;       // a pattern switch: from here the loop ends at switchEnd, the position
        double switchEnd = 8.0;           // unchanged (M4)
        std::uint64_t seed = 7;
        bool freshEachPass = false;       // the audio does not repeat: each pass gets new noise
        double freshMix = 0.0;            // m: each pass is sqrt(1 - m^2) of the clip plus m of new noise, so
                                          // consecutive passes correlate at 1 - m^2
        bool firstPassDiffers = false;    // the first pass plays other noise; the later ones repeat
        bool periodicHarmonics = false;   // exactly periodic audio (harmonics of fs / Lambda) instead of a clip
        double harmonicsMinHz = 60.0;
        double harmonicsMaxHz = 16000.0;
        int harmonicsCount = 24;
    };

    struct Run
    {
        std::vector<Block> blocks;
        std::vector<float> audio;               // what the Deck receives, mono (fed to both channels)
        std::vector<double> truePpq;            // the musical position of the Deck's audio at each sample (NaN: none)
        std::vector<std::int64_t> wrapsAt;      // the song's wrap samples: block edges, where the Deck's PPQ jumps
        std::vector<std::int64_t> audioWrapsAt; // where the Deck's audio wraps: wrapsAt + L
        double lambda = 0.0;                    // the exact period in samples
        std::int64_t deckStart = 0;             // the Deck's playing flag rises here
        std::int64_t deckStop = -1;             // and clears here
    };

    inline double beatsPerSample(const Song& s)
    {
        return s.bpm / (60.0 * s.fs);
    }

    // The exact period of a loop of `beats` at bpm and fs, in samples.
    inline double periodOf(double beats, double bpm, double fs)
    {
        return beats * 60.0 * fs / bpm;
    }

    // Generates the Deck's view of the song.
    inline Run generate(const Song& song)
    {
        Run run;
        const double bps = beatsPerSample(song);
        const double startPpq = song.startPpq < 0.0 ? song.loopStart : song.startPpq;
        const std::int64_t total = song.total;
        const std::int64_t L = song.latency;
        const std::int64_t early = std::min(song.flagEarly, L);
        const std::int64_t stopAt = song.stop < 0 ? total + 1 : song.stop;
        const double nan = std::numeric_limits<double>::quiet_NaN();
        const auto at = [](std::int64_t s) { return static_cast<std::size_t>(s); };

        // The song's own slot, from its start to the end of the run: its position, what FL reports at a block starting
        // there, and which pass (and clip start) its audio belongs to. A seek starts a new segment. The position keeps
        // running after the stop (the Deck behind latency still sees it); the audio stops.
        std::vector<double> songPpq(at(total), nan);
        std::vector<double> songReported(at(total), nan);
        std::vector<std::int64_t> clipStartOf(at(total), -1);
        std::vector<int> passOf(at(total), -1);
        std::vector<double> exactStartOf(at(total), 0.0);
        struct Segment
        {
            std::int64_t from = 0;
            double ppq0 = 0.0;
        };
        std::vector<Segment> segments{{song.start, startPpq}};
        for (const Seek& seek : song.seeks)
            segments.push_back({seek.at, seek.toPpq});
        int passes = 0;
        for (std::size_t g = 0; g < segments.size(); ++g)
        {
            const std::int64_t from = segments[g].from;
            const std::int64_t to = g + 1 < segments.size() ? std::min(segments[g + 1].from, total) : total;
            double end = song.loopEnd;
            // The exact time this pass's loop start would have, and the clip's whole-sample start.
            double exactStart = static_cast<double>(from) - (segments[g].ppq0 - song.loopStart) / bps;
            std::int64_t clipStart = from - static_cast<std::int64_t>(std::llround((segments[g].ppq0 - song.loopStart) / bps));
            bool clampedAt = false;
            std::int64_t passFrom = from;
            int pass = passes++;
            for (std::int64_t s = from; s < to; ++s)
            {
                if (song.switchAt >= 0 && s == song.switchAt)
                    end = song.switchEnd;
                const double period = (end - song.loopStart) / bps;
                if (song.looping && s > from && s < stopAt)
                {
                    const double exactWrap = exactStart + period;
                    const bool wrapNow = song.split ? s == static_cast<std::int64_t>(std::llround(exactWrap))
                                                    : static_cast<double>(s) >= exactWrap;
                    if (wrapNow)
                    {
                        exactStart = exactWrap;
                        clipStart = s;
                        passFrom = s;
                        clampedAt = song.split && song.ppqWraps && static_cast<double>(s) < exactWrap;
                        pass = passes++;
                        if (song.ppqWraps)
                            run.wrapsAt.push_back(s);
                    }
                }
                const double ppq = song.ppqWraps
                                       ? song.loopStart + (static_cast<double>(s) - exactStart) * bps
                                       : segments[g].ppq0 + static_cast<double>(s - from) * bps;
                songPpq[at(s)] = ppq;
                songReported[at(s)] = (clampedAt && s == passFrom) ? song.loopStart : ppq;
                if (s < stopAt)
                {
                    clipStartOf[at(s)] = clipStart;
                    passOf[at(s)] = pass;
                    exactStartOf[at(s)] = exactStart;
                }
            }
        }

        // The Deck's view: the song's report minus L samples, playing from start + L - early to stop + L - early.
        run.deckStart = song.start + L - early;
        run.deckStop = song.stop < 0 ? -1 : song.stop + L - early;
        for (std::int64_t w : run.wrapsAt)
            run.audioWrapsAt.push_back(w + L);
        const auto deckPlaying = [&](std::int64_t w)
        { return w >= run.deckStart && (run.deckStop < 0 || w < run.deckStop); };

        // Block edges: the buffer, the ticks of the song's position and its wraps (FL), seeks, starts, stops.
        std::set<std::int64_t> edges;
        for (std::int64_t w = 0; w < total; w += song.buffer)
            edges.insert(w);
        if (song.split)
        {
            const double ticks = song.ticksPerBeat;
            for (std::int64_t s = 1; s < total; ++s)
            {
                const double a = songPpq[at(s - 1)];
                const double b = songPpq[at(s)];
                if (!std::isnan(a) && !std::isnan(b) && std::floor(a * ticks + 1e-9) != std::floor(b * ticks + 1e-9))
                    edges.insert(s);
            }
            for (std::int64_t w : run.wrapsAt)
                edges.insert(w);
        }
        for (const Seek& seek : song.seeks)
            edges.insert(seek.at);
        edges.insert(run.deckStart);
        if (run.deckStop >= 0)
            edges.insert(run.deckStop);
        if (song.switchAt >= 0)
            edges.insert(song.switchAt);
        for (std::int64_t w : song.extraEdges)
            edges.insert(w);
        std::vector<std::int64_t> cuts;
        for (std::int64_t w : edges)
            if (w >= 0 && w < total)
                cuts.push_back(w);
        cuts.push_back(total);

        for (std::size_t c = 0; c + 1 < cuts.size(); ++c)
        {
            Block b;
            b.w0 = cuts[c];
            b.frames = static_cast<int>(cuts[c + 1] - cuts[c]);
            HostPosition& h = b.host;
            h.hasTempo = true;
            h.bpm = song.bpm;
            h.hasPpq = true;
            h.playing = deckPlaying(b.w0);
            if (h.playing && !std::isnan(songReported[at(b.w0)]))
                h.ppq = songReported[at(b.w0)] - static_cast<double>(L) * bps;
            else
                h.ppq = startPpq; // stopped: the restart position (M2)
            if (h.playing && song.loopPoints)
            {
                const bool switched = song.switchAt >= 0 && b.w0 >= song.switchAt;
                h.hasLoop = true;
                h.loopStartPpq = song.pointsStart >= 0.0 ? song.pointsStart : song.loopStart;
                h.loopEndPpq = song.pointsEnd >= 0.0 ? song.pointsEnd : (switched ? song.switchEnd : song.loopEnd);
            }
            run.blocks.push_back(b);
        }

        // The audio: a clip of noise restarted at each pass start, on whole samples (M4), or exact harmonics.
        const double lambda = periodOf(song.loopEnd - song.loopStart, song.bpm, song.fs);
        run.lambda = lambda;
        const auto clipLength = static_cast<std::size_t>(std::ceil(lambda)) + 8;
        std::vector<std::vector<double>> clips;
        std::vector<double> firstClip;
        std::vector<testaudio::Partial> harmonics;
        if (song.periodicHarmonics)
        {
            std::uint64_t state = song.seed;
            const double f0 = song.fs / lambda;
            for (int k = 0; k < song.harmonicsCount; ++k)
            {
                const double hz = song.harmonicsMinHz *
                                  std::pow(song.harmonicsMaxHz / song.harmonicsMinHz, testaudio::nextUniform(state));
                const double harmonic = std::max(1.0, std::round(hz / f0));
                harmonics.push_back({harmonic * f0, 0.04, 2.0 * std::numbers::pi * testaudio::nextUniform(state)});
            }
        }
        std::vector<float> songAudio(at(total), 0.0f);
        for (std::int64_t s = 0; s < total; ++s)
        {
            const int pass = passOf[at(s)];
            if (pass < 0)
                continue;
            if (song.periodicHarmonics)
            {
                const double t = static_cast<double>(s) - exactStartOf[at(s)];
                double x = 0.0;
                for (const testaudio::Partial& p : harmonics)
                    x += p.amplitude * std::sin(2.0 * std::numbers::pi * p.hz * t / song.fs + p.phaseRadians);
                songAudio[at(s)] = static_cast<float>(x);
                continue;
            }
            const std::size_t clip = song.freshEachPass ? static_cast<std::size_t>(pass) : 0;
            const std::size_t fresh = static_cast<std::size_t>(pass) + 1;
            while (clips.size() <= std::max(clip, song.freshMix > 0.0 ? fresh : 0))
                clips.push_back(testaudio::whiteNoise(clipLength, 0.25, song.seed + 1000 * clips.size()));
            if (song.firstPassDiffers && firstClip.empty())
                firstClip = testaudio::whiteNoise(clipLength, 0.25, song.seed + 777);
            const std::vector<double>& source = song.firstPassDiffers && pass == 0 ? firstClip : clips[clip];
            const std::int64_t offset = s - clipStartOf[at(s)];
            if (offset >= 0 && offset < static_cast<std::int64_t>(clipLength))
            {
                const auto o = static_cast<std::size_t>(offset);
                double x = source[o];
                if (song.freshMix > 0.0)
                    x = std::sqrt(1.0 - song.freshMix * song.freshMix) * x + song.freshMix * clips[fresh][o];
                songAudio[at(s)] = static_cast<float>(x);
            }
        }

        run.audio.assign(at(total), 0.0f);
        run.truePpq.assign(at(total), nan);
        for (std::int64_t w = L; w < total; ++w)
        {
            run.audio[at(w)] = songAudio[at(w - L)];
            if (passOf[at(w - L)] >= 0)
                run.truePpq[at(w)] = songPpq[at(w - L)];
        }
        return run;
    }

    // Drives a table and a tracker through a run, pushing the audio through a ring. probe(block, change) is called
    // after each block. feedFirst feeds the tracker before the block is pushed into the ring.
    template <typename Probe>
    void drive(const Run& run, TagTable& table, LoopTracker& tracker, SourceRing& ring, Probe&& probe,
               bool feedFirst = false)
    {
        for (const Block& b : run.blocks)
        {
            const TagTable::Change change = table.write(b.w0, b.frames, b.host);
            tracker.observe(change, b.host, b.frames);
            const float* x = run.audio.data() + b.w0;
            if (feedFirst)
                tracker.feed(b.w0, b.frames, x, x, ring);
            for (int n = 0; n < b.frames; ++n)
                ring.push(x[n], x[n]);
            if (!feedFirst)
                tracker.feed(b.w0, b.frames, x, x, ring);
            probe(b, change);
        }
    }

    inline void drive(const Run& run, TagTable& table, LoopTracker& tracker, SourceRing& ring)
    {
        drive(run, table, tracker, ring, [](const Block&, const TagTable::Change&) {});
    }

    // The normalised correlation of the audio over [from, from + length) against the same span `lag` earlier, as a
    // naive check placed there would compute it.
    inline double correlationAt(const std::vector<float>& audio, std::int64_t from, std::int64_t length,
                                std::int64_t lag)
    {
        double ab = 0.0, aa = 0.0, bb = 0.0;
        for (std::int64_t n = from; n < from + length; ++n)
        {
            const double a = audio[static_cast<std::size_t>(n)];
            const double b = n - lag >= 0 ? audio[static_cast<std::size_t>(n - lag)] : 0.0;
            ab += a * b;
            aa += a * a;
            bb += b * b;
        }
        return aa > 0.0 && bb > 0.0 ? ab / std::sqrt(aa * bb) : 0.0;
    }

    // Exact 64.64 of num / den for positive integers (den < 2^32), by long division: the reference for Lambda.
    inline Fix exactRatio(std::uint64_t num, std::uint64_t den)
    {
        Fix r;
        r.i = static_cast<std::int64_t>(num / den);
        std::uint64_t rem = num % den;
        std::uint64_t f = 0;
        for (int bit = 63; bit >= 0; --bit)
        {
            rem <<= 1;
            if (rem >= den)
            {
                rem -= den;
                f |= std::uint64_t{1} << bit;
            }
        }
        r.f = f;
        return r;
    }

    // |a - b| in samples, from the 64.64 difference.
    inline double fixDistance(Fix a, Fix b)
    {
        const Fix d = a < b ? sub(b, a) : sub(a, b);
        return static_cast<double>(d.i) + static_cast<double>(d.f) * 0x1p-64;
    }
}
