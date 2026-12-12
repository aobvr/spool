// The loop's pre-roll (T3.03; DESIGN 6.6.3 PRE-ROLL, 6.6.4 "Pre-roll", 13.3 "Pre-roll", 13.4 #6; PLAN MS3 checklist item
// 1): at a start at the remembered loop's start with a ratio above 1, or at any start with a typed loop, the Deck plays
// silence for (Lambda + 1 beat)(1 - 1/r) + 20 ms, then the target speed from the first note; by the time the bank runs
// out a loop and a beat are recorded, so the first splice is a normal one at the near wall and STARVED never shows.
//   - PRE-ROLL of 0.51, 0.96, 0.89 and 1.72 s (4 and 8 bars at 140 -> 150 and at 125 -> 140), then BANK and LOOP;
//   - no STARVED for 4, 8 and 16 bars at 15/14 and 1.12, on FL 26.2's transport (fl-26.2.md M4: whole-sample passes);
//   - a typed loop pre-rolls every start (Live's Session view, where the PPQ never wraps);
//   - none at a start elsewhere, at a ratio of 1 or below, or with other loop points (song or pattern mode);
//   - behind a latent plugin the playing flag comes about two ticks early, and the silence counts from the song's first
//     note [FL 26.2 M20];
//   - a lookahead longer than the pre-roll covers it;
//   - the output does not depend on the blocks.

#include "loop_slip_support.h"

#include "spool_core/CorridorEngine.h"
#include "spool_core/LoopTracker.h"
#include "spool_core/Units.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

using namespace spool;
using namespace spool::test::slip;
using spool::test::loop::Block;
using spool::test::loop::generate;
using spool::test::loop::Run;
using spool::test::loop::Song;

namespace
{
    constexpr std::int64_t kL = CorridorEngine::kLatency;

    double cents(double ratio)
    {
        return units::centsFromRatio(ratio);
    }

    // Two plays of a song, the second continuing the first's timeline: the first from `song`'s start for `firstPlay`
    // samples of its own slot, then stopped; `gap` samples later the second, from `secondPpq` (< 0: the loop start), for
    // `secondPlay` samples. The same clip plays in both (FL 26.2: whole-sample passes, M4).
    struct TwoPlays
    {
        std::vector<Block> blocks;
        std::vector<float> audio;
        std::int64_t firstStart = 0;   // the Deck's playing flag rises (first play)
        std::int64_t secondStart = 0;  // and again (second play)
        std::int64_t secondNote = 0;   // where the second play's audio reaches the Deck: its first note
        double lambda = 0.0;
        double beat = 0.0;

        [[nodiscard]] std::int64_t total() const { return blocks.back().w0 + blocks.back().frames; }
        [[nodiscard]] float operator()(std::int64_t w) const { return audio[static_cast<std::size_t>(w)]; }
    };

    TwoPlays twoPlays(const Song& song, std::int64_t firstPlay, std::int64_t gap, std::int64_t secondPlay,
                      double secondPpq = -1.0, const Song* secondSong = nullptr)
    {
        Song a = song;
        a.start = 0;
        a.stop = firstPlay;
        a.total = firstPlay + gap / 2;
        Song b = secondSong != nullptr ? *secondSong : song;
        b.start = gap - gap / 2;
        b.stop = -1;
        b.startPpq = secondPpq;
        b.total = b.start + secondPlay;
        const Run ra = generate(a);
        const Run rb = generate(b);
        TwoPlays t;
        t.blocks = ra.blocks;
        for (Block block : rb.blocks)
        {
            block.w0 += a.total;
            t.blocks.push_back(block);
        }
        t.audio = ra.audio;
        t.audio.insert(t.audio.end(), rb.audio.begin(), rb.audio.end());
        t.firstStart = ra.deckStart;
        t.secondStart = a.total + rb.deckStart;
        t.secondNote = a.total + b.start + b.latency;
        t.lambda = ra.lambda;
        t.beat = 60.0 * song.fs / song.bpm;
        return t;
    }

    // The record of the first block that ends after w (the status that covers sample w).
    const After& covering(const Result& r, std::int64_t w)
    {
        return r.holding(w);
    }

    // Exactly zero on both channels over [begin, end): the count of samples that are not.
    std::size_t nonZero(const Result& r, std::int64_t begin, std::int64_t end)
    {
        std::size_t count = 0;
        for (std::int64_t n = begin; n < end; ++n)
            if (r.left[static_cast<std::size_t>(n)] != 0.0f || r.right[static_cast<std::size_t>(n)] != 0.0f)
                ++count;
        return count;
    }

    double powerDb(const Result& r, std::int64_t begin, std::int64_t end)
    {
        double sum = 0.0;
        for (std::int64_t n = begin; n < end; ++n)
            sum += static_cast<double>(r.left[static_cast<std::size_t>(n)]) * r.left[static_cast<std::size_t>(n)];
        const double mean = sum / static_cast<double>(end - begin);
        return mean > 0.0 ? 10.0 * std::log10(mean) : -400.0;
    }

    std::string twoDecimals(double seconds)
    {
        char text[32];
        std::snprintf(text, sizeof(text), "%.2f", seconds);
        return text;
    }

    // What every pre-rolled second play must show: PRE-ROLL from the start for L_D + F (plus the wait for the song's
    // audio behind a latent plugin), silence until the first note, then BANK and LOOP, with no STARVED, no PRIMING, no
    // sag and no refused splice, and a splice made.
    void checkPreRolled(const TwoPlays& t, const Result& r, std::int64_t fill)
    {
        const std::int64_t end = t.secondNote + kL + fill;
        const After& start = covering(r, t.secondStart);
        CHECK(start.status.state == CorridorState::PreRoll);
        CHECK(start.status.stateSince == t.secondStart);
        CHECK(start.status.preRoll == fill);
        CHECK(start.status.preRollLoop);
        CHECK(nonZero(r, t.secondStart, end) == 0);
        CHECK(powerDb(r, end, end + 4800) > -30.0);

        // PRE-ROLL ends where the first note is played; BANK follows, then LOOP once the loop is confirmed again.
        bool bank = false;
        bool loop = false;
        std::size_t wrong = 0;
        const std::uint64_t sagsBefore = r.upTo(t.secondStart).status.sags;
        const std::uint64_t refusalsBefore = r.upTo(t.secondStart).status.refusals;
        for (const After& a : r.after)
        {
            if (a.end <= t.secondStart)
                continue;
            const CorridorStatus& s = a.status;
            if (s.state == CorridorState::Bank && s.stateSince == end)
                bank = true;
            if (s.state == CorridorState::Loop)
                loop = true;
            if (s.state == CorridorState::Starved || s.state == CorridorState::Priming ||
                (s.state == CorridorState::PreRoll && a.end > end))
                ++wrong;
        }
        CHECK(bank);
        CHECK(loop);
        CHECK(wrong == 0);
        CHECK(r.last.sags == sagsBefore);
        CHECK(r.last.refusals == refusalsBefore);
        std::size_t made = 0;
        for (const Splice& s : r.made())
            made += s.at > t.secondStart ? 1 : 0;
        CHECK(made >= 1);
        CHECK(r.last.state == CorridorState::Loop);
        CHECK(r.last.reachUnlimited);
        CHECK(r.last.reachMaxRate == CorridorEngine::kMaxRatio);
        CHECK(r.last.preRolls == 1);
        CHECK(r.last.wallViolations == 0);
        CHECK(r.allocations == 0);
    }
}

TEST_CASE("PreRoll: the formula gives 0.51 0.96 0.89 and 1.72 s", "[preroll][t303]")
{
    // 6.6.4 and 13.4 #6: (Lambda + 1 beat)(1 - 1/r) + 20 ms. 140 -> 150 is r = 15/14; 125 -> 140 is r = 1.12.
    struct Case
    {
        double bars;
        double bpm;
        double rate;
        const char* stated;
    };
    for (const Case& c : {Case{4, 140.0, 15.0 / 14.0, "0.51"}, Case{8, 140.0, 15.0 / 14.0, "0.96"},
                          Case{4, 125.0, 1.12, "0.89"}, Case{8, 125.0, 1.12, "1.72"}})
    {
        const double beat = 60.0 * kFs / c.bpm;
        const double lambda = c.bars * 4.0 * beat;
        const double p = CorridorEngine::preRollSamples(lambda, beat, c.rate, kFs);
        INFO(c.bars << " bars at " << c.bpm << ", r " << c.rate << ": " << p / kFs << " s");
        CHECK(std::abs(p - ((lambda + beat) * (1.0 - 1.0 / c.rate) + 960.0)) < 1e-6);
        CHECK(twoDecimals(p / kFs) == c.stated);
    }
    CHECK(CorridorEngine::preRollSamples(329'142.857, 20'571.4, 1.0, kFs) == 0.0);
    CHECK(CorridorEngine::preRollSamples(329'142.857, 20'571.4, 0.9, kFs) == 0.0);
}

TEST_CASE("PreRoll: PRE-ROLL of 0.51 0.96 0.89 and 1.72 s then LOOP with no STARVED", "[preroll][t303]")
{
    // 13.3 "Pre-roll" and 13.4 #6, at core level on FL's transport: the loop is played at the target speed once (PRIMING
    // until it is confirmed, then splices from the wall), stopped, and played again from its start. 4, 8 and 16 bars at
    // 140 -> 150 and at 125 -> 140; 16 bars at 125 is 30.72 s, so the ring is 60 s.
    struct Case
    {
        double bars;
        double bpm;
        double rate;
        const char* stated;  // as the window gives it; 16 bars is 13.3's, without a stated figure
    };
    for (const Case& c : {Case{4, 140.0, 15.0 / 14.0, "0.51"}, Case{8, 140.0, 15.0 / 14.0, "0.96"},
                          Case{16, 140.0, 15.0 / 14.0, ""}, Case{4, 125.0, 1.12, "0.89"},
                          Case{8, 125.0, 1.12, "1.72"}, Case{16, 125.0, 1.12, ""}})
    {
        INFO(c.bars << " bars at " << c.bpm << " BPM, r = " << c.rate);
        Song song;
        song.bpm = c.bpm;
        song.loopEnd = c.bars * 4.0;
        song.seed = 61;
        const double lambda = song.loopEnd * 60.0 * kFs / c.bpm;
        const double beat = 60.0 * kFs / c.bpm;
        const double p = CorridorEngine::preRollSamples(lambda, beat, c.rate, kFs);
        const auto fill = static_cast<std::int64_t>(std::ceil(p));
        const auto firstPlay = static_cast<std::int64_t>(std::ceil(lambda)) + seconds(0.5);
        const std::int64_t secondPlay = kL + fill + static_cast<std::int64_t>((lambda + beat) / c.rate) + seconds(1.0);
        const TwoPlays t = twoPlays(song, firstPlay, seconds(0.5), secondPlay);
        Options o;
        o.speedCents = cents(c.rate);
        o.corridorSeconds = 60.0;
        CorridorEngine engine;
        const Result r = play(engine, t.blocks, t, o);

        // The first play confirmed the loop, which the Deck remembers.
        bool confirmed = false;
        for (const After& a : r.after)
            confirmed = confirmed || (a.end < t.secondStart && a.status.loopStatus == LoopStatus::Confirmed);
        REQUIRE(confirmed);
        CHECK(std::abs(static_cast<double>(fill) - p) < 1.0);
        if (*c.stated != '\0')
            CHECK(twoDecimals(static_cast<double>(fill) / kFs) == c.stated);
        checkPreRolled(t, r, fill);
    }
}

TEST_CASE("PreRoll: a typed loop pre-rolls every start", "[preroll][t303]")
{
    // 6.6.4: "A typed loop length pre-rolls every start." Live 12.1's Session view: the clip loops every bar but the
    // PPQ runs straight on, and the length is typed. The second play starts half a bar into the clip, and pre-rolls too.
    Song song;
    song.ppqWraps = false;
    song.loopPoints = false;
    song.loopEnd = 4.0;
    song.seed = 62;
    const double rate = 15.0 / 14.0;
    const double lambda = 4.0 * 60.0 * kFs / 140.0;
    const double beat = 60.0 * kFs / 140.0;
    const auto fill = static_cast<std::int64_t>(std::ceil(CorridorEngine::preRollSamples(lambda, beat, rate, kFs)));
    const std::int64_t secondPlay = kL + fill + static_cast<std::int64_t>((lambda + beat) / rate) + seconds(1.0);
    const TwoPlays t = twoPlays(song, seconds(3.0), seconds(0.5), secondPlay, 2.0);
    Options o;
    o.speedCents = cents(rate);
    o.loop = LoopTracker::Setting::Typed;
    o.typedBars = 1.0;
    CorridorEngine engine;
    const Result r = play(engine, t.blocks, t, o);

    // The first start pre-rolls as well.
    const After& first = covering(r, t.firstStart);
    CHECK(first.status.state == CorridorState::PreRoll);
    CHECK(first.status.preRoll == fill);
    CHECK(first.status.preRollLoop);
    CHECK(nonZero(r, t.firstStart, t.firstStart + kL + fill) == 0);
    CHECK(r.upTo(t.secondStart).status.preRolls == 1);

    const After& second = covering(r, t.secondStart);
    CHECK(second.status.state == CorridorState::PreRoll);
    CHECK(second.status.preRoll == fill);
    CHECK(nonZero(r, t.secondStart, t.secondStart + kL + fill) == 0);
    CHECK(r.last.preRolls == 2);
    CHECK(r.last.loopSource == LoopSource::Typed);
    CHECK(r.last.loopStatus == LoopStatus::Confirmed);
    CHECK(r.last.state == CorridorState::Loop);
    std::size_t starved = 0;
    for (const After& a : r.after)
        starved += a.status.state == CorridorState::Starved ? 1 : 0;
    CHECK(starved == 0);
    CHECK(r.last.sags == 0);
    CHECK(r.allocations == 0);
}

TEST_CASE("PreRoll: none at a start elsewhere at a ratio of 1 or below or with other loop points", "[preroll][t303]")
{
    // 6.6.4: only a start at the remembered loop's start (within one tick) pre-rolls; "Starts elsewhere fall back to
    // PRIMING, or to STARVED if no loop follows." VST3 does not say whether FL is in song or pattern mode, so the host's
    // loop points stand for it: the same position with other points is another loop. A ratio of 1 or below banks nothing
    // to spend, so it never pre-rolls.
    Song song;
    song.loopEnd = 16.0;
    song.seed = 63;
    const auto firstPlay = static_cast<std::int64_t>(std::ceil(329'142.857)) + seconds(0.5);
    const std::int64_t secondPlay = seconds(2.0);

    SECTION("a start inside the loop: PRIMING")
    {
        const TwoPlays t = twoPlays(song, firstPlay, seconds(0.5), secondPlay, 4.0);
        Options o;
        o.speedCents = cents(15.0 / 14.0);
        CorridorEngine engine;
        const Result r = play(engine, t.blocks, t, o);
        const After& start = covering(r, t.secondStart);
        CHECK(start.status.state == CorridorState::Priming);
        CHECK(start.status.preRoll == 0);
        CHECK(r.last.preRolls == 0);
    }
    SECTION("at the loop start at 1.00x and below: no pre-roll")
    {
        for (const double ratio : {1.0, 14.0 / 15.0})
        {
            INFO("ratio " << ratio);
            const TwoPlays t = twoPlays(song, firstPlay, seconds(0.5), secondPlay);
            Options o;
            o.speedCents = cents(ratio);
            CorridorEngine engine;
            const Result r = play(engine, t.blocks, t, o);
            CHECK(r.last.preRolls == 0);
            CHECK(covering(r, t.secondStart).status.state != CorridorState::PreRoll);
        }
    }
    SECTION("the same position with other loop points: no pre-roll")
    {
        Song other = song;
        other.loopEnd = 8.0; // a 2-bar pattern at the same place
        const TwoPlays t = twoPlays(song, firstPlay, seconds(0.5), secondPlay, -1.0, &other);
        Options o;
        o.speedCents = cents(15.0 / 14.0);
        CorridorEngine engine;
        const Result r = play(engine, t.blocks, t, o);
        CHECK(r.last.preRolls == 0);
        CHECK(covering(r, t.secondStart).status.state == CorridorState::Priming);
    }
}

TEST_CASE("PreRoll: behind a latent plugin the silence counts from the song's first note", "[preroll][t303]")
{
    // FL 26.2 M20: behind a plugin of latency L the Deck's playing flag rises up to 429 samples (about two ticks) before
    // the song's audio reaches it, at a PPQ that far below the loop start. The start still counts as the remembered
    // loop's start (6.6.4, T3.01's 2.5-tick allowance), and the pre-roll's silence runs from the song's first note. For a
    // loop at bars 33 to 36 the PPQ is positive throughout, so only the remembered start tells where the note is.
    struct Case
    {
        std::int64_t latency;
        double loopStart;
    };
    for (const Case& c : {Case{1024, 0.0}, Case{12'000, 0.0}, Case{1024, 128.0}})
    {
        INFO("latency " << c.latency << ", loop from beat " << c.loopStart);
        const std::int64_t latency = c.latency;
        Song song;
        song.loopStart = c.loopStart;
        song.loopEnd = c.loopStart + 16.0;
        song.latency = latency;
        song.seed = 64;
        const double rate = 15.0 / 14.0;
        const double lambda = 16.0 * 60.0 * kFs / 140.0;
        const double beat = 60.0 * kFs / 140.0;
        const auto fill = static_cast<std::int64_t>(std::ceil(CorridorEngine::preRollSamples(lambda, beat, rate, kFs)));
        const auto firstPlay = static_cast<std::int64_t>(std::ceil(lambda)) + seconds(0.5);
        const std::int64_t secondPlay = 429 + kL + fill + static_cast<std::int64_t>((lambda + beat) / rate) + seconds(1.0);
        const TwoPlays t = twoPlays(song, firstPlay, seconds(1.0), secondPlay);
        CHECK(t.secondNote - t.secondStart == 429);
        Options o;
        o.speedCents = cents(rate);
        CorridorEngine engine;
        const Result r = play(engine, t.blocks, t, o);
        checkPreRolled(t, r, fill);
    }
}

TEST_CASE("PreRoll: a lookahead longer than the pre-roll covers it", "[preroll][t303]")
{
    // The bank after a start is the larger of the lookahead's and the pre-roll's (6.6.2, 6.6.4): with 2 s of lookahead
    // the 0.51 s pre-roll of 4 bars at 140 -> 150 is covered, and the silence is the lookahead's.
    Song song;
    song.loopEnd = 16.0;
    song.seed = 65;
    const auto firstPlay = static_cast<std::int64_t>(std::ceil(329'142.857)) + seconds(0.5);
    const TwoPlays t = twoPlays(song, firstPlay, seconds(0.5), seconds(3.0));
    Options o;
    o.speedCents = cents(15.0 / 14.0);
    CorridorEngine engine;
    // The driver has no lookahead option: run the same blocks by hand.
    engine.prepare(kFs, o.maxBlock);
    engine.ringMailbox().offer(std::make_unique<SourceRing>(seconds(20.0) + CorridorEngine::ringSlackFrames(kFs)));
    std::vector<float> in(static_cast<std::size_t>(o.maxBlock));
    std::vector<float> outL(static_cast<std::size_t>(t.total()));
    std::vector<float> outR(static_cast<std::size_t>(t.total()));
    CorridorStatus atSecond;
    for (const Block& b : t.blocks)
    {
        for (int n = 0; n < b.frames; ++n)
            in[static_cast<std::size_t>(n)] = t(b.w0 + n);
        DeckControls c;
        c.speedCents = o.speedCents;
        c.tape = true;
        c.lookaheadSeconds = 2.0;
        engine.process(in.data(), in.data(), outL.data() + b.w0, outR.data() + b.w0, b.frames, transportOf(b.host), c);
        if (b.w0 <= t.secondStart + 1000 && b.w0 + b.frames > t.secondStart + 1000)
            atSecond = engine.status();
    }
    CHECK(atSecond.state == CorridorState::PreRoll);
    CHECK(atSecond.preRoll == seconds(2.0));
    CHECK_FALSE(atSecond.preRollLoop);
    std::size_t sound = 0;
    for (std::int64_t n = t.secondStart; n < t.secondStart + kL + seconds(2.0); ++n)
        sound += outL[static_cast<std::size_t>(n)] != 0.0f ? 1 : 0;
    CHECK(sound == 0);
}

TEST_CASE("PreRoll: the output does not depend on the blocks", "[preroll][t303]")
{
    // 6.6.5's invariant through a pre-roll, its first note, the confirmation and the first splice: FL's blocks against
    // the same run cut at random places (the PPQ of a piece follows from its block's).
    Song song;
    song.loopEnd = 16.0;
    song.seed = 66;
    const double lambda = 16.0 * 60.0 * kFs / 140.0;
    const double beat = 60.0 * kFs / 140.0;
    const double rate = 15.0 / 14.0;
    const auto fill = static_cast<std::int64_t>(std::ceil(CorridorEngine::preRollSamples(lambda, beat, rate, kFs)));
    const auto firstPlay = static_cast<std::int64_t>(std::ceil(lambda)) + seconds(0.5);
    const std::int64_t secondPlay = kL + fill + static_cast<std::int64_t>((lambda + beat) / rate) + seconds(1.0);
    const TwoPlays t = twoPlays(song, firstPlay, seconds(0.5), secondPlay);

    // The same blocks cut again at pseudo-random places (1 to 700 samples).
    std::vector<Block> cut;
    std::uint64_t state = 99;
    const double bps = 140.0 / (60.0 * kFs);
    for (const Block& b : t.blocks)
    {
        int done = 0;
        while (done < b.frames)
        {
            const int piece = std::min(b.frames - done, 1 + static_cast<int>(testaudio::nextUniform(state) * 700.0));
            Block p = b;
            p.w0 = b.w0 + done;
            p.frames = piece;
            if (b.host.playing)
                p.host.ppq = b.host.ppq + static_cast<double>(done) * bps;
            cut.push_back(p);
            done += piece;
        }
    }
    Options o;
    o.speedCents = cents(rate);
    CorridorEngine a;
    CorridorEngine b;
    const Result ra = play(a, t.blocks, t, o);
    const Result rb = play(b, cut, t, o);
    REQUIRE(ra.last.preRolls == 1);
    REQUIRE(ra.made().size() >= 1);
    CHECK(ra.left.size() == rb.left.size());
    std::size_t differ = 0;
    for (std::size_t n = 0; n < ra.left.size(); ++n)
        if (std::bit_cast<std::uint32_t>(ra.left[n]) != std::bit_cast<std::uint32_t>(rb.left[n]))
            ++differ;
    CHECK(differ == 0);
    CHECK(ra.finalPosition == rb.finalPosition);
    CHECK(ra.made().size() == rb.made().size());
}
