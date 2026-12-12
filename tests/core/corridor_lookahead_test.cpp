// The lookahead, BANK and the fader's reach (T3.03; DESIGN 6.6.1, 6.6.2, 6.6.3, 13.3 "Corridor", 13.4 #4 and #15):
//   - after a start or a seek the output is silent for LA while the bank fills, then plays from the first note with
//     LA banked (PRE-ROLL); the voice that played before fades out before it reaches the new place's audio, and reads
//     none of it;
//   - the offline rule: d0 = L_D while the lookahead is not reported, L_D + LA while it is, because FL trims exactly
//     the reported latency from the export's head [FL 26.2 M5]; a MASTER-role render (the speed ignored) is then the
//     input delayed by L_D + LA, bit for bit;
//   - a reported lookahead keeps a bus aligned while stopped, through a start and through a stop; it is capped at 0.5 s;
//   - BANK counts down: the bank's lifetime at the current speed, and the fader's reach;
//   - the output does not depend on the blocks through the silent starts and seeks.

#include "deck_harness.h"
#include "loop_test_support.h"

#include "spool_core/CorridorEngine.h"
#include "spool_core/Units.h"

#include "spool_testaudio/Blocks.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

using namespace spool;
using namespace spool::test::deck;

namespace
{
    const double kFast = units::centsFromRatio(15.0 / 14.0);
    const double kSlow = units::centsFromRatio(14.0 / 15.0);
    constexpr std::size_t kL = CorridorEngine::kLatency;
    constexpr std::size_t kT = 2400;  // the sag, 50 ms
    constexpr std::size_t kOut = 576; // the fast-attack law's fade out, 12 ms

    std::size_t seconds(double s)
    {
        return static_cast<std::size_t>(std::llround(s * kFs));
    }

    // Exactly zero on both channels over [begin, end): the count of samples that are not.
    std::size_t nonZero(const Stereo& x, std::size_t begin, std::size_t end)
    {
        std::size_t count = 0;
        for (std::size_t n = begin; n < end; ++n)
            if (x.left[n] != 0.0f || x.right[n] != 0.0f)
                ++count;
        return count;
    }

    // Noise from `from` on, silence before it.
    Stereo noiseFrom(std::size_t frames, std::size_t from, std::uint64_t seed)
    {
        Stereo in = noise(frames, seed);
        for (std::size_t n = 0; n < from; ++n)
        {
            in.left[n] = 0.0f;
            in.right[n] = 0.0f;
        }
        return in;
    }

    // Output samples until a head with `bank` meets the near wall at the rate r: bank / (r - 1) less half the sag, then
    // the sag itself (6.6.3).
    double wallIn(double bank, double r)
    {
        const double lead = bank / (r - 1.0) - static_cast<double>(kT) / 2.0;
        return (lead > 0.0 ? lead : 0.0) + static_cast<double>(kT);
    }

    // A run of FL 26.2's transport (loop_test_support.h) through an engine with a lookahead: the output, and the status
    // after each block with the sample it ends before.
    struct Played
    {
        Stereo out;
        std::vector<std::pair<std::int64_t, CorridorStatus>> after;

        [[nodiscard]] const CorridorStatus& holding(std::int64_t w) const
        {
            for (const auto& [end, status] : after)
                if (end > w)
                    return status;
            return after.back().second;
        }
    };

    Played playRun(const spool::test::loop::Run& run, double lookahead, double speedCents)
    {
        CorridorEngine engine;
        engine.prepare(kFs, 2048);
        engine.ringMailbox().offer(std::make_unique<SourceRing>(CorridorEngine::ringFramesFor(20.0, kFs)));
        Played p;
        p.out = Stereo(run.audio.size());
        for (const spool::test::loop::Block& b : run.blocks)
        {
            DeckTransport t;
            t.playing = b.host.playing;
            t.hasPpq = b.host.hasPpq;
            t.ppq = b.host.ppq;
            t.hasTempo = b.host.hasTempo;
            t.bpm = b.host.bpm;
            t.looping = b.host.hasLoop;
            t.loopStartPpq = b.host.loopStartPpq;
            t.loopEndPpq = b.host.loopEndPpq;
            DeckControls c;
            c.speedCents = speedCents;
            c.tape = true;
            c.lookaheadSeconds = lookahead;
            const float* x = run.audio.data() + b.w0;
            const auto at = static_cast<std::size_t>(b.w0);
            engine.process(x, x, p.out.left.data() + at, p.out.right.data() + at, b.frames, t, c);
            p.after.emplace_back(b.w0 + b.frames, engine.status());
        }
        return p;
    }
}

TEST_CASE("Lookahead: a start is silent for LA then plays from the first note with LA banked", "[corridor][lookahead][t303]")
{
    // 6.6.2: "After a start or a seek in real time, the output is silent for LA while the bank fills, then plays; the
    // bank then lasts LA / (r - 1)." The input is silent before the start, so everything before the first note is zero;
    // the first note comes L_D + LA after the start (THRU's L_D, then LA), and BANK counts down from LA.
    const std::size_t S = 9600;
    const std::size_t la = seconds(0.5);
    const std::size_t first = S + kL + la; // the first note
    Session s;
    s.frames = seconds(8.0);
    s.playing0 = false;
    s.transport = {{S, true}};
    s.lookahead0 = 0.5;
    s.speed0 = kFast;
    s.probes = {S + 100, first, first + 4800};
    const Stereo in = noiseFrom(s.frames, S, 41);
    const Result r = run(s, in, spool::testaudio::fixedBlocks(s.frames, 512));
    const double rate = 15.0 / 14.0;

    CHECK(r.allocations == 0);
    CHECK(nonZero(r.out, 0, first) == 0);
    CHECK(powerDb(r.out, first, first + 4800) > -20.0);

    const CorridorStatus& filling = r.at(S + 100);
    CHECK(filling.state == CorridorState::PreRoll);
    CHECK(filling.stateSince == static_cast<std::int64_t>(S));
    CHECK(filling.preRoll == static_cast<std::int64_t>(la));
    CHECK_FALSE(filling.preRollLoop);
    CHECK(filling.preRollLeft == static_cast<std::int64_t>(first - (S + 100)));
    CHECK(filling.bank == static_cast<double>(la));
    CHECK(filling.lastDiscontinuity == static_cast<std::int64_t>(S));
    CHECK(filling.lookahead == static_cast<std::int64_t>(la));
    CHECK(filling.playedRate == 1.0);

    // At the first note the bank is LA, whole.
    const CorridorStatus& note = r.at(first);
    CHECK(note.bank == static_cast<double>(la));
    CHECK(note.preRollLeft == 0);

    // Then BANK, counting down at (r - 1) a sample, with its lifetime beside it.
    const CorridorStatus& banking = r.at(first + 4800);
    CHECK(banking.state == CorridorState::Bank);
    CHECK(banking.stateSince == static_cast<std::int64_t>(first));
    CHECK(std::abs(banking.bank - (static_cast<double>(la) - (rate - 1.0) * 4800.0)) < 1e-6);
    CHECK(std::abs(static_cast<double>(banking.bankLeft) - wallIn(banking.bank, rate)) <= 1.0);
    CHECK(banking.reachMaxRate == CorridorEngine::kMaxRatio);
    CHECK_FALSE(banking.reachUnlimited);
    CHECK(banking.ringFullIn == -1);

    // The bank runs LA / (r - 1) less the sag, from the first note, within one sample; then STARVED: the input at 1.00x,
    // and nothing above 1.00x can be honoured.
    const CorridorStatus& last = r.last();
    REQUIRE(last.sags == 1);
    const double expected = static_cast<double>(la) / (rate - 1.0) - static_cast<double>(kT) / 2.0;
    INFO("sag after " << (last.sagStartedAt - static_cast<std::int64_t>(first)) << " samples, expected " << expected);
    CHECK(std::abs(static_cast<double>(last.sagStartedAt - static_cast<std::int64_t>(first)) - expected) <= 1.0);
    CHECK(last.state == CorridorState::Starved);
    CHECK(last.bank == 0.0);
    CHECK(last.bankLeft == 0);
    CHECK(last.reachMaxRate == 1.0);
    CHECK(last.wallViolations == 0);
    const auto landed = static_cast<std::size_t>(last.sagStartedAt + last.sagLength);
    CHECK(firstDifference(r.out, delayed(in, kL), landed) == kNone);
}

TEST_CASE("Lookahead: the stopped output fades out before the silence and the song is never heard early", "[corridor][lookahead][t303]")
{
    // The head that played while stopped sits L_D behind the newest input: at the start it fades out over the L_D
    // samples it still has before the song (the fast-attack law, cut to that length), so it never plays the song's
    // first samples, which the new head plays after the silence. Without the cut, the song's first 10 ms would be heard
    // at the start, fading, LA before the song itself.
    const std::size_t S = 9600;
    const std::size_t la = seconds(0.25);
    Session s;
    s.frames = seconds(1.0);
    s.playing0 = false;
    s.transport = {{S, true}};
    s.lookahead0 = 0.25;
    const Stereo in = noise(s.frames, 42);
    const Result r = run(s, in, spool::testaudio::fixedBlocks(s.frames, 512));

    // While stopped: THRU's delay.
    CHECK(firstDifference(r.out, delayed(in, kL), 0, S) == kNone);
    // The fade: the stopped head's last L_D samples, at the fade's gains.
    std::size_t wrongGain = 0;
    for (std::size_t k = 0; k < kL; ++k)
    {
        const CorridorEngine::Gains g = CorridorEngine::resyncGains(static_cast<std::int64_t>(k), kL, kL);
        const double left = g.out * in.left[S - kL + k];
        const double right = g.out * in.right[S - kL + k];
        if (std::abs(r.out.left[S + k] - left) > 1e-6 || std::abs(r.out.right[S + k] - right) > 1e-6)
            ++wrongGain;
    }
    CHECK(wrongGain == 0);
    // Then nothing until the first note, which is the song's first sample at L_D + LA.
    CHECK(nonZero(r.out, S + kL, S + kL + la) == 0);
    CHECK(r.out.left[S + kL + la] == in.left[S]);
    CHECK(r.out.right[S + kL + la] == in.right[S]);
    CHECK(firstDifference(r.out, delayed(in, kL + la), S + kL + la) == kNone);
    CHECK(r.last().state == CorridorState::Locked);
}

TEST_CASE("Lookahead: a seek is silent until the new place then plays it with LA banked", "[corridor][lookahead][t303]")
{
    // 6.6.2 and 6.6.5: a seek resyncs, and the bank refills: the head goes to d0 = L_D + LA, but the audio there belongs
    // to the old place (or was heard already), so it waits in silence until the new place's first sample and plays it
    // with LA banked. At ratio 1 the output is then the input d0 late again. The seek's jump is at S and persists into
    // the next block (6.6.5), which starts at S + 512: the resync starts there and the old voice fades out over 12 ms.
    const std::size_t S = seconds(2.0);
    const std::size_t la = seconds(0.5);
    const std::size_t d0 = kL + la;
    const std::size_t confirmed = S + 512;
    Session s;
    s.frames = seconds(4.0);
    s.lookahead0 = 0.5;
    s.seeks = {{S, 64.0}};
    s.seekBlock = 512;
    s.probes = {confirmed + 1024};
    const Stereo in = noise(s.frames, 43);
    const Result r = run(s, in, spool::testaudio::fixedBlocks(s.frames, 512));

    CHECK(r.allocations == 0);
    // The play's own start: silent for L_D + LA, then the input d0 late, until the seek's resync.
    CHECK(nonZero(r.out, 0, d0) == 0);
    CHECK(firstDifference(r.out, delayed(in, d0), d0, confirmed) == kNone);
    // The old place fades out, then silence until the new place's first sample, heard d0 after its input.
    CHECK(nonZero(r.out, confirmed + kOut, S + d0) == 0);
    CHECK(firstDifference(r.out, delayed(in, d0), S + d0) == kNone);

    const CorridorStatus& after = r.at(confirmed + 1024);
    CHECK(after.seeks == 1);
    CHECK(after.lastDiscontinuity == static_cast<std::int64_t>(S));
    CHECK(after.state == CorridorState::PreRoll);
    CHECK(after.preRoll == static_cast<std::int64_t>(la));
    CHECK_FALSE(after.preRollLoop);
    CHECK(after.preRollLeft == static_cast<std::int64_t>(S + d0 - (confirmed + 1024)));
    CHECK(r.last().state == CorridorState::Locked);
    CHECK(r.last().wallViolations == 0);
}

TEST_CASE("Lookahead: a seek near the wall fades the old voice out before the new place and reads none of it", "[corridor][lookahead][t303]")
{
    // The head spends a 0.25 s bank at 15/14. The seek's jump comes at S, where 546 samples are left, and is confirmed by
    // the next block, 512 samples on: the outgoing voice is then 63.4 samples short of the new place, so its fade is cut
    // to 60 samples, and its kernel (34 samples either side at this rate) must read nothing at or after S, which the head
    // plays after the silence. The old place is silent and the new place loud, so anything read early would show.
    const std::size_t la = seconds(0.25);
    const std::size_t first = kL + la;
    const std::size_t S = first + 14 * (la - 546);
    Session s;
    s.frames = S + seconds(1.0);
    s.lookahead0 = 0.25;
    s.speed0 = kFast;
    s.seeks = {{S, 64.0}};
    s.seekBlock = 512;
    s.probes = {S + 512 + 64};
    const Stereo in = noiseFrom(s.frames, S, 53);
    const Result r = run(s, in, spool::testaudio::fixedBlocks(s.frames, 512));

    const CorridorStatus& resync = r.at(S + 512 + 64);
    CHECK(resync.seeks == 1);
    CHECK(resync.state == CorridorState::PreRoll);
    CHECK(resync.sags == 0);
    CHECK(nonZero(r.out, 0, S + kL + la) == 0);
    CHECK(powerDb(r.out, S + kL + la, S + kL + la + 4800) > -20.0);
    CHECK(r.last().wallViolations == 0);
}

TEST_CASE("Lookahead: behind a latent plugin a start's silence runs from the song's first note", "[corridor][lookahead][t303]")
{
    // FL 26.2 M20: behind a plugin of latency L the Deck's playing flag rises up to 429 samples before the song's audio
    // reaches it, at a PPQ that far below 0. The silence runs from the song's first note: the head plays it L_D + LA after
    // it arrives, with LA banked, and plays nothing of the samples before it at the speed-up.
    const std::int64_t la = 12000;
    spool::test::loop::Song song;
    song.looping = false;
    song.loopPoints = false;
    song.latency = 12000;
    song.total = 120000;
    const spool::test::loop::Run run = spool::test::loop::generate(song);
    const std::int64_t note = run.deckStart + 429;
    const std::int64_t first = note + static_cast<std::int64_t>(kL) + la;
    const Played p = playRun(run, 0.25, kFast);
    CHECK(nonZero(p.out, 0, static_cast<std::size_t>(first)) == 0);
    CHECK(powerDb(p.out, static_cast<std::size_t>(first), static_cast<std::size_t>(first + 2400)) > -30.0);
    const CorridorStatus& filling = p.holding(run.deckStart + 100);
    CHECK(filling.state == CorridorState::PreRoll);
    CHECK(filling.preRollLeft == first - filling.written); // the head waits L_D + LA behind, until the note
    const CorridorStatus& bank = p.holding(first + 100);
    CHECK(bank.state == CorridorState::Bank);
    CHECK(bank.stateSince == first);
}

TEST_CASE("Lookahead: behind a latent plugin a seek's silence runs until the new place's audio", "[corridor][lookahead][t303]")
{
    // M20: behind a latent plugin FL moves the PPQ L samples before the audio, so after a seek the old place's audio still
    // arrives for L samples; L is known from the loop's early wrap (T3.01). The silence runs until the new place's audio,
    // which the head plays L_D + LA after it arrives: the input d0 late again, bit for bit, at ratio 1.
    const std::int64_t L = 12000;
    const std::int64_t d0 = static_cast<std::int64_t>(kL) + 12000;
    const std::int64_t jump = 400000;
    spool::test::loop::Song song;
    song.latency = L;
    song.seeks = {{jump, 4.0}};
    song.total = 520000;
    const spool::test::loop::Run run = spool::test::loop::generate(song);
    const Played p = playRun(run, 0.25, 0.0);
    Stereo in(run.audio.size());
    in.left = run.audio;
    in.right = run.audio;

    // The jump block ends where the block that confirms the seek starts (6.6.5): the resync starts there.
    std::int64_t confirmed = -1;
    for (const auto& [end, status] : p.after)
        if (confirmed < 0 && end > jump)
            confirmed = end;
    REQUIRE(confirmed > jump);
    const CorridorStatus& resync = p.holding(confirmed + 100);
    CHECK(resync.seeks == 1);
    CHECK(resync.lastDiscontinuity == jump);
    CHECK(resync.state == CorridorState::PreRoll);
    CHECK(firstDifference(p.out, delayed(in, static_cast<std::size_t>(d0)), 30000, static_cast<std::size_t>(confirmed)) == kNone);
    CHECK(nonZero(p.out, static_cast<std::size_t>(confirmed) + kOut, static_cast<std::size_t>(jump + L + d0)) == 0);
    CHECK(firstDifference(p.out, delayed(in, static_cast<std::size_t>(d0)), static_cast<std::size_t>(jump + L + d0)) == kNone);
}

TEST_CASE("Lookahead: an offline render ignores an unreported lookahead and keeps a reported one as delay", "[corridor][lookahead][t303]")
{
    // 6.6.1 [FL 26.2 M5]: FL removes exactly the reported latency from the export's head ("Trim PDC silence"). A
    // reported lookahead must therefore stay real delay in a render: d0 = L_D + LA, so the export starts at the song's
    // first sample. An unreported one is ignored (d0 = L_D), so an export is never shifted by a lookahead left set for
    // auditioning. The render starts at S, as FL's does, with silence at the input before it.
    const std::size_t S = 4800;
    const std::size_t la = seconds(0.25);
    Session s;
    s.frames = seconds(2.0);
    s.playing0 = false;
    s.transport = {{S, true}};
    s.offline = true;
    s.lookahead0 = 0.25;
    s.probes = {seconds(1.0)};
    const Stereo in = noiseFrom(s.frames, S, 44);

    SECTION("not reported: the input L_D late, from the first note")
    {
        s.speed0 = 0.0;
        const Result r = run(s, in, spool::testaudio::fixedBlocks(s.frames, 512));
        CHECK(r.at(seconds(1.0)).restLag == static_cast<std::int64_t>(kL));
        CHECK(r.at(seconds(1.0)).preRoll == 0);
        CHECK(firstDifference(r.out, delayed(in, kL)) == kNone);
    }
    SECTION("reported, TAPE at unity (the EFFECT role): the input L_D + LA late, from the first note")
    {
        s.report = true;
        s.speed0 = 0.0;
        const Result r = run(s, in, spool::testaudio::fixedBlocks(s.frames, 512));
        CHECK(r.at(seconds(1.0)).restLag == static_cast<std::int64_t>(kL + la));
        CHECK(r.at(seconds(1.0)).state == CorridorState::Locked);
        CHECK(firstDifference(r.out, delayed(in, kL + la)) == kNone);
    }
    SECTION("reported, a MASTER-role render with a held speed: the speed ignored, the input L_D + LA late")
    {
        s.report = true;
        s.speed0 = 1200.0 * std::log2(150.0 / 140.0);
        s.ignoreSpeed = true;
        const Result r = run(s, in, spool::testaudio::fixedBlocks(s.frames, 512));
        const CorridorStatus& st = r.at(seconds(1.0));
        CHECK(st.restLag == static_cast<std::int64_t>(kL + la));
        CHECK(st.requestedRate == 1.0);
        CHECK(st.state == CorridorState::Locked);
        CHECK(firstDifference(r.out, delayed(in, kL + la)) == kNone);
        CHECK(r.allocations == 0);
    }
    SECTION("reported, a MASTER-role render with a held speed and a typed loop: no loop pre-roll either")
    {
        // A typed loop pre-rolls every start (6.6.4), but never in a MASTER-role render, where the speed is ignored: a
        // 4-bar loop's pre-roll at 15/14, (Lambda + 1 beat) / 15 + 20 ms = 0.51 s, is longer than LA, so it would
        // start FL's trimmed file 0.26 s late.
        s.report = true;
        s.speed0 = 1200.0 * std::log2(150.0 / 140.0);
        s.ignoreSpeed = true;
        s.loopSetting = LoopTracker::Setting::Typed;
        s.typedLoopBars = 4.0;
        const Result r = run(s, in, spool::testaudio::fixedBlocks(s.frames, 512));
        const CorridorStatus& st = r.at(seconds(1.0));
        CHECK(st.restLag == static_cast<std::int64_t>(kL + la));
        CHECK(st.requestedRate == 1.0);
        CHECK(st.state == CorridorState::Locked);
        CHECK(r.last().preRolls == 0);
        CHECK(firstDifference(r.out, delayed(in, kL + la)) == kNone);
        CHECK(r.allocations == 0);
    }
}

TEST_CASE("Lookahead: the speed ignored while playing goes back to rest and stays the delayed input", "[corridor][lookahead][t303]")
{
    // A MASTER-role render found while TAPE plays behind (detector 2 or 3, 6.8.4): with the speed ignored the head goes
    // back to rest behind the fast-attack crossfade, and from then on the output is the input d0 late, bit for bit. The
    // flag comes with the block that starts at switchAt (a multiple of the 512-sample blocks).
    const std::size_t switchAt = 94 * 512;
    Session s;
    s.frames = seconds(2.0);
    s.speed0 = -200.0;
    const Stereo in = noise(s.frames, 45);

    // The same session twice: the flag from switchAt on is a second session continuing the first, so drive it by hand.
    CorridorEngine engine;
    engine.prepare(kFs, 512);
    engine.ringMailbox().offer(makeRing(s));
    Stereo out(s.frames);
    for (std::size_t at = 0; at < s.frames; at += 512)
    {
        const int frames = static_cast<int>(std::min<std::size_t>(512, s.frames - at));
        DeckTransport t;
        t.playing = true;
        t.hasTempo = true;
        t.bpm = 140.0;
        t.hasPpq = true;
        t.ppq = static_cast<double>(at) * 140.0 / (60.0 * kFs);
        DeckControls c;
        c.tape = true;
        c.speedCents = s.speed0;
        c.ignoreSpeed = at >= switchAt;
        engine.process(in.left.data() + at, in.right.data() + at, out.left.data() + at, out.right.data() + at, frames, t, c);
    }
    CHECK(engine.status().requestedRate == 1.0);
    CHECK(engine.status().state == CorridorState::Locked);
    CHECK(engine.status().lag == 0.0);
    CHECK(firstDifference(out, delayed(in, kL), switchAt + kOut) == kNone);
    CHECK(firstDifference(out, delayed(in, kL), switchAt - 9600, switchAt) != kNone); // it was behind before
}

TEST_CASE("Lookahead: a reported lookahead keeps a bus aligned while stopped and through a start and a stop", "[corridor][lookahead][t303]")
{
    // 6.6.1 [rev-dsp F18]: with the lookahead reported the host compensates L_D + LA for this track, so the head rests
    // at L_D + LA stopped as well as playing: the output is the input that late, bit for bit, before the start, after
    // the start's silent fill and through the stop, where nothing moves.
    const std::size_t S = seconds(1.0);
    const std::size_t E = seconds(2.5);
    const std::size_t la = seconds(0.25);
    const std::size_t d0 = kL + la;
    Session s;
    s.frames = seconds(4.0);
    s.playing0 = false;
    s.transport = {{S, true}, {E, false}};
    s.lookahead0 = 0.25;
    s.report = true;
    s.probes = {seconds(0.5), seconds(2.0), seconds(3.0)};
    const Stereo in = noise(s.frames, 46);
    const Result r = run(s, in, spool::testaudio::fixedBlocks(s.frames, 512));

    for (const std::size_t at : s.probes)
        CHECK(r.at(at).restLag == static_cast<std::int64_t>(d0));
    // Stopped: the head settles at d0 behind the stop law's 10 ms crossfade, then the input d0 late.
    CHECK(firstDifference(r.out, delayed(in, d0), 480, S) == kNone);
    // The start: the stopped head fades out over 12 ms, silence until the song's first sample d0 late, then the input
    // d0 late, through the stop and after it.
    CHECK(nonZero(r.out, S + kOut, S + d0) == 0);
    CHECK(firstDifference(r.out, delayed(in, d0), S + d0) == kNone);
    CHECK(r.at(seconds(3.0)).state == CorridorState::Stopped);
    CHECK(r.last().wallViolations == 0);
}

TEST_CASE("Lookahead: a reported lookahead is capped at 0.5 s and an unreported one is not", "[corridor][lookahead][t303]")
{
    // 6.6.2 [FL 26.2 M5]: a reportable lookahead stays far below any loop length; at 12 and 30 s FL gave later slots a
    // wrong PPQ. While reported, LA is at most 0.5 s; unreported, the setting's 60 s range stands.
    struct Case
    {
        double seconds;
        bool report;
        std::size_t applied;
        bool capped;
    };
    for (const Case& c : {Case{2.0, true, seconds(0.5), true}, Case{2.0, false, seconds(2.0), false},
                          Case{0.25, true, seconds(0.25), false}, Case{0.5, true, seconds(0.5), false}})
    {
        INFO(c.seconds << " s, reported " << c.report);
        Session s;
        s.frames = seconds(1.0);
        s.playing0 = false;
        s.transport = {{seconds(0.5), true}};
        s.lookahead0 = c.seconds;
        s.report = c.report;
        s.probes = {seconds(0.25), seconds(0.75)};
        const Stereo in = noise(s.frames, 47);
        const Result r = run(s, in, spool::testaudio::fixedBlocks(s.frames, 512));
        const CorridorStatus& playing = r.at(seconds(0.75));
        CHECK(playing.lookahead == static_cast<std::int64_t>(c.applied));
        CHECK(playing.lookaheadCapped == c.capped);
        CHECK(playing.restLag == static_cast<std::int64_t>(kL + c.applied));
        CHECK(r.at(seconds(0.25)).restLag == static_cast<std::int64_t>(c.report ? kL + c.applied : kL));
    }
}

TEST_CASE("Lookahead: the bank's lifetime and the fader's reach", "[corridor][lookahead][t303]")
{
    // 6.6.3 and 8.8 [rev-pu PU16]: the fader shades what cannot be honoured now, with the bank's lifetime beside it.
    // "BANK 0.62 s = 8.7 s left" is 0.62 s at 15/14; "2.00 s covers 0:16" is 2 s at 125 -> 140.
    CHECK(std::abs(CorridorEngine::bankLifetime(0.62 * kFs, 15.0 / 14.0) / kFs - 8.68) < 1e-9);
    CHECK(std::floor(CorridorEngine::bankLifetime(2.0 * kFs, 1.12) / kFs) == 16.0);
    CHECK(CorridorEngine::bankLifetime(kFs, 1.0) == std::numeric_limits<double>::infinity());
    CHECK(CorridorEngine::bankLifetime(kFs, 0.9) == std::numeric_limits<double>::infinity());

    SECTION("LOCKED with nothing banked: a speed-up cannot be honoured")
    {
        Session s;
        s.frames = seconds(0.5);
        s.probes = {seconds(0.25)};
        const Result r = run(s, noise(s.frames, 48), spool::testaudio::fixedBlocks(s.frames, 512));
        const CorridorStatus& st = r.at(seconds(0.25));
        CHECK(st.state == CorridorState::Locked);
        CHECK(st.reachMaxRate == 1.0);
        CHECK_FALSE(st.reachUnlimited);
        CHECK(st.bankLeft == -1);
        CHECK(st.ringFullIn == -1);
    }
    SECTION("LOCKED at a lookahead: the bank is there to spend")
    {
        Session s;
        s.frames = seconds(1.0);
        s.lookahead0 = 0.25;
        s.probes = {seconds(0.75)};
        const Result r = run(s, noise(s.frames, 49), spool::testaudio::fixedBlocks(s.frames, 512));
        const CorridorStatus& st = r.at(seconds(0.75));
        CHECK(st.state == CorridorState::Locked);
        CHECK(st.bank == static_cast<double>(seconds(0.25)));
        CHECK(st.reachMaxRate == CorridorEngine::kMaxRatio);
        CHECK(st.bankLeft == -1); // not above 1.00x
    }
    SECTION("PRE-ROLL: the lifetime counts from the first note")
    {
        Session s;
        s.frames = seconds(0.5);
        s.playing0 = false;
        s.transport = {{4800, true}};
        s.lookahead0 = 0.25;
        s.speed0 = kFast;
        s.probes = {4800 + 2048};
        const Result r = run(s, noise(s.frames, 50), spool::testaudio::fixedBlocks(s.frames, 512));
        const CorridorStatus& st = r.at(4800 + 2048);
        CHECK(st.state == CorridorState::PreRoll);
        CHECK(st.reachMaxRate == CorridorEngine::kMaxRatio);
        const double expected = static_cast<double>(st.preRollLeft) + wallIn(static_cast<double>(seconds(0.25)), 15.0 / 14.0);
        CHECK(std::abs(static_cast<double>(st.bankLeft) - expected) <= 1.0);
    }
    SECTION("BEHIND: the time until the ring is full")
    {
        Session s;
        s.frames = seconds(2.0);
        s.speed0 = kSlow;
        s.corridorFrames = static_cast<std::int64_t>(seconds(20.0));
        s.probes = {seconds(1.5)};
        const Result r = run(s, noise(s.frames, 51), spool::testaudio::fixedBlocks(s.frames, 512));
        const CorridorStatus& st = r.at(seconds(1.5));
        CHECK(st.state == CorridorState::Behind);
        const double d = st.lag + static_cast<double>(st.restLag);
        const double expected = (static_cast<double>(seconds(20.0)) - d) / (1.0 - 14.0 / 15.0);
        CHECK(std::abs(static_cast<double>(st.ringFullIn) - expected) <= 1.0);
        CHECK(st.bankLeft == -1);
        CHECK(st.reachMaxRate == CorridorEngine::kMaxRatio); // the slow-down banked audio a speed-up can spend
    }
}

TEST_CASE("Lookahead: five block partitions give identical output through the silent starts and seeks", "[corridor][lookahead][t303]")
{
    // 6.6.5's invariant with the lookahead: the starts' and the seek's silent fills, BANK, the sag and STARVED come at the
    // same samples whatever the blocks. The seek's jump block is the same length in every partition (Session::seekBlock),
    // so its resync starts at the same sample.
    Session s;
    s.frames = seconds(6.0);
    s.playing0 = false;
    s.transport = {{seconds(0.5), true}, {seconds(4.0), false}, {seconds(4.5), true}};
    s.seeks = {{seconds(1.5), 32.0}};
    s.seekBlock = 512;
    s.lookahead0 = 0.25;
    s.speed0 = kFast;
    s.probes = {seconds(0.6), seconds(1.0), seconds(1.6), seconds(3.0), seconds(4.6), seconds(5.5)};
    const Stereo in = noise(s.frames, 52);

    std::vector<Result> results;
    for (const auto& blocks : fivePartitions(s))
        results.push_back(run(s, in, blocks));
    const Result& first = results.front();
    CHECK(first.at(seconds(0.6)).state == CorridorState::PreRoll);
    CHECK(first.at(seconds(1.0)).state == CorridorState::Bank);
    CHECK(first.at(seconds(1.6)).state == CorridorState::PreRoll);
    CHECK(first.at(seconds(4.6)).state == CorridorState::PreRoll);
    CHECK(first.at(seconds(5.5)).state == CorridorState::Bank);
    for (std::size_t i = 0; i < results.size(); ++i)
    {
        INFO(partitionName(i));
        const Result& r = results[i];
        CHECK(r.allocations == 0);
        CHECK(firstDifference(r.out, first.out) == kNone);
        for (const std::size_t at : s.probes)
        {
            INFO("probe " << at);
            const CorridorStatus& a = r.at(at);
            const CorridorStatus& b = first.at(at);
            CHECK(a.state == b.state);
            CHECK(a.stateSince == b.stateSince);
            CHECK(a.bank == b.bank);
            CHECK(a.preRollLeft == b.preRollLeft);
            CHECK(a.bankLeft == b.bankLeft);
            CHECK(a.sagStartedAt == b.sagStartedAt);
        }
        CHECK(r.finalPosition == first.finalPosition);
    }
}
