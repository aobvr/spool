// The Deck engine's play-out at a stop in an EFFECT-role render (DESIGN 6.6.5, 6.8.4; MS3 checklist item 10, FL 26.2,
// 2026-12-12). FL ends a song's render by clearing the playing flag and, with "Leave remainder", keeps calling process()
// only while the output has sound [FL 26.2 M2, M27]. So with DeckControls::playOut set:
//   - a stop while slowed audio waits behind the head does not flush: the head plays it out at the speed it played, up
//     to the last input sample with sound (above -90 dBFS), then the stop's 10 ms fade and flush, STOPPED. Up to its end
//     the output is exactly what playing on would give, after the fade it is exact silence, and it does not depend on
//     how the blocks are cut (1, 21 and 512 samples);
//   - input that arrives after the stop (another plugin's tail) extends it to that input's last sound;
//   - back at 1.00x with a lag left over (HOLDING) it plays out at 1.00x;
//   - a start during it is a normal start: the backlog goes behind the start's crossfade;
//   - without the flag a stop flushes as 6.6.5 says, and a speed-up at the stop is the same with the flag as without.

#include "deck_harness.h"

#include "spool_core/CorridorEngine.h"
#include "spool_core/Units.h"

#include "spool_testaudio/Blocks.h"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

using namespace spool;
using namespace spool::test::deck;

namespace
{
    const double kSlow = units::centsFromRatio(14.0 / 15.0); // RESULT 140 with FL at 150: -119.44 c
    const double kFast = units::centsFromRatio(15.0 / 14.0);

    std::size_t seconds(double s)
    {
        return static_cast<std::size_t>(std::llround(s * kFs));
    }

    CorridorEngine& lengths()
    {
        static CorridorEngine engine;
        static const bool prepared = (engine.prepare(kFs, 512), true);
        (void)prepared;
        return engine;
    }

    // Noise up to `end`, exact silence from there.
    Stereo songThenSilence(std::size_t frames, std::size_t end, std::uint64_t seed)
    {
        Stereo in = noise(frames, seed);
        for (std::size_t n = end; n < frames; ++n)
        {
            in.left[n] = 0.0f;
            in.right[n] = 0.0f;
        }
        return in;
    }

    // The newest input sample above -90 dBFS on either channel, or -1.
    std::int64_t lastSoundOf(const Stereo& in)
    {
        for (std::size_t n = in.size(); n-- > 0;)
            if (std::abs(in.left[n]) > CorridorEngine::kSilence || std::abs(in.right[n]) > CorridorEngine::kSilence)
                return static_cast<std::int64_t>(n);
        return -1;
    }

    // The read head for the first output sample after a recorded status: w - (d - d0) - d0.
    double headOf(const CorridorStatus& s)
    {
        return static_cast<double>(s.written) - s.lag - static_cast<double>(s.restLag);
    }

    // The first output sample from `from` on at which a head that was at `head` there, moving `rate` a sample, has
    // passed the input sample `last`.
    std::int64_t passing(std::int64_t from, double head, double rate, std::int64_t last)
    {
        return from + static_cast<std::int64_t>(std::floor((static_cast<double>(last) - head) / rate)) + 1;
    }

    std::size_t nonZeroFrom(const Stereo& out, std::size_t from)
    {
        std::size_t count = 0;
        for (std::size_t n = from; n < out.size(); ++n)
            if (out.left[n] != 0.0f || out.right[n] != 0.0f)
                ++count;
        return count;
    }
}

TEST_CASE("Corridor: in an EFFECT render a stop plays out the slowed audio, whatever the blocks", "[corridor][transport][playout]")
{
    // 3 s at 14/15 leave about 0.2 s of input behind the head at the stop; the input is silent from the stop on.
    const std::size_t S = seconds(3.0);
    Session s;
    s.frames = seconds(3.5);
    s.offline = true;
    s.playOut = true;
    s.speed0 = kSlow;
    s.transport = {{S, false}};
    s.probes = {S + 1024};
    const Stereo in = songThenSilence(s.frames, S, 41);
    const std::int64_t last = lastSoundOf(in);
    REQUIRE(last > static_cast<std::int64_t>(S) - 8);
    REQUIRE(last < static_cast<std::int64_t>(S));

    std::vector<Result> runs;
    for (const std::size_t size : {std::size_t{1}, std::size_t{21}, std::size_t{512}})
        runs.push_back(run(s, in, spool::testaudio::fixedBlocks(s.frames, size)));
    for (std::size_t i = 0; i + 1 < runs.size(); ++i)
    {
        INFO("blocks of " << (i == 0 ? 1 : 21) << " against 512");
        CHECK(firstDifference(runs[i].out, runs.back().out) == kNone);
        CHECK(runs[i].last().stateSince == runs.back().last().stateSince);
    }
    const Result& r = runs.back();
    const double rate = units::ratioFromCents(kSlow);

    // At the stop the head is behind; while it plays out, the transport is stopped.
    const CorridorStatus& atStop = r.at(S);
    REQUIRE(atStop.state == CorridorState::Behind);
    REQUIRE(atStop.lag > 0.19 * kFs);
    const double head = headOf(atStop);
    const CorridorStatus& during = r.at(S + 1024);
    CHECK(during.playingOut);
    CHECK_FALSE(during.playing);
    CHECK(during.state == CorridorState::Behind);
    CHECK(during.stops == 1);
    CHECK(during.playOuts == 1);
    CHECK(during.playOutAt == static_cast<std::int64_t>(S));
    CHECK(during.lastSound == last);
    CHECK(std::abs(during.playOutBacklog - (static_cast<double>(last + 1) - head)) < 1e-6);
    CHECK(during.lastDiscontinuity == 0); // no flush yet

    // It ends where the head has passed the last sound: STOPPED from there, the flush at that sample.
    const std::int64_t expectedEnd = passing(static_cast<std::int64_t>(S), head, rate, last);
    const CorridorStatus& after = r.last();
    const std::int64_t end = after.stateSince;
    INFO("the play-out ended at " << end << ", expected " << expectedEnd);
    CHECK_FALSE(after.playingOut);
    CHECK(after.state == CorridorState::Stopped);
    CHECK(std::abs(end - expectedEnd) <= 1);
    CHECK(end - static_cast<std::int64_t>(S) > static_cast<std::int64_t>(seconds(0.2)));
    CHECK(after.lastDiscontinuity == end);
    CHECK(after.lag == 0.0);
    CHECK(after.playOuts == 1);
    CHECK(after.stops == 1);
    CHECK(after.wallViolations == 0);
    CHECK(r.allocations == 0);

    // Up to its end it is what playing on gives, bit for bit; after the stop's fade, exact silence.
    Session on = s;
    on.transport.clear();
    const Result played = run(on, in, spool::testaudio::fixedBlocks(s.frames, 512));
    REQUIRE(end > static_cast<std::int64_t>(S));
    CHECK(firstDifference(r.out, played.out, 0, static_cast<std::size_t>(end)) == kNone);
    CHECK(powerDb(r.out, S, static_cast<std::size_t>(end)) > -20.0);
    CHECK(nonZeroFrom(r.out, static_cast<std::size_t>(end + lengths().stopFadeLength())) == 0);
}

TEST_CASE("Corridor: without the play-out flag a stop flushes, and a speed-up is the same with it", "[corridor][transport][playout]")
{
    SECTION("the flag clear: 6.6.5's fade and flush at the stop")
    {
        const std::size_t S = seconds(3.0);
        Session s;
        s.frames = seconds(3.5);
        s.offline = true;
        s.speed0 = kSlow;
        s.transport = {{S, false}};
        s.probes = {S + 1024};
        const Stereo in = songThenSilence(s.frames, S, 42);
        const Result flushed = run(s, in, spool::testaudio::fixedBlocks(s.frames, 512));
        s.playOut = true;
        const Result playedOut = run(s, in, spool::testaudio::fixedBlocks(s.frames, 512));

        const std::size_t fade = static_cast<std::size_t>(lengths().stopFadeLength());
        CHECK(nonZeroFrom(flushed.out, S + fade) == 0);                // the backlog is gone
        CHECK(powerDb(playedOut.out, S + fade, S + 4800) > -20.0);     // the backlog plays
        const CorridorStatus& stopped = flushed.at(S + 1024);
        CHECK(stopped.state == CorridorState::Stopped);
        CHECK_FALSE(stopped.playingOut);
        CHECK(stopped.playOuts == 0);
        CHECK(stopped.lastDiscontinuity == static_cast<std::int64_t>(S));
        CHECK(stopped.lag == 0.0);
        CHECK(flushed.last().stateSince == static_cast<std::int64_t>(S));
    }

    SECTION("a speed-up spending a bank: no backlog, no play-out")
    {
        // 140 -> 150 with 0.5 s of lookahead reported, so the head rests at L_D + LA offline and spends its bank.
        const std::size_t S = seconds(1.5);
        Session s;
        s.frames = seconds(2.0);
        s.offline = true;
        s.report = true;
        s.lookahead0 = 0.5;
        s.speed0 = kFast;
        s.transport = {{S, false}};
        const Stereo in = songThenSilence(s.frames, S, 43);
        const Result without = run(s, in, spool::testaudio::fixedBlocks(s.frames, 512));
        s.playOut = true;
        const Result with = run(s, in, spool::testaudio::fixedBlocks(s.frames, 512));
        REQUIRE(with.at(S).state == CorridorState::Bank);
        CHECK(firstDifference(with.out, without.out) == kNone);
        CHECK(with.last().playOuts == 0);
        CHECK(with.last().state == CorridorState::Stopped);
    }

    SECTION("a speed-up spending a slow-down's lag: the same")
    {
        // Half speed for 1 s, then +700 c: at the stop the head is still behind rest, but the ratio is above 1.
        const std::size_t S = seconds(1.2);
        Session s;
        s.frames = seconds(2.0);
        s.offline = true;
        s.speed0 = -1200.0;
        s.speeds = {{seconds(1.0), 700.0}};
        s.transport = {{S, false}};
        const Stereo in = songThenSilence(s.frames, S, 44);
        const Result without = run(s, in, spool::testaudio::fixedBlocks(s.frames, 512));
        s.playOut = true;
        const Result with = run(s, in, spool::testaudio::fixedBlocks(s.frames, 512));
        const CorridorStatus& atStop = with.at(S);
        REQUIRE(atStop.state == CorridorState::Bank);
        REQUIRE(atStop.lag > 0.0);
        REQUIRE(atStop.requestedRate > 1.0);
        CHECK(firstDifference(with.out, without.out) == kNone);
        CHECK(with.last().playOuts == 0);
    }
}

TEST_CASE("Corridor: input that arrives after the stop extends the play-out to its last sound", "[corridor][transport][playout]")
{
    // Another plugin's tail: 0.1 s of quieter input after the stop (-40 dB), then silence. The play-out reads it too.
    const std::size_t S = seconds(3.0);
    const std::size_t tail = S + seconds(0.1);
    Session s;
    s.frames = seconds(3.6);
    s.offline = true;
    s.playOut = true;
    s.speed0 = kSlow;
    s.transport = {{S, false}};
    Stereo in = songThenSilence(s.frames, tail, 45);
    for (std::size_t n = S; n < tail; ++n)
    {
        in.left[n] *= 0.02f;
        in.right[n] *= 0.02f;
    }
    const std::int64_t last = lastSoundOf(in);
    REQUIRE(last >= static_cast<std::int64_t>(tail) - 8);

    const Result r = run(s, in, spool::testaudio::fixedBlocks(s.frames, 21));
    const double head = headOf(r.at(S));
    const std::int64_t expectedEnd = passing(static_cast<std::int64_t>(S), head, units::ratioFromCents(kSlow), last);
    const std::int64_t end = r.last().stateSince;
    INFO("the play-out ended at " << end << ", expected " << expectedEnd);
    CHECK(r.last().state == CorridorState::Stopped);
    CHECK(r.last().lastSound == last);
    CHECK(std::abs(end - expectedEnd) <= 1);

    Session on = s;
    on.transport.clear();
    const Result played = run(on, in, spool::testaudio::fixedBlocks(s.frames, 512));
    CHECK(firstDifference(r.out, played.out, 0, static_cast<std::size_t>(end)) == kNone);
    CHECK(nonZeroFrom(r.out, static_cast<std::size_t>(end + lengths().stopFadeLength())) == 0);
}

TEST_CASE("Corridor: back at 1.00x with a lag left over, the play-out is at 1.00x", "[corridor][transport][playout]")
{
    // Half speed for 1 s, then speed 0: HOLDING about 0.5 s late at 1.00x. At the stop that lag plays out at 1.00x,
    // copying samples, and ends exactly where the head passes the last sound.
    const std::size_t S = seconds(2.0);
    Session s;
    s.frames = seconds(3.2);
    s.offline = true;
    s.playOut = true;
    s.speed0 = -1200.0;
    s.speeds = {{seconds(1.0), 0.0}};
    s.transport = {{S, false}};
    const Stereo in = songThenSilence(s.frames, S, 46);
    const std::int64_t last = lastSoundOf(in);
    const Result r = run(s, in, spool::testaudio::fixedBlocks(s.frames, 512));

    const CorridorStatus& atStop = r.at(S);
    REQUIRE(atStop.state == CorridorState::Holding);
    const double head = headOf(atStop);
    REQUIRE(head == std::floor(head)); // the micro-glide has made it whole
    const std::int64_t end = r.last().stateSince;
    CHECK(r.last().state == CorridorState::Stopped);
    CHECK(r.last().playOuts == 1);
    CHECK(end == static_cast<std::int64_t>(S) + (last + 1 - static_cast<std::int64_t>(head)));

    Session on = s;
    on.transport.clear();
    const Result played = run(on, in, spool::testaudio::fixedBlocks(s.frames, 512));
    CHECK(firstDifference(r.out, played.out, 0, static_cast<std::size_t>(end)) == kNone);
    CHECK(nonZeroFrom(r.out, static_cast<std::size_t>(end + lengths().stopFadeLength())) == 0);
}

TEST_CASE("Corridor: a start during the play-out is a normal start", "[corridor][transport][playout]")
{
    // Half speed for 1 s leaves about 0.5 s of input behind the head: about 1 s of play-out. The transport starts again
    // 0.25 s into it, and a new song's audio arrives from then on. The start flushes the backlog behind its crossfade;
    // from then on the output is what a start after 6.6.5's flush gives.
    const std::size_t S = seconds(1.0);
    const std::size_t T = seconds(1.25);
    Session s;
    s.frames = seconds(2.0);
    s.offline = true;
    s.playOut = true;
    s.speed0 = -1200.0;
    s.transport = {{S, false}, {T, true}};
    Stereo in = songThenSilence(s.frames, S, 47);
    const Stereo again = noise(s.frames, 48);
    for (std::size_t n = T; n < s.frames; ++n)
    {
        in.left[n] = again.left[n];
        in.right[n] = again.right[n];
    }

    for (const std::size_t size : {std::size_t{1}, std::size_t{21}, std::size_t{512}})
    {
        INFO("blocks of " << size);
        const auto blocks = spool::testaudio::fixedBlocks(s.frames, size);
        const Result r = run(s, in, blocks);
        Session flushing = s;
        flushing.playOut = false;
        const Result flushed = run(flushing, in, blocks);

        CHECK(r.at(T).playingOut);                                       // still playing out at the start
        CHECK(powerDb(r.out, S + 4800, T) > -20.0);                      // the backlog was playing
        CHECK(powerDb(flushed.out, S + 480, T) == -400.0);              // flushed: silence until the start
        const std::size_t fade = static_cast<std::size_t>(lengths().resyncOutLength());
        CHECK(firstDifference(r.out, flushed.out, T + fade) == kNone);  // a normal start, once its crossfade is over
        CHECK(firstDifference(r.out, flushed.out, T) < T + fade);       // which the backlog went behind
        const CorridorStatus& last = r.last();
        CHECK_FALSE(last.playingOut);
        CHECK(last.playOuts == 1);
        CHECK(last.starts == 2);
        CHECK(last.stops == 1);
        CHECK(last.lastDiscontinuity == static_cast<std::int64_t>(T));
        CHECK(last.state == CorridorState::Behind);
        CHECK(last.wallViolations == 0);
        CHECK(r.allocations == 0);
    }
}

TEST_CASE("Corridor: a host reset or the flag clearing ends the play-out with the stop's flush; a PPQ move does not", "[corridor][transport][playout]")
{
    // 50 ms into a play-out of about 0.2 s: a host reset (6.6.5: a seek at once) or the flag clearing (the host left
    // offline mode) flushes it there, as the stop would have; a PPQ move while stopped is no seek (6.6.5), so the
    // play-out goes on.
    const std::size_t S = seconds(3.0);
    const std::size_t X = S + seconds(0.05);
    Session s;
    s.frames = seconds(3.5);
    s.offline = true;
    s.playOut = true;
    s.speed0 = kSlow;
    s.transport = {{S, false}};
    s.probes = {X};
    const Stereo in = songThenSilence(s.frames, S, 49);
    const auto blocks = spool::testaudio::fixedBlocks(s.frames, 21);
    const Result plain = run(s, in, blocks);
    REQUIRE(plain.last().stateSince > static_cast<std::int64_t>(X + seconds(0.1)));

    const auto flushedAtX = [&](const Result& r) {
        CHECK(r.at(X).playingOut); // the block before X still played out
        const CorridorStatus& last = r.last();
        CHECK_FALSE(last.playingOut);
        CHECK(last.state == CorridorState::Stopped);
        CHECK(last.stateSince == static_cast<std::int64_t>(X));
        CHECK(last.lastDiscontinuity == static_cast<std::int64_t>(X));
        CHECK(last.lag == 0.0);
        CHECK(firstDifference(r.out, plain.out, 0, X) == kNone);
        CHECK(nonZeroFrom(r.out, X + static_cast<std::size_t>(lengths().stopFadeLength())) == 0);
    };

    SECTION("a host reset")
    {
        s.resets = {X};
        flushedAtX(run(s, in, blocks));
    }
    SECTION("the flag clears")
    {
        s.playOuts = {{X, false}};
        flushedAtX(run(s, in, blocks));
    }
    SECTION("the PPQ moves while stopped")
    {
        s.seeks = {{X, 40.0}};
        const Result r = run(s, in, blocks);
        CHECK(firstDifference(r.out, plain.out) == kNone);
        CHECK(r.last().seeks == 0);
        CHECK(r.last().stateSince == plain.last().stateSince);
    }
}
