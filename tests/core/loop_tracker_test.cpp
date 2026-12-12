// The loop tracker (T3.01; DESIGN 6.6.4, 13.3 "Loop slip", 13.4 #5), on FL 26.2's measured transport (fl-26.2.md M4,
// M15, M20):
//   - Lambda = beats * 60 * fs / Bh as Fix, exact for 4 bars at 140 BPM (329,142.857 samples), with wraps split and
//     unsplit, with and without host loop points; lengths snapped to 16ths;
//   - host loop points from the first block with no loop at all seed the length but assume no loop (M4);
//   - behind a latent slot the PPQ wraps L samples before the audio, to the loop start minus L: the wrap is recognised
//     and the place where the loop repeats comes from the audio, not from the wrap block (M20);
//   - provisional loops confirmed on repeating input and dropped on a user seek back, on audio that does not repeat,
//     on a pattern switch (with its cause), and when the position runs past the loop's end;
//   - FL's passes 329,142 samples apart found by the whole lags around round(Lambda) (M4); FL's +14-sample step after
//     a wrap below the seek threshold (M15); a seek counted only once it persists into the next block, so a one-block
//     glitch is not one (6.6.5); a seek's audio L late behind a latent slot (M20); silence one loop apart deciding
//     nothing;
//   - a typed length confirmed or shown as LOOP NOT REPEATING; the loop memory for pre-roll; Re-prime; the tempo rule;
//     loops longer than the ring; decisions at exact samples whatever the blocks; no allocation.

#include "alloc_counter.h"
#include "loop_test_support.h"

#include "spool_core/LoopTracker.h"
#include "spool_core/SourceRing.h"
#include "spool_core/TagTable.h"

#include "spool_testaudio/Signals.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

using namespace spool;
using namespace spool::test::loop;

namespace
{
    constexpr double kFs = 48000.0;
    constexpr double kBps140 = 140.0 / (60.0 * kFs);
    constexpr std::int64_t kPass = 329'143; // FL's whole-sample pass length, 4 bars at 140 BPM

    // A tag table, a tracker and a ring for one run.
    struct Rig
    {
        std::int64_t corridor;
        TagTable table;
        LoopTracker tracker;
        SourceRing ring;

        explicit Rig(double corridorSeconds = 10.0, double fs = kFs)
            : corridor(static_cast<std::int64_t>(corridorSeconds * fs)), table(corridor, fs),
              ring(corridor + 2 * SourceRing::kGuard)
        {
            tracker.prepare(fs, corridor);
            ring.restart(0);
        }
    };

    // What the tracker said after each block.
    struct Step
    {
        std::int64_t w0 = 0;
        int frames = 0;
        TagTable::Change change;
        LoopStatus status = LoopStatus::None;
        LoopSource source = LoopSource::None;
        LoopCause cause = LoopCause::None;
        double lengthBeats = 0.0;
        Fix lambda;
        std::int64_t lastAudioWrap = -1;
        std::int64_t checkFrom = -1;
        std::int64_t decidedAt = -1;
        double correlation = 0.0;
        std::int64_t audioStart = 0;
        bool seekPending = false;
    };

    std::vector<Step> trace(const Run& run, Rig& rig, bool feedFirst = false)
    {
        std::vector<Step> steps;
        steps.reserve(run.blocks.size());
        drive(
            run, rig.table, rig.tracker, rig.ring,
            [&](const Block& b, const TagTable::Change& change)
            {
                const LoopTracker& t = rig.tracker;
                steps.push_back({b.w0, b.frames, change, t.status(), t.source(), t.cause(), t.lengthBeats(),
                                 t.lambda(), t.lastAudioWrap(), t.checkFrom(), t.decidedAt(), t.correlation(),
                                 t.audioStart(), t.seekPending()});
            },
            feedFirst);
        return steps;
    }

    // The step of the block that starts at w0.
    const Step& stepAt(const std::vector<Step>& steps, std::int64_t w0)
    {
        const Step* found = nullptr;
        for (const Step& s : steps)
            if (s.w0 == w0)
                found = &s;
        INFO("a block starting at " << w0);
        REQUIRE(found != nullptr);
        return *found;
    }

    // The step of the block that holds sample w: a decision taken at w shows from this step on.
    const Step& stepHolding(const std::vector<Step>& steps, std::int64_t w)
    {
        const Step* found = &steps.front();
        for (const Step& s : steps)
            if (s.w0 <= w)
                found = &s;
        return *found;
    }

    // The step of the last block that ends before sample w: what was known before w.
    const Step& stepBefore(const std::vector<Step>& steps, std::int64_t w)
    {
        const Step* found = &steps.front();
        for (const Step& s : steps)
            if (s.w0 + s.frames <= w)
                found = &s;
        return *found;
    }

    // The step of the block after the one that starts at w0: a seek shows there, once it has persisted (6.6.5).
    const Step& stepAfter(const std::vector<Step>& steps, std::int64_t w0)
    {
        const Step* found = nullptr;
        for (std::size_t i = 0; i + 1 < steps.size(); ++i)
            if (steps[i].w0 == w0)
                found = &steps[i + 1];
        INFO("a block after the one starting at " << w0);
        REQUIRE(found != nullptr);
        return *found;
    }

    // How many blocks ended with a drop cause showing.
    int dropsIn(const std::vector<Step>& steps)
    {
        int n = 0;
        for (const Step& s : steps)
            if (s.cause != LoopCause::None)
                ++n;
        return n;
    }

    const Fix kLambda140 = exactRatio(46'080'000, 140); // 16 beats * 60 * 48000 / 140

    HostPosition playingWith(double ppq, double bpm, bool loop, double ls = 0.0, double le = 16.0)
    {
        HostPosition h;
        h.playing = true;
        h.hasPpq = true;
        h.ppq = ppq;
        h.hasTempo = true;
        h.bpm = bpm;
        h.hasLoop = loop;
        h.loopStartPpq = ls;
        h.loopEndPpq = le;
        return h;
    }
}

TEST_CASE("LoopTracker: Lambda is beats times 60 fs over Bh as an exact Fix", "[t301][looptracker]")
{
    // 4 bars at 140 BPM and 48 kHz is 46,080,000 / 140 = 329,142.857142857... samples (6.6.4, 13.4 #5). It is never a
    // wrap-to-wrap count, which alternates between 329,142 and 329,143 in FL (M4).
    CHECK(fixDistance(LoopTracker::samplesFor(16.0, kFs, 140.0), kLambda140) < 1e-12);
    CHECK(LoopTracker::samplesFor(16.0, kFs, 140.0).i == 329'142);
    CHECK(fixDistance(LoopTracker::samplesFor(16.0, kFs, 141.0), exactRatio(46'080'000, 141)) < 1e-12);
    CHECK(fixDistance(LoopTracker::samplesFor(32.0, kFs, 150.0), exactRatio(92'160'000, 150)) < 1e-12);
    CHECK(LoopTracker::samplesFor(32.0, 96000.0, 125.0) == Fix{1'474'560, 0});
    CHECK(LoopTracker::samplesFor(8.0, 44100.0, 150.0) == Fix{141'120, 0});
    CHECK(std::abs(toDouble(LoopTracker::samplesFor(16.0, kFs, 140.013)) - 46'080'000.0 / 140.013) < 1e-9);
    CHECK(LoopTracker::samplesFor(16.0, kFs, 0.0) == Fix{});
    CHECK(LoopTracker::samplesFor(-1.0, kFs, 140.0) == Fix{});
    CHECK(LoopTracker::samplesFor(16.0, kFs, std::nan("")) == Fix{});
}

TEST_CASE("LoopTracker: lengths within 0.001 beat of a 16th note snap to it", "[t301][looptracker]")
{
    CHECK(LoopTracker::snap(16.0) == 16.0);
    CHECK(LoopTracker::snap(15.9995) == 16.0);
    CHECK(LoopTracker::snap(16.0009) == 16.0);
    CHECK(LoopTracker::snap(4.2505) == 4.25);
    CHECK(LoopTracker::snap(15.998) == 15.998);
    CHECK(LoopTracker::snap(4.1) == 4.1);
    CHECK(LoopTracker::snap(0.2511) == 0.2511);
}

TEST_CASE("LoopTracker: the loop length is exact with wraps split and unsplit and with and without loop points", "[t301][looptracker]")
{
    // FL splits its block at the wrap (passes on whole samples, M4); the other host wraps inside fixed 512-sample blocks
    // at the exact fractional time and its audio is exactly periodic. Either way expected - reported at the backward
    // jump is 16 beats, Lambda is 329,142.857, and the audio confirms the loop.
    for (const bool split : {true, false})
    {
        for (const bool points : {true, false})
        {
            INFO("split " << split << ", loop points " << points);
            Song song;
            song.split = split;
            song.loopPoints = points;
            song.buffer = split ? 1024 : 512;
            song.periodicHarmonics = !split;
            song.total = 2 * kPass + 120'000;
            const Run run = generate(song);
            REQUIRE(run.wrapsAt.size() == 2);
            Rig rig;
            const std::vector<Step> steps = trace(run, rig);

            // The first block that sees the jump.
            const Step* first = nullptr;
            for (const Step& s : steps)
                if (s.change.kind == TagTable::Change::Kind::Jump)
                {
                    first = &s;
                    break;
                }
            REQUIRE(first != nullptr);
            CHECK(first->status == LoopStatus::Provisional);
            CHECK(first->source == (points ? LoopSource::HostPoints : LoopSource::ObservedWrap));
            CHECK(first->cause == LoopCause::None);
            CHECK(first->lengthBeats == 16.0);
            CHECK(fixDistance(first->lambda, kLambda140) < 1e-9);
            // Where the audio wrapped: FL's wrap block; inside the block when the loop points place it; else the block.
            const std::int64_t audioWrap = split || points ? run.audioWrapsAt[0] : first->w0;
            CHECK(first->lastAudioWrap == audioWrap);
            CHECK(first->checkFrom >= audioWrap);

            const LoopTracker& t = rig.tracker;
            CHECK(t.status() == LoopStatus::Confirmed);
            CHECK(t.correlation() >= 0.99);
            CHECK(t.wraps() == 2);
            CHECK(t.cause() == LoopCause::None);
            CHECK(t.lengthBeats() == 16.0);
            CHECK(fixDistance(t.lambda(), kLambda140) < 1e-9);
            CHECK(t.tempoSteady(song.total));
            CHECK(t.fitsRing());
            // The loop starts at beat 0, and the memory keeps it for pre-roll: the loop points say so, or the wrap's
            // landing is snapped to the 16th-note grid (unsplit, the first block after the wrap reports 73 samples
            // past the start; FL's own reports 0.14 sample past it).
            CHECK(t.startPpq() == 0.0);
            CHECK(t.memory().valid);
            CHECK(t.memory().startPpq == 0.0);
            CHECK(t.startsAtMemory(playingWith(0.0, 140.0, points)));
        }
    }
}

TEST_CASE("LoopTracker: host loop points with no loop seed the length but assume no loop", "[t301][looptracker]")
{
    // M4: FL sends its loop points from the first block, the whole song ([0, 24] here) when nothing is selected, and its
    // cycle flag is just the play flag. Played straight through to beat 23.89 and stopped, no loop may be assumed.
    Song song;
    song.loopEnd = 24.0;
    song.looping = false;
    song.stop = static_cast<std::int64_t>(std::llround(23.89 / kBps140));
    song.total = song.stop + 30'000;
    const Run run = generate(song);
    REQUIRE(run.wrapsAt.empty());
    Rig rig(20.0);
    const std::vector<Step> steps = trace(run, rig);
    int playingBlocks = 0;
    for (const Step& s : steps)
    {
        CHECK(s.status != LoopStatus::Provisional);
        CHECK(s.status != LoopStatus::Confirmed);
        CHECK(s.checkFrom == -1);
        CHECK(s.decidedAt == -1);
        if (s.w0 < song.stop)
        {
            ++playingBlocks;
            CHECK(s.status == LoopStatus::Seeded);
            CHECK(s.source == LoopSource::HostPoints);
            CHECK(s.lengthBeats == 24.0);
            CHECK(s.lambda == LoopTracker::samplesFor(24.0, kFs, 140.0));
        }
    }
    CHECK(playingBlocks > 100);
    CHECK(rig.tracker.status() == LoopStatus::None);
    CHECK_FALSE(rig.tracker.looping());
    CHECK_FALSE(rig.tracker.memory().valid);

    SECTION("when the song does wrap at its end, the wrap and the audio confirm the loop")
    {
        Song looped;
        looped.loopEnd = 24.0;
        looped.total = 2 * 493'714 + 60'000;
        const Run loopedRun = generate(looped);
        REQUIRE(loopedRun.wrapsAt.size() == 2);
        Rig loopedRig(20.0);
        const std::vector<Step> loopedSteps = trace(loopedRun, loopedRig);
        CHECK(stepHolding(loopedSteps, loopedRun.wrapsAt[0] - 1).status == LoopStatus::Seeded);
        CHECK(stepAt(loopedSteps, loopedRun.wrapsAt[0]).status == LoopStatus::Provisional);
        CHECK(loopedRig.tracker.status() == LoopStatus::Confirmed);
        CHECK(loopedRig.tracker.lengthBeats() == 24.0);
        CHECK(loopedRig.tracker.memory().valid);
    }
}

TEST_CASE("LoopTracker: behind a latent slot the wrap is recognised and the audio places the loop", "[t301][looptracker]")
{
    // M20: behind a plugin of latency L the PPQ wraps L samples before the audio does, to the loop start minus L. The
    // jump is still 16 beats, so it is the loop's wrap, not a seek (the MS1 Deck took it for one above 10 ms). The
    // audio after the wrap block is still the old pass: the comparison waits for the audio's own wrap, L later.
    for (const std::int64_t latency : {std::int64_t{1024}, std::int64_t{12'000}})
    {
        for (const bool points : {true, false})
        {
            INFO("L = " << latency << ", loop points " << points);
            Song song;
            song.latency = latency;
            song.loopPoints = points;
            song.total = 2 * kPass + latency + 60'000;
            const Run run = generate(song);
            REQUIRE(run.wrapsAt.size() == 2);
            Rig rig;
            const std::vector<Step> steps = trace(run, rig);

            // The start: the PPQ is negative for 429 samples; the song's audio starts where it reaches 0.
            const Step& start = stepAt(steps, run.deckStart);
            CHECK(start.change.kind == TagTable::Change::Kind::Start);
            CHECK(start.change.reportedPpq < 0.0);
            CHECK(start.audioStart == latency);

            const Step& wrap = stepAt(steps, run.wrapsAt[0]);
            CHECK(wrap.change.earlyWrap);
            CHECK(wrap.status == LoopStatus::Provisional);
            CHECK(wrap.cause == LoopCause::None);
            CHECK(wrap.lengthBeats == 16.0);
            CHECK(fixDistance(wrap.lambda, kLambda140) < 1e-9);
            CHECK(wrap.lastAudioWrap == run.wrapsAt[0] + latency);
            CHECK(wrap.checkFrom >= run.wrapsAt[0] + latency);
            // The PPQ landed L - 0.143 below the start (the pass's own offset, M4); the latency is whole samples.
            CHECK(std::abs(wrap.change.latencySamples - (static_cast<double>(latency) - 1.0 / 7.0)) < 1e-6);
            CHECK(rig.tracker.upstreamLatency() == static_cast<double>(latency));

            // The audio confirms it, from a window after the audio's wrap.
            CHECK(rig.tracker.status() == LoopStatus::Confirmed);
            CHECK(rig.tracker.correlation() >= 0.999);
            CHECK(rig.tracker.decidedAt() == wrap.checkFrom + rig.tracker.windowLength());
            CHECK(rig.tracker.lastAudioWrap() == run.wrapsAt[1] + latency);
            // A window at the wrap block, one loop back, holds the audio from before the song started: a check placed
            // there would have dropped the loop.
            CHECK(correlationAt(run.audio, run.wrapsAt[0], rig.tracker.windowLength(), kPass) < 0.9);
            // The loop starts at beat 0. Without loop points the landing, L below it, is moved by L (M20).
            CHECK(rig.tracker.startPpq() == 0.0);
            CHECK(rig.tracker.memory().startPpq == 0.0);
        }
    }

    SECTION("a loop at bars 33 to 36 lands L below its start at a positive PPQ; the loop points tell")
    {
        Song song;
        song.loopStart = 128.0;
        song.loopEnd = 144.0;
        song.latency = 1024;
        song.total = 2 * kPass + 60'000;
        const Run run = generate(song);
        Rig rig;
        const std::vector<Step> steps = trace(run, rig);
        const Step& wrap = stepAt(steps, run.wrapsAt[0]);
        CHECK(wrap.change.reportedPpq > 0.0);
        CHECK(wrap.status == LoopStatus::Provisional);
        CHECK(wrap.lastAudioWrap == run.wrapsAt[0] + 1024);
        CHECK(rig.tracker.status() == LoopStatus::Confirmed);
        CHECK(rig.tracker.startPpq() == 128.0);
    }
}

TEST_CASE("LoopTracker: behind a latent slot a loop found again at a later wrap compares after the audio's wrap", "[t301][looptracker]")
{
    // The first pass differs (a synth that starts otherwise), so the first wrap's loop is dropped. The next wrap, seen
    // L early, starts it again: one loop back from its wrap block is the end of the first pass, one loop back from the
    // audio's own wrap is the second pass (M20).
    Song song;
    song.latency = 12'000;
    song.firstPassDiffers = true;
    song.total = 3 * kPass + 72'000;
    const Run run = generate(song);
    REQUIRE(run.wrapsAt.size() == 3);
    Rig rig;
    const std::vector<Step> steps = trace(run, rig);
    CHECK(stepAt(steps, run.wrapsAt[0]).status == LoopStatus::Provisional);
    const Step& dropped = stepBefore(steps, run.wrapsAt[1]);
    CHECK(dropped.status == LoopStatus::Seeded);
    CHECK(dropped.cause == LoopCause::NoMatch);
    const Step& again = stepAt(steps, run.wrapsAt[1]);
    CHECK(again.status == LoopStatus::Provisional);
    CHECK(again.lastAudioWrap == run.wrapsAt[1] + song.latency);
    CHECK(again.checkFrom >= run.wrapsAt[1] + song.latency);
    CHECK(again.checkFrom < run.wrapsAt[1] + song.latency + 100);
    CHECK(rig.tracker.status() == LoopStatus::Confirmed);
    CHECK(rig.tracker.correlation() >= 0.999);
    // A window at the wrap block, one loop back, holds the end of the first pass.
    CHECK(correlationAt(run.audio, run.wrapsAt[1], rig.tracker.windowLength(), kPass) < 0.5);
}

TEST_CASE("LoopTracker: behind a latent slot a seek's audio comes L later and the next check waits for it", "[t301][looptracker]")
{
    // M20: behind a plugin of latency L the PPQ jumps at a seek L samples before the audio of the new place arrives,
    // just as it wraps L early. Once an early wrap has shown L (12,000 here), the seek's audio starts L after its jump,
    // and the next loop's first window waits until the audio one loop back comes from the new place.
    Song song;
    song.latency = 12'000;
    const std::int64_t seekAt = kPass + 100'000; // beat 4.86 of the second pass, on to beat 6
    song.seeks = {{seekAt, 6.0}};
    song.total = 800'000;
    const Run run = generate(song);
    REQUIRE(run.wrapsAt.size() == 2);
    Rig rig;
    const std::vector<Step> steps = trace(run, rig);
    CHECK(stepHolding(steps, seekAt - 1).status == LoopStatus::Confirmed);
    CHECK(stepHolding(steps, seekAt - 1).audioStart == 12'000);
    const Step& seek = stepAt(steps, seekAt);
    CHECK(seek.change.kind == TagTable::Change::Kind::Jump);
    const Step& after = stepAfter(steps, seekAt);
    CHECK(after.status == LoopStatus::Seeded);
    CHECK(after.cause == LoopCause::Seek);
    CHECK(after.audioStart == seekAt + 12'000);

    // The next wrap, seen L early: its first window comes a loop after the new place's audio began.
    const Step& again = stepAt(steps, run.wrapsAt[1]);
    CHECK(again.change.earlyWrap);
    CHECK(again.status == LoopStatus::Provisional);
    CHECK(again.lastAudioWrap == run.wrapsAt[1] + 12'000);
    CHECK(again.checkFrom == seekAt + 12'000 + kPass + 2'467); // + 2 + 1 + 50 ms + 64
    int noMatch = 0;
    for (const Step& s : steps)
        if (s.cause == LoopCause::NoMatch)
            ++noMatch;
    CHECK(noMatch == 0);
    CHECK(rig.tracker.status() == LoopStatus::Confirmed);
    CHECK(rig.tracker.decidedAt() == again.checkFrom + rig.tracker.windowLength());
    CHECK(rig.tracker.correlation() >= 0.999);
    // Timed from the PPQ's jump instead, the window would reach one loop back into the old place: no match.
    CHECK(correlationAt(run.audio, seekAt + kPass + 2'467, rig.tracker.windowLength(), kPass) < 0.5);
}

TEST_CASE("LoopTracker: a provisional loop is confirmed on repeating input and dropped on a user seek back", "[t301][looptracker]")
{
    const std::int64_t wrap1 = kPass; // round(329,142.857)
    Song song;
    song.total = 760'000;

    SECTION("with loop points: the seek is not the loop's wrap")
    {
        // From beat 13 of the second pass back to beat 6.
        const std::int64_t seekAt = wrap1 + static_cast<std::int64_t>(std::llround(13.0 / kBps140));
        song.seeks = {{seekAt, 6.0}};
        const Run run = generate(song);
        Rig rig;
        const std::vector<Step> steps = trace(run, rig);
        const Step& wrap = stepAt(steps, wrap1);
        CHECK(wrap.status == LoopStatus::Provisional);
        // The decision falls on the window's last sample, whatever the blocks.
        const std::int64_t decided = wrap.checkFrom + rig.tracker.windowLength();
        CHECK(stepBefore(steps, decided - 1).status == LoopStatus::Provisional);
        CHECK(stepHolding(steps, decided - 1).status == LoopStatus::Confirmed);
        const Step& confirmed = stepHolding(steps, decided);
        CHECK(confirmed.status == LoopStatus::Confirmed);
        CHECK(confirmed.decidedAt == decided);
        CHECK(confirmed.correlation >= 0.999);
        CHECK(stepHolding(steps, seekAt - 1).status == LoopStatus::Confirmed);
        const Step& seek = stepAt(steps, seekAt);
        CHECK(seek.change.kind == TagTable::Change::Kind::Jump);
        CHECK_FALSE(seek.change.hostLoopWrap);
        // 6.6.5: the jump is a seek once the mismatch persists into the next block; it is dated where it happened.
        CHECK(seek.status == LoopStatus::Confirmed);
        CHECK(seek.cause == LoopCause::None);
        CHECK(seek.seekPending);
        const Step& after = stepAfter(steps, seekAt);
        CHECK_FALSE(after.seekPending);
        CHECK(after.change.kind == TagTable::Change::Kind::None);
        CHECK(after.status == LoopStatus::Seeded);
        CHECK(after.cause == LoopCause::Seek);
        CHECK(after.audioStart == seekAt);
        CHECK_FALSE(rig.tracker.looping());
        CHECK(rig.tracker.status() == LoopStatus::Seeded);
        // The confirmed loop is remembered for the next play's pre-roll.
        CHECK(rig.tracker.memory().valid);
        CHECK(rig.tracker.memory().lengthBeats == 16.0);
    }
    SECTION("with loop points, before the audio has confirmed it")
    {
        const std::int64_t seekAt = wrap1 + 1'200; // 25 ms after the wrap
        song.seeks = {{seekAt, 6.0}};
        const Run run = generate(song);
        REQUIRE(run.wrapsAt.size() == 2);
        const std::int64_t nextWrap = run.wrapsAt[1]; // beat 16 again, 10 beats after the seek
        Rig rig;
        const std::vector<Step> steps = trace(run, rig);
        CHECK(stepAt(steps, wrap1).status == LoopStatus::Provisional);
        const Step& seek = stepAt(steps, seekAt);
        CHECK(seek.status == LoopStatus::Provisional);
        CHECK(seek.cause == LoopCause::None);
        const Step& after = stepAfter(steps, seekAt);
        CHECK(after.status == LoopStatus::Seeded);
        CHECK(after.cause == LoopCause::Seek);
        CHECK(after.checkFrom == -1);
        CHECK(after.decidedAt == -1);
        CHECK(after.audioStart == seekAt);
        int confirmedEarly = 0;
        for (const Step& s : steps)
            if (s.w0 < nextWrap && s.status == LoopStatus::Confirmed)
                ++confirmedEarly;
        CHECK(confirmedEarly == 0);
        // The transport goes on looping, so its next wrap starts a new provisional loop (the PRIMING line keeps the
        // cause), which the audio confirms once a whole loop has played since the seek.
        const Step& again = stepAt(steps, nextWrap);
        CHECK(again.status == LoopStatus::Provisional);
        CHECK(again.cause == LoopCause::Seek);
        CHECK(again.checkFrom >= seekAt + kPass);
        CHECK(rig.tracker.status() == LoopStatus::Confirmed);
        CHECK(rig.tracker.decidedAt() > nextWrap);
        CHECK(rig.tracker.cause() == LoopCause::None);
        CHECK(rig.tracker.memory().valid);
    }
    SECTION("with loop points, inside the comparison window: audio from after the seek is never compared")
    {
        // The first window is [331,610, 334,010) and the seek's block runs past its end. While the jump waits to show
        // whether it persists, the window takes no audio from after it; then the seek drops the loop undecided.
        const std::int64_t seekAt = 333'900;
        song.seeks = {{seekAt, 6.0}};
        const Run run = generate(song);
        REQUIRE(run.wrapsAt.size() == 2);
        Rig rig;
        const std::vector<Step> steps = trace(run, rig);
        CHECK(stepAt(steps, wrap1).checkFrom == 331'610);
        const Step& seek = stepAt(steps, seekAt);
        REQUIRE(seek.w0 + seek.frames > 334'010);
        CHECK(seek.status == LoopStatus::Provisional);
        CHECK(seek.decidedAt == -1);
        const Step& after = stepAfter(steps, seekAt);
        CHECK(after.status == LoopStatus::Seeded);
        CHECK(after.cause == LoopCause::Seek);
        CHECK(after.checkFrom == -1);
        int decidedEarly = 0;
        for (const Step& s : steps)
            if (s.w0 < run.wrapsAt[1] && (s.decidedAt != -1 || s.status == LoopStatus::Confirmed))
                ++decidedEarly;
        CHECK(decidedEarly == 0);
        // Compared there, the 2,290 samples before the seek would have carried the window past 0.9.
        CHECK(correlationAt(run.audio, 331'610, rig.tracker.windowLength(), kPass) > 0.9);
    }
    SECTION("without loop points: the seek back shows another span, and the new span runs out without a wrap")
    {
        song.loopPoints = false;
        const std::int64_t seekAt = wrap1 + static_cast<std::int64_t>(std::llround(13.0 / kBps140));
        song.seeks = {{seekAt, 6.0}};
        const Run run = generate(song);
        Rig rig;
        const std::vector<Step> steps = trace(run, rig);
        CHECK(stepHolding(steps, seekAt - 1).status == LoopStatus::Confirmed);
        const Step& seek = stepAt(steps, seekAt);
        CHECK(seek.cause == LoopCause::SpanChanged);
        CHECK(seek.status == LoopStatus::Provisional);
        CHECK(seek.source == LoopSource::ObservedWrap);
        CHECK(seek.lengthBeats == 7.0);
        // Beat 13 passes without a wrap: not a loop after all.
        const std::int64_t beyond = seekAt + static_cast<std::int64_t>(std::llround(7.1 / kBps140));
        const Step& after = stepHolding(steps, beyond);
        CHECK(after.status == LoopStatus::None);
        CHECK(after.cause == LoopCause::NoWrap);
    }
}

TEST_CASE("LoopTracker: a one-block PPQ glitch is not a seek", "[t301][looptracker]")
{
    // 6.6.5: a jump counts as a seek only if the mismatch persists into the next block. One block whose PPQ is a 16th
    // ahead, with the next block back on the old trajectory, leaves the loop as it was. FL 26.2's PPQ never did this
    // (M15); the rule is for hosts that do, and it is the rule the engine's own seek detection follows.
    Song song;
    song.total = 2 * kPass + 120'000;
    Run run = generate(song);
    REQUIRE(run.wrapsAt.size() == 2);
    // The first playing block at or after w gets a PPQ a 16th too far; returns where it starts.
    const auto glitchAt = [&](std::int64_t w)
    {
        for (Block& b : run.blocks)
            if (b.w0 >= w && b.host.playing)
            {
                b.host.ppq += 0.25;
                return b.w0;
            }
        return std::int64_t{-1};
    };

    SECTION("while the loop is confirmed")
    {
        const std::int64_t g = glitchAt(400'000);
        REQUIRE(g > 0);
        Rig rig;
        const std::vector<Step> steps = trace(run, rig);
        // The table sees both jumps, there and back.
        CHECK(stepAt(steps, g).change.kind == TagTable::Change::Kind::Jump);
        CHECK(stepAfter(steps, g).change.kind == TagTable::Change::Kind::Jump);
        CHECK(stepHolding(steps, g - 1).status == LoopStatus::Confirmed);
        CHECK(stepAt(steps, g).status == LoopStatus::Confirmed);
        CHECK(stepAt(steps, g).seekPending);
        CHECK(stepAfter(steps, g).status == LoopStatus::Confirmed);
        CHECK_FALSE(stepAfter(steps, g).seekPending);
        CHECK(dropsIn(steps) == 0);
        CHECK(rig.tracker.status() == LoopStatus::Confirmed);
        CHECK(rig.tracker.wraps() == 2);
        CHECK(rig.tracker.audioStart() == 0);
    }
    SECTION("inside the comparison window: the decision still falls on the window's last sample")
    {
        const std::int64_t g = glitchAt(332'500);
        REQUIRE(g > 331'610);
        REQUIRE(g < 333'000);
        Rig rig;
        const std::vector<Step> steps = trace(run, rig);
        CHECK(stepAt(steps, g).status == LoopStatus::Provisional);
        CHECK(dropsIn(steps) == 0);
        CHECK(rig.tracker.status() == LoopStatus::Confirmed);
        CHECK(rig.tracker.decidedAt() == 334'010);
        CHECK(rig.tracker.correlation() >= 0.999);
    }
    SECTION("near the loop's end, where a 16th too far is past the end")
    {
        const std::int64_t g = glitchAt(kPass + static_cast<std::int64_t>(std::llround(15.85 / kBps140)));
        REQUIRE(g > 0);
        REQUIRE(g < run.wrapsAt[1]);
        Rig rig;
        const std::vector<Step> steps = trace(run, rig);
        CHECK(stepAt(steps, g).change.reportedPpq > 16.05);
        CHECK(dropsIn(steps) == 0);
        CHECK(stepAt(steps, run.wrapsAt[1]).status == LoopStatus::Confirmed);
        CHECK(rig.tracker.wraps() == 2);
    }
    SECTION("on a host with 1024-sample blocks")
    {
        // A host that cuts fixed blocks and wraps inside them: by the next block the old trajectory has run on a whole
        // block, 0.05 beat, more than the threshold, so the return is judged against where it would be by then.
        Song fixed;
        fixed.split = false;
        fixed.buffer = 1024;
        fixed.total = 2 * kPass + 120'000;
        Run fixedRun = generate(fixed);
        REQUIRE(fixedRun.wrapsAt.size() == 2);
        std::int64_t g = -1;
        for (Block& b : fixedRun.blocks)
            if (b.w0 >= 400'000 && b.host.playing)
            {
                b.host.ppq += 0.25;
                g = b.w0;
                break;
            }
        REQUIRE(g > 0);
        Rig rig;
        const std::vector<Step> steps = trace(fixedRun, rig);
        CHECK(stepAt(steps, g).frames == 1024);
        CHECK(stepAt(steps, g).seekPending);
        CHECK(dropsIn(steps) == 0);
        CHECK(rig.tracker.status() == LoopStatus::Confirmed);
        CHECK(rig.tracker.wraps() == 2);
    }
    SECTION("the same jump carried on by the next block is a seek, dated at the jump")
    {
        std::int64_t g = -1;
        for (Block& b : run.blocks)
            if (b.w0 >= 400'000 && b.host.playing && b.w0 < run.wrapsAt[1])
            {
                g = g < 0 ? b.w0 : g;
                b.host.ppq += 0.25;
            }
        REQUIRE(g > 0);
        Rig rig;
        const std::vector<Step> steps = trace(run, rig);
        CHECK(stepAt(steps, g).status == LoopStatus::Confirmed);
        CHECK(stepAt(steps, g).cause == LoopCause::None);
        const Step& after = stepAfter(steps, g);
        CHECK(after.change.kind == TagTable::Change::Kind::None);
        CHECK(after.status == LoopStatus::Seeded);
        CHECK(after.cause == LoopCause::Seek);
        CHECK(after.audioStart == g);
    }
}

TEST_CASE("LoopTracker: Re-prime while a jump is held starts over at the flush", "[t301][looptracker]")
{
    // Re-prime flushes the ring at w (6.6.4). A seek still held for the next block came before the flush, so it must
    // not move the play's audio start back before w.
    Song song;
    const std::int64_t seekAt = kPass + static_cast<std::int64_t>(std::llround(13.0 / kBps140));
    song.seeks = {{seekAt, 6.0}};
    song.total = 760'000;
    const Run run = generate(song);
    Rig rig;
    std::int64_t flushAt = -1;
    drive(run, rig.table, rig.tracker, rig.ring,
          [&](const Block& b, const TagTable::Change&)
          {
              if (b.w0 != seekAt)
                  return;
              CHECK(rig.tracker.seekPending());
              flushAt = b.w0 + b.frames;
              rig.tracker.reprime(flushAt);
              CHECK_FALSE(rig.tracker.seekPending());
          });
    REQUIRE(flushAt > seekAt);
    CHECK(rig.tracker.audioStart() == flushAt);
    CHECK(rig.tracker.cause() == LoopCause::Reprime);
    CHECK_FALSE(rig.tracker.memory().valid);
}

TEST_CASE("LoopTracker: audio that does not repeat drops the provisional loop", "[t301][looptracker]")
{
    Song song;
    song.freshEachPass = true;
    song.total = kPass + 60'000;
    const Run run = generate(song);
    Rig rig;
    const std::vector<Step> steps = trace(run, rig);
    const Step& wrap = stepAt(steps, kPass);
    CHECK(wrap.status == LoopStatus::Provisional);
    const std::int64_t decided = wrap.checkFrom + rig.tracker.windowLength();
    const Step& dropped = stepHolding(steps, decided);
    CHECK(dropped.status == LoopStatus::Seeded);
    CHECK(dropped.cause == LoopCause::NoMatch);
    CHECK(dropped.decidedAt == decided);
    CHECK(dropped.correlation < 0.3);
    CHECK_FALSE(rig.tracker.memory().valid);
}

TEST_CASE("LoopTracker: passes that correlate at 0.85 are refused and at 0.95 confirmed", "[t301][looptracker]")
{
    // The 0.9 threshold of 6.6.4, from both sides: each pass is the clip plus new noise, so consecutive passes
    // correlate at 1 - m^2.
    for (const double target : {0.85, 0.95})
    {
        INFO("correlation between passes " << target);
        Song song;
        song.freshMix = std::sqrt(1.0 - target);
        song.total = kPass + 60'000;
        const Run run = generate(song);
        Rig rig;
        (void)trace(run, rig);
        CHECK(std::abs(rig.tracker.correlation() - target) < 0.03);
        CHECK(rig.tracker.decidedAt() > kPass);
        if (target < LoopTracker::kConfirmCorrelation)
        {
            CHECK(rig.tracker.status() == LoopStatus::Seeded);
            CHECK(rig.tracker.cause() == LoopCause::NoMatch);
        }
        else
        {
            CHECK(rig.tracker.status() == LoopStatus::Confirmed);
        }
    }
}

TEST_CASE("LoopTracker: a window silent on both sides decides nothing and the next one decides", "[t301][looptracker]")
{
    // Silence one loop apart proves nothing either way: a window below -90 dBFS now and one loop back is inconclusive,
    // and the next 50 ms is tried. The loop opens with 5,000 samples (104 ms) of silence, so its first window after a
    // whole pass, [331,610, 334,010), lies inside the silence in both passes.
    Song song;
    song.total = 2 * kPass + 60'000;
    Run run = generate(song);
    REQUIRE(run.wrapsAt.size() == 2);
    const auto silence = [&](std::int64_t from)
    {
        for (std::int64_t w = from; w < from + 5'000; ++w)
            run.audio[static_cast<std::size_t>(w)] = 0.0f;
    };

    SECTION("silent at the start of every pass")
    {
        silence(0);
        for (const std::int64_t wrap : run.wrapsAt)
            silence(wrap);
        Rig rig;
        const std::vector<Step> steps = trace(run, rig);
        CHECK(stepAt(steps, kPass).checkFrom == 331'610);
        // The block holding the window's last sample: undecided, and the next window starts where it ended.
        const Step& first = stepHolding(steps, 334'009);
        CHECK(first.status == LoopStatus::Provisional);
        CHECK(first.cause == LoopCause::None);
        CHECK(first.decidedAt == -1);
        CHECK(first.checkFrom == 334'010);
        CHECK(dropsIn(steps) == 0);
        CHECK(rig.tracker.status() == LoopStatus::Confirmed);
        CHECK(rig.tracker.decidedAt() == 336'410);
        CHECK(rig.tracker.correlation() >= 0.999);
    }
    SECTION("quiet but not silent, about -80 dBFS on both sides: the first window decides")
    {
        // Only windows below -90 dBFS prove nothing: a loop 63 dB down (uniform noise at +/-1.8e-4, a mean square of
        // 1e-8 a channel) is still compared, and confirmed by the first window.
        for (float& x : run.audio)
            x *= 7.0e-4f;
        Rig rig;
        const std::vector<Step> steps = trace(run, rig);
        CHECK(stepAt(steps, kPass).checkFrom == 331'610);
        const Step& first = stepHolding(steps, 334'009);
        CHECK(first.status == LoopStatus::Confirmed);
        CHECK(first.decidedAt == 334'010);
        CHECK(rig.tracker.correlation() >= 0.999);
    }
    SECTION("silent in the second pass only: the audio stopped repeating")
    {
        silence(kPass);
        Rig rig;
        const std::vector<Step> steps = trace(run, rig);
        const Step& first = stepHolding(steps, 334'009);
        CHECK(first.status == LoopStatus::Seeded);
        CHECK(first.cause == LoopCause::NoMatch);
        CHECK(first.decidedAt == 334'010);
    }
}

TEST_CASE("LoopTracker: FL's wrap offsets and clamped wraps keep one loop", "[t301][looptracker]")
{
    // M4: 0.14, 0.29 and 0.43 sample past the loop start, then four wraps clamped to it, 0.143 to 0.429 sample early.
    Song song;
    song.total = 8 * kPass + 20'000;
    const Run run = generate(song);
    REQUIRE(run.wrapsAt.size() == 8);
    Rig rig;
    const std::vector<Step> steps = trace(run, rig);
    int dropped = 0;
    int notLooping = 0;
    int otherLambda = 0;
    for (const Step& s : steps)
    {
        if (s.cause != LoopCause::None)
            ++dropped;
        if (s.w0 >= run.wrapsAt[0])
        {
            if (s.status != LoopStatus::Provisional && s.status != LoopStatus::Confirmed)
                ++notLooping;
            if (fixDistance(s.lambda, kLambda140) >= 1e-9)
                ++otherLambda;
        }
    }
    CHECK(dropped == 0);
    CHECK(notLooping == 0);
    CHECK(otherLambda == 0);
    CHECK(rig.tracker.status() == LoopStatus::Confirmed);
    CHECK(rig.tracker.wraps() == 8);
    CHECK(rig.tracker.lastAudioWrap() == run.wrapsAt.back());
}

TEST_CASE("LoopTracker: a pass one sample short of round(Lambda) is found by the whole lags around it", "[t301][looptracker]")
{
    // M4: FL places its passes on whole samples, 329,142 or 329,143 apart around the 329,142.857 period. Started at beat
    // 8 of the 4-bar loop, the first wrap comes at 164,571 and the loop's clip began 164,571 samples before the start,
    // so the audio after the wrap repeats 329,142 samples later: round(Lambda) - 1. The whole lags within 2 samples of
    // round(Lambda) find it in the first window after a whole pass; round(Lambda) alone and the exact lag do not.
    Song song;
    song.startPpq = 8.0;
    song.total = 2 * kPass + 60'000;
    const Run run = generate(song);
    REQUIRE(run.wrapsAt.size() == 2);
    CHECK(run.wrapsAt[0] == 164'571);
    Rig rig;
    const std::vector<Step> steps = trace(run, rig);
    const Step& wrap = stepAt(steps, run.wrapsAt[0]);
    CHECK(wrap.status == LoopStatus::Provisional);
    CHECK(wrap.checkFrom == 331'610); // a whole pass after the start, + 2 + 1 + 50 ms + 64
    CHECK(dropsIn(steps) == 0);
    const LoopTracker& t = rig.tracker;
    CHECK(t.status() == LoopStatus::Confirmed);
    CHECK(t.decidedAt() == 334'010);
    CHECK(t.correlation() >= 0.999);
    CHECK(t.wraps() == 2);
    // Over that window the audio repeats at 329,142 samples, not at round(Lambda).
    const std::int64_t from = t.decidedAt() - t.windowLength();
    CHECK(correlationAt(run.audio, from, t.windowLength(), kPass - 1) > 0.999);
    CHECK(correlationAt(run.audio, from, t.windowLength(), kPass) < 0.1);
}

TEST_CASE("LoopTracker: FL's 14-sample PPQ step after a wrap is not a seek", "[t301][looptracker]")
{
    // M15: outside wraps and seeks FL's PPQ stayed within 0.0199 sample of the running count, except in the block after
    // the 2e loop wrap, where the tempo fell from 150 to 140.013: +14.0052 samples (0.29 ms). The tag table records the
    // step; the tracker's seek threshold, the larger of 10 ms and 2.5 ticks (6.6.5), keeps the loop. Here the PPQ runs
    // 14.0052 samples ahead from the block after the first wrap to the second wrap.
    Song song;
    song.total = 3 * kPass + 60'000;
    Run run = generate(song);
    REQUIRE(run.wrapsAt.size() == 3);
    std::int64_t stepFrom = -1;
    for (Block& b : run.blocks)
        if (b.w0 > run.wrapsAt[0] && b.w0 < run.wrapsAt[1] && b.host.playing)
        {
            stepFrom = stepFrom < 0 ? b.w0 : stepFrom;
            b.host.ppq += 14.0052 * kBps140;
        }
    REQUIRE(stepFrom > run.wrapsAt[0]);
    Rig rig;
    const std::vector<Step> steps = trace(run, rig);
    const Step& stepped = stepAt(steps, stepFrom);
    CHECK(stepped.change.kind == TagTable::Change::Kind::Jump);
    CHECK(std::abs((stepped.change.reportedPpq - stepped.change.expectedPpq) / kBps140 - 14.0052) < 1e-6);
    CHECK_FALSE(stepped.seekPending); // not even held as a possible seek
    int notLooping = 0;
    for (const Step& s : steps)
        if (s.w0 >= run.wrapsAt[0] && !(s.status == LoopStatus::Provisional || s.status == LoopStatus::Confirmed))
            ++notLooping;
    CHECK(dropsIn(steps) == 0);
    CHECK(notLooping == 0);
    CHECK(rig.tracker.status() == LoopStatus::Confirmed);
    CHECK(rig.tracker.wraps() == 3);
    CHECK(rig.tracker.audioStart() == 0);
    CHECK(fixDistance(rig.tracker.lambda(), kLambda140) < 1e-9);
}

TEST_CASE("LoopTracker: a step below the larger of 10 ms and 2.5 host ticks is not a seek", "[t301][looptracker]")
{
    // 6.6.5: a PPQ jump is a transport move only beyond the larger of 10 ms and 2.5 host ticks. At 60 BPM, 10 ms is
    // 0.01 beat, and 2.5 ticks are 0.026 beat at 96 PPQ or 0.0026 beat at 960 PPQ (setHostTicksPerBeat). A pass after
    // the loop was confirmed the PPQ steps forward and stays there; the run ends before the next wrap.
    struct Case
    {
        double ticksPerBeat;
        double stepBeats;
        bool seek;
    };
    for (const Case c : {Case{96.0, 0.02, false}, Case{960.0, 0.005, false}, Case{960.0, 0.02, true}})
    {
        INFO(c.ticksPerBeat << " PPQ, a step of " << c.stepBeats << " beat");
        Song song;
        song.bpm = 60.0;
        song.ticksPerBeat = c.ticksPerBeat;
        song.total = 768'000 + 400'000; // 16 beats at 60 BPM is 768,000 samples
        Run run = generate(song);
        REQUIRE(run.wrapsAt.size() == 1);
        std::int64_t from = -1;
        for (Block& b : run.blocks)
            if (b.w0 >= 1'000'000 && b.host.playing)
            {
                from = from < 0 ? b.w0 : from;
                b.host.ppq += c.stepBeats;
            }
        REQUIRE(from > 0);
        Rig rig(20.0);
        rig.tracker.setHostTicksPerBeat(c.ticksPerBeat);
        const std::vector<Step> steps = trace(run, rig);
        CHECK(stepHolding(steps, from - 1).status == LoopStatus::Confirmed);
        CHECK(stepAt(steps, from).change.kind == TagTable::Change::Kind::Jump);
        CHECK(stepAt(steps, from).seekPending == c.seek);
        CHECK(rig.tracker.status() == (c.seek ? LoopStatus::Seeded : LoopStatus::Confirmed));
        CHECK(rig.tracker.cause() == (c.seek ? LoopCause::Seek : LoopCause::None));
        CHECK(rig.tracker.audioStart() == (c.seek ? from : 0));
    }
}

TEST_CASE("LoopTracker: a pattern switch drops the loop with its cause and the next wrap re-primes", "[t301][looptracker]")
{
    // M4: switching to a 2-bar pattern at beat 4.04 kept the position and changed only the loop points; the next wrap
    // came at beat 8.
    Song song;
    song.switchAt = kPass + static_cast<std::int64_t>(std::llround(4.039111 / kBps140));
    song.switchEnd = 8.0;
    song.total = 700'000;
    const Run run = generate(song);
    REQUIRE(run.wrapsAt.size() >= 3);
    Rig rig;
    const std::vector<Step> steps = trace(run, rig);
    CHECK(stepHolding(steps, song.switchAt - 1).status == LoopStatus::Confirmed);
    const Step& switched = stepAt(steps, song.switchAt);
    CHECK(switched.change.kind == TagTable::Change::Kind::None);
    CHECK(switched.status == LoopStatus::Seeded);
    CHECK(switched.cause == LoopCause::HostLoopChanged);
    CHECK(switched.lengthBeats == 8.0);
    const Step& next = stepAt(steps, run.wrapsAt[1]);
    CHECK(next.status == LoopStatus::Provisional);
    CHECK(next.lengthBeats == 8.0);
    CHECK(fixDistance(next.lambda, exactRatio(23'040'000, 140)) < 1e-9);
    CHECK(rig.tracker.status() == LoopStatus::Confirmed);
    CHECK(rig.tracker.lengthBeats() == 8.0);
}

TEST_CASE("LoopTracker: a typed length is confirmed by the audio or shows LOOP NOT REPEATING", "[t301][looptracker]")
{
    // Live's Session view: clip loops are invisible to plugins, the PPQ runs straight on, and no loop points come
    // (6.6.4 source 3). The audio repeats every 4 bars.
    Song song;
    song.ppqWraps = false;
    song.loopPoints = false;
    song.total = kPass + 300'000;
    const Run run = generate(song);
    REQUIRE(run.wrapsAt.empty());

    SECTION("4 bars, right")
    {
        Rig rig;
        rig.tracker.setSetting(LoopTracker::Setting::Typed, 4.0, 4.0);
        const std::vector<Step> steps = trace(run, rig);
        CHECK(steps.front().status == LoopStatus::Provisional);
        CHECK(steps.front().source == LoopSource::Typed);
        CHECK(fixDistance(steps.front().lambda, kLambda140) < 1e-9);
        CHECK(rig.tracker.status() == LoopStatus::Confirmed);
        CHECK(rig.tracker.correlation() >= 0.999);
        CHECK(rig.tracker.decidedAt() > kPass);
    }
    SECTION("3 bars, wrong")
    {
        Rig rig;
        rig.tracker.setSetting(LoopTracker::Setting::Typed, 3.0, 4.0);
        (void)trace(run, rig);
        CHECK(rig.tracker.status() == LoopStatus::NotRepeating);
        CHECK(rig.tracker.cause() == LoopCause::NoMatch);
        CHECK(rig.tracker.lengthBeats() == 12.0);
    }
    SECTION("off")
    {
        Rig rig;
        rig.tracker.setSetting(LoopTracker::Setting::Off);
        const std::vector<Step> steps = trace(run, rig);
        for (const Step& s : steps)
            CHECK(s.status == LoopStatus::None);
    }
}

TEST_CASE("LoopTracker: the confirmed loop is remembered for pre-roll and Re-prime forgets it", "[t301][looptracker]")
{
    Song song;
    song.total = kPass + 60'000;
    const Run run = generate(song);
    Rig rig;
    (void)trace(run, rig);
    REQUIRE(rig.tracker.status() == LoopStatus::Confirmed);
    const LoopMemory& m = rig.tracker.memory();
    CHECK(m.valid);
    CHECK(m.startPpq == 0.0);
    CHECK(m.lengthBeats == 16.0);
    CHECK(m.source == LoopSource::HostPoints);
    CHECK(m.hostLoop);
    CHECK(m.hostLoopStartPpq == 0.0);
    CHECK(m.hostLoopEndPpq == 16.0);

    // A start within one tick of its start, or up to 2.5 ticks early (behind a latent slot FL raises the playing flag
    // about two ticks early, at PPQ -0.0209, M20), with the same loop points.
    CHECK(rig.tracker.startsAtMemory(playingWith(0.0, 140.0, true)));
    CHECK(rig.tracker.startsAtMemory(playingWith(1.0 / 96.0, 140.0, true)));
    CHECK(rig.tracker.startsAtMemory(playingWith(-0.020854, 140.0, true)));
    CHECK_FALSE(rig.tracker.startsAtMemory(playingWith(-0.03, 140.0, true)));
    CHECK_FALSE(rig.tracker.startsAtMemory(playingWith(0.02, 140.0, true)));
    CHECK_FALSE(rig.tracker.startsAtMemory(playingWith(4.0, 140.0, true)));
    CHECK_FALSE(rig.tracker.startsAtMemory(playingWith(0.0, 140.0, true, 0.0, 8.0))); // another pattern
    CHECK_FALSE(rig.tracker.startsAtMemory(playingWith(0.0, 140.0, false)));

    rig.tracker.reprime(song.total);
    CHECK_FALSE(rig.tracker.memory().valid);
    CHECK(rig.tracker.cause() == LoopCause::Reprime);
    CHECK_FALSE(rig.tracker.looping());
    CHECK(rig.tracker.audioStart() == song.total);
}

TEST_CASE("LoopTracker: the loop memory outlives a stop, the next start and a restart", "[t301][looptracker]")
{
    // 6.6.4: the memory is for the next play's pre-roll, so the stop, the stopped blocks after it (FL's PPQ goes to the
    // restart position in the stop block, M2), the next start and restart() (prepare, a ring change) all keep it. Only
    // Re-prime forgets it (the case above). The start is plain, or behind a latent slot, where FL raises the playing flag
    // 429 samples (about two ticks) before the song starts, at PPQ -0.020854 (M20).
    Song song;
    song.stop = kPass + 60'000;
    song.total = song.stop + 20 * 1024;
    const Run run = generate(song);
    for (const double startPpq : {0.0, -0.020854})
    {
        INFO("the next start at PPQ " << startPpq);
        Rig rig;
        const std::vector<Step> steps = trace(run, rig);
        REQUIRE(stepBefore(steps, song.stop).status == LoopStatus::Confirmed);
        REQUIRE_FALSE(run.blocks.back().host.playing);

        // Stopped, twenty blocks on.
        const auto remembered = [&rig](const char* when)
        {
            INFO(when);
            const LoopMemory& m = rig.tracker.memory();
            CHECK(m.valid);
            CHECK(m.startPpq == 0.0);
            CHECK(m.lengthBeats == 16.0);
            CHECK(m.hostLoop);
            CHECK(m.hostLoopStartPpq == 0.0);
            CHECK(m.hostLoopEndPpq == 16.0);
        };
        remembered("stopped");
        const HostPosition start = playingWith(startPpq, 140.0, true);
        CHECK(rig.tracker.startsAtMemory(start));

        // The next start, at the loop's start with the same loop points.
        const std::int64_t w = song.total;
        const TagTable::Change change = rig.table.write(w, 1024, start);
        CHECK(change.kind == TagTable::Change::Kind::Start);
        rig.tracker.observe(change, start, 1024);
        remembered("after the start");
        CHECK(rig.tracker.startsAtMemory(start));

        // restart(), as a prepare or a ring change does it: the play is forgotten, the memory is not.
        rig.tracker.restart(w + 1024);
        remembered("after restart()");
        CHECK(rig.tracker.startsAtMemory(start));
        // A start elsewhere, or with other loop points, is not the remembered loop's.
        CHECK_FALSE(rig.tracker.startsAtMemory(playingWith(4.0, 140.0, true)));
        CHECK_FALSE(rig.tracker.startsAtMemory(playingWith(startPpq, 140.0, true, 0.0, 8.0)));
    }
}

TEST_CASE("LoopTracker: a start inside the loop waits for a whole pass before comparing", "[t301][looptracker]")
{
    // Started at beat 6: the first pass is partial, so one loop before the first wrap there is no song audio. The
    // comparison waits until the audio one loop back belongs to this play.
    Song song;
    song.startPpq = 6.0;
    song.total = 2 * kPass + 60'000;
    const Run run = generate(song);
    Rig rig;
    const std::vector<Step> steps = trace(run, rig);
    const Step& wrap = stepAt(steps, run.wrapsAt[0]);
    CHECK(wrap.status == LoopStatus::Provisional);
    CHECK(wrap.checkFrom >= static_cast<std::int64_t>(std::ceil(run.lambda)));
    CHECK(correlationAt(run.audio, run.wrapsAt[0], rig.tracker.windowLength(), kPass) < 0.1);
    CHECK(rig.tracker.status() == LoopStatus::Confirmed);
    CHECK(rig.tracker.correlation() >= 0.999);
}

TEST_CASE("LoopTracker: the tempo must hold for a whole loop", "[t301][looptracker]")
{
    Song song;
    song.total = kPass + 60'000;
    const Run run = generate(song);
    Rig rig;
    (void)trace(run, rig);
    REQUIRE(rig.tracker.looping());
    std::int64_t w = song.total;
    CHECK(rig.tracker.tempoSteady(w));

    // The tempo moves to 140.5: Lambda follows, and the loop is not steady for one loop.
    TagTable::Change none;
    none.at = w;
    const double ppq = rig.table.at(w - 1).ppq + kBps140;
    rig.tracker.observe(none, playingWith(ppq, 140.5, true), 512);
    CHECK_FALSE(rig.tracker.tempoSteady(w));
    CHECK(fixDistance(rig.tracker.lambda(), LoopTracker::samplesFor(16.0, kFs, 140.5)) < 1e-12);
    const std::int64_t lambda = rig.tracker.lambda().i + 1;
    CHECK_FALSE(rig.tracker.tempoSteady(w + lambda - 1));
    CHECK(rig.tracker.tempoSteady(w + lambda));

    // FL's tempo automation moves in ticks of 0.012 to 0.013 BPM (M15): one such step is a tempo change as well, so a
    // ramp never counts as steady.
    Rig ramp;
    (void)trace(run, ramp);
    REQUIRE(ramp.tracker.tempoSteady(song.total));
    TagTable::Change step;
    step.at = song.total;
    ramp.tracker.observe(step, playingWith(ramp.table.at(song.total - 1).ppq + kBps140, 140.013, true), 512);
    CHECK_FALSE(ramp.tracker.tempoSteady(song.total));
    CHECK(fixDistance(ramp.tracker.lambda(), LoopTracker::samplesFor(16.0, kFs, 140.013)) < 1e-12);
}

TEST_CASE("LoopTracker: a loop longer than the ring is never checked", "[t301][looptracker]")
{
    // Lambda must fit in the corridor with a second to spare (6.6.4): 329,143 + 48,000 samples.
    Song song;
    song.total = 2 * kPass + 60'000;
    const Run run = generate(song);
    Rig rig(7.5); // 360,000 samples
    const std::vector<Step> steps = trace(run, rig);
    CHECK_FALSE(rig.tracker.fitsRing());
    CHECK(stepAt(steps, run.wrapsAt[0]).status == LoopStatus::Provisional);
    for (const Step& s : steps)
        CHECK(s.checkFrom == -1);
    CHECK(rig.tracker.status() == LoopStatus::Provisional);
    CHECK(rig.tracker.decidedAt() == -1);
}

TEST_CASE("LoopTracker: decisions fall on the same samples whatever the blocks", "[t301][looptracker]")
{
    // 6.6.5's invariant: FL-like blocks, the same with 3,000 extra splits, and feeding before or after the ring push.
    Song song;
    song.latency = 1024;
    song.total = 2 * kPass + 60'000;
    const Run plain = generate(song);
    std::uint64_t state = 5;
    for (int i = 0; i < 3000; ++i)
        song.extraEdges.push_back(static_cast<std::int64_t>(testaudio::nextUniform(state) * static_cast<double>(song.total)));
    const Run split = generate(song);

    Rig a;
    Rig b;
    Rig c;
    (void)trace(plain, a);
    (void)trace(split, b);
    (void)trace(split, c, true);
    for (const Rig* r : {&b, &c})
    {
        CHECK(r->tracker.status() == a.tracker.status());
        CHECK(r->tracker.decidedAt() == a.tracker.decidedAt());
        CHECK(r->tracker.correlation() == a.tracker.correlation());
        CHECK(r->tracker.lastAudioWrap() == a.tracker.lastAudioWrap());
        CHECK(r->tracker.lambda() == a.tracker.lambda());
        CHECK(r->tracker.audioStart() == a.tracker.audioStart());
    }
    CHECK(a.tracker.status() == LoopStatus::Confirmed);
}

TEST_CASE("LoopTracker: the exact fractional lag confirms a loop that whole lags cannot", "[t301][looptracker]")
{
    // 4 bars at 141 BPM is 326,808.51 samples: an exactly periodic loop of 6 to 18 kHz harmonics matches itself at the
    // fractional lag only. FL's whole-sample passes are covered by the whole lags; this host's are not.
    Song song;
    song.bpm = 141.0;
    song.split = false;
    song.buffer = 512;
    song.periodicHarmonics = true;
    song.harmonicsMinHz = 6000.0;
    song.harmonicsMaxHz = 18000.0;
    song.total = 326'809 + 80'000;
    const Run run = generate(song);
    Rig rig;
    (void)trace(run, rig);
    CHECK(rig.tracker.status() == LoopStatus::Confirmed);
    CHECK(rig.tracker.correlation() >= 0.99);
    // The best whole lag over the same window falls short of 0.9.
    REQUIRE(rig.tracker.decidedAt() > 326'811 + rig.tracker.windowLength());
    const std::int64_t from = rig.tracker.decidedAt() - rig.tracker.windowLength();
    double best = -1.0;
    for (std::int64_t lag = 326'806; lag <= 326'811; ++lag)
        best = std::max(best, correlationAt(run.audio, from, rig.tracker.windowLength(), lag));
    CHECK(best < 0.9);
}

TEST_CASE("LoopTracker: observe and feed never allocate", "[t301][looptracker]")
{
    Song song;
    song.latency = 1024;
    song.total = 2 * kPass + 60'000;
    const Run run = generate(song);
    // The same with a one-block glitch and a seek: jumps held, then cancelled or confirmed.
    Song moving = song;
    moving.seeks = {{kPass + 100'000, 6.0}};
    Run held = generate(moving);
    for (Block& b : held.blocks)
        if (b.w0 >= 380'000 && b.host.playing)
        {
            b.host.ppq += 0.25;
            break;
        }
    Rig rig;
    Rig heldRig;
    test::AllocationCounter counter;
    drive(run, rig.table, rig.tracker, rig.ring);
    drive(held, heldRig.table, heldRig.tracker, heldRig.ring);
    CHECK(counter.allocations() == 0);
    CHECK(rig.tracker.status() == LoopStatus::Confirmed);
    CHECK(heldRig.tracker.cause() == LoopCause::Seek);
    CHECK(heldRig.tracker.audioStart() == kPass + 100'000 + 1024);
}
