// DESIGN 13.4 #19 (MS3 checklist item 10; 6.6.5, 6.8.4): an EFFECT-role render keeps the slowed backlog at the song's end.
//
// FL 26.2 renders a song like this: the offline flag on every block; at the song's end the playing flag clears and the
// PPQ moves to the restart position in that same block [FL 26.2 M2]; with "Leave remainder" FL keeps calling process()
// while the output has sound, and with "Cut remainder" it ends one stopped block after the song's end [M27, M7]. On
// 2026-12-12 an EFFECT-role export of a 41-bar song at 150 BPM with the Deck at RESULT 140 (x0.933333) lost the 4.37 s
// of slowed audio still behind the read head: the Deck faded and flushed at that stop, FL saw silence and ended the
// remainder, and no note said that anything was cut.
//
// The same song here (65.6 s of band-limited partials, released over its last 50 ms), the Deck in TAPE at -119.44 c:
//   - EFFECT role, "Leave remainder": the host stops at the song's end and keeps calling with silence. Pass: the output
//     is what playing on gives, bit for bit, until the head has passed the song's last sound, about 4.69 s after the
//     song's end; then the stop's 10 ms fade and exact silence; STOPPED from there; the log names the play-out; no note.
//   - EFFECT role, the render ends early: the host stops calling at the song's end, after FL's one stopped block ("Cut
//     remainder"), or 2 s into the play-out, and leaves offline mode; or it activates the Deck again there before it
//     deactivates it (a re-prepare). Pass: the note "N s of slowed audio were cut at the end", N the input the head
//     had not reached over the ratio, within a block.
//   - MASTER role, the same host as "Leave remainder": unchanged. FL's file is the input 66 samples late, and it ends
//     with the song. And with a dip under way at the song's end, which engages TAPE in a MASTER render (6.7): the stop
//     still fades, flushes and goes STOPPED in its own block; nothing plays out.
//   - Real time, EFFECT role: a stop with slowed audio behind the head is 6.6.5's (the fade, the flush, STOPPED in the
//     stop's block, then exact silence), both before any render and after an EFFECT render on the same Deck, whose
//     own stop played out between the two.
// Under spool_fakehost and FLFakeHost.

#include "deck_support.h"

#include <cstdlib>
#include <string>

using namespace deckscenario;

namespace
{
    constexpr double kBpm = 150.0;
    constexpr std::int64_t kSong = 3148800;     // 41 bars at 150 BPM: 164 beats, 65.6 s
    constexpr std::int64_t kRemainder = 288000; // 6 s of "Leave remainder" after it
    constexpr std::int64_t kStopFade = 480;     // the stop's 10 ms fade (7.4)
    constexpr double kRate = 140.0 / 150.0;     // RESULT 140 with FL at 150
    // Where FL's "Leave remainder" stopped a generator's release (M27): its last 50 ms peaked at -86.1 dBFS.
    constexpr double kFlEndLevel = 4.95e-5;
    // The Deck's silence for the play-out's end and the note: -90 dBFS (Processor::kSilence).
    constexpr float kSilence = 3.1622777e-5f;
    // The short runs: FL's stop after this much playing, then this much stopped. A run playing under 2 s is never
    // taken for a render by its fast calls (6.8.4, detector 3), so an unpaced run is real time to the Deck; the checks
    // see that no render was found.
    constexpr std::int64_t kShortPlayed = 140 * 512; // 71,680 samples, 1.49 s
    constexpr std::int64_t kShortAfter = 94 * 512;   // 1.00 s

    const double kCents = 1200.0 * std::log2(kRate); // -119.44 c

    // The song: partials after 0.1 s of silence, full until its last 50 ms, which fade out to its end; silent after.
    const Channels& song()
    {
        static const Channels frames = [] {
            Partials p = makePartials(static_cast<double>(kSong), 0.2, 1901);
            p.gate = {static_cast<double>(kSong) - p.lead, 2400.0, 2400.0};
            Channels out(2, std::vector<float>(static_cast<std::size_t>(kSong)));
            for (int c = 0; c < 2; ++c)
                for (std::int64_t n = 0; n < kSong; ++n)
                    out[static_cast<std::size_t>(c)][static_cast<std::size_t>(n)] = static_cast<float>(p.at(c, static_cast<double>(n)));
            return out;
        }();
        return frames;
    }

    // The song's newest sample above the Deck's silence, on either channel.
    std::int64_t lastSound(const Channels& in)
    {
        for (std::int64_t n = static_cast<std::int64_t>(in[0].size()); n-- > 0;)
            for (const auto& channel : in)
                if (std::abs(channel[static_cast<std::size_t>(n)]) > kSilence)
                    return n;
        return -1;
    }

    // The last output sample louder than `level`, or -1.
    std::int64_t lastAbove(const Channels& out, double level)
    {
        std::int64_t found = -1;
        for (const auto& channel : out)
            for (std::int64_t n = static_cast<std::int64_t>(channel.size()); n-- > found + 1;)
                if (std::abs(static_cast<double>(channel[static_cast<std::size_t>(n)])) > level)
                {
                    found = n;
                    break;
                }
        return found;
    }

    // FL's song transport: playing from the start; at the song's end stopped, and back at the restart position (PPQ 0)
    // in that same block [M2].
    Transport flSong()
    {
        return Transport(kFs).tempo(kBpm).play().stop(kSong).seek(kSong, 0.0);
    }

    // A Deck in TAPE at RESULT 140 in this export role, its ring built, then prepared offline as FL starts a render.
    void openRender(FakeHost& host, const Channel& channel, const std::string& role)
    {
        REQUIRE(host.prepare({.sampleRate = kFs, .maxBlock = 512}));
        channel.settings(R"({"exportRole":")" + role + R"("})");
        channel.command(TestCommand::SetSpeedCents, kCents);
        channel.command(TestCommand::SetMode, 1.0);
        REQUIRE(channel.waitForRing(host));
        REQUIRE(host.release());
        REQUIRE(host.prepare({.sampleRate = kFs, .maxBlock = 512, .offline = true}));
    }

    // The render in two pieces, FL's blocks for the stopping song: [0, kSong) and [kSong, kSong + after). The status is
    // read at the song's end; the output of both pieces is appended to `output`.
    DeckStatus renderPieces(FakeHost& host, const Channel& channel, const Transport& transport, std::int64_t after,
                            Channels& output)
    {
        const Transport plan = flSong();
        output.assign(2, std::vector<float>{});
        const auto first = host.run({.transport = &transport, .blocks = BlockPlan::flLike(plan, kSong),
                                     .input = InputSource::buffer(song())});
        INFO(host.report());
        REQUIRE(first.ok());
        REQUIRE(first.samples == kSong);
        const DeckStatus atEnd = channel.status();
        for (std::size_t c = 0; c < 2; ++c)
            output[c] = first.output[c];
        if (after > 0)
        {
            const auto second = host.run({.transport = &transport, .blocks = BlockPlan::flLike(plan, after, 96, 512, true, kSong),
                                          .input = InputSource::buffer(song()), .startSample = kSong});
            REQUIRE(second.ok());
            REQUIRE(second.samples == after);
            for (std::size_t c = 0; c < 2; ++c)
                output[c].insert(output[c].end(), second.output[c].begin(), second.output[c].end());
        }
        return atEnd;
    }

    // The read head for the first output sample after a block status: w - (d - d0) - d0.
    double headOf(const DeckStatus& s)
    {
        return static_cast<double>(s.block.written) - s.block.lag - static_cast<double>(s.block.restLag);
    }

    struct Transition
    {
        std::string from;
        std::string to;
        std::int64_t w = 0;
    };

    // The Deck's "state X -> Y at w=N" log lines, in order.
    std::vector<Transition> transitions(const FakeHost& host)
    {
        std::vector<Transition> out;
        for (const auto& line : host.debugOutput())
        {
            const std::string& text = line.text;
            const auto state = text.find("state ");
            const auto arrow = text.find(" -> ", state == std::string::npos ? 0 : state);
            const auto at = text.find(" at w=", arrow == std::string::npos ? 0 : arrow);
            if (state == std::string::npos || arrow == std::string::npos || at == std::string::npos)
                continue;
            Transition t;
            t.from = text.substr(state + 6, arrow - state - 6);
            t.to = text.substr(arrow + 4, at - arrow - 4);
            t.w = std::stoll(text.substr(at + 6));
            out.push_back(t);
        }
        return out;
    }

    // How many of the host's debug lines (the Deck's log among them) contain `text`.
    std::size_t countLogged(const FakeHost& host, const std::string& text)
    {
        std::size_t n = 0;
        for (const auto& line : host.debugOutput())
            if (line.text.find(text) != std::string::npos)
                ++n;
        return n;
    }

    // A short song of noise on 512-sample blocks: kShortPlayed samples, FL's stop with the PPQ back at 0 in that block
    // [M2], then kShortAfter samples of silence. The status after the last playing block and at the end; the output
    // from the stop on.
    struct ShortStop
    {
        DeckStatus atStop;
        DeckStatus after;
        Channels output;
    };

    ShortStop shortStop(FakeHost& host, const Channel& channel, const std::vector<ParamPoint>& automation = {})
    {
        const Transport transport = Transport(kFs).tempo(kBpm).play().stop(kShortPlayed).seek(kShortPlayed, 0.0);
        const Channels in = noise(static_cast<std::size_t>(kShortPlayed), 0.5, 1919);
        ShortStop r;
        const auto played = host.run({.transport = &transport, .blocks = BlockPlan::fixed(kShortPlayed, 512),
                                      .input = InputSource::buffer(in), .automation = automation});
        INFO(host.report());
        REQUIRE(played.ok());
        r.atStop = channel.status();
        const auto stopped = host.run({.transport = &transport, .blocks = BlockPlan::fixed(kShortAfter, 512),
                                       .input = InputSource::buffer(in), .startSample = kShortPlayed});
        REQUIRE(stopped.ok());
        r.after = channel.status();
        r.output = stopped.output;
        return r;
    }

    // 6.6.5's stop, slowed audio waiting behind the head or not: STOPPED from the stop's block on (the log's last move
    // is to STOPPED, at the stop), the lag 0, exact silence once the 10 ms fade and L_D are over, and no play-out
    // logged beyond the `playOuts` before.
    void checkFlushedAtStop(FakeHost& host, const ShortStop& r, std::size_t playOuts)
    {
        CHECK(r.after.block.engineState == static_cast<int>(EngineState::Stopped));
        CHECK(r.after.block.lag == 0.0);
        CHECK(maxAbs(r.output, static_cast<std::size_t>(kStopFade + kLatency), static_cast<std::size_t>(kShortAfter))
              == 0.0);
        host.idle(std::chrono::milliseconds(150)); // the Deck's timer writes the log
        const std::vector<Transition> moves = transitions(host);
        REQUIRE_FALSE(moves.empty());
        CHECK(moves.back().to == "STOPPED");
        CHECK(moves.back().w == kShortPlayed);
        CHECK(countLogged(host, "TAPE plays out") == playOuts);
    }

    void finish(FakeHost& host)
    {
        checkNoAllocations(host);
        host.unload();
        CHECK(host.errors().empty());
        CHECK(host.juceAssertions() == 0);
    }
}

TEST_CASE("deck.19", "[fakehost-deck]")
{
    useLogFolder("deck.19");
    const std::int64_t last = lastSound(song());
    REQUIRE(last > kSong - 100);
    REQUIRE(last < kSong);

    SECTION("EFFECT role, Leave remainder: the backlog plays out, then silence")
    {
        const Transport transport = flSong();
        Channels output;
        FakeHost host;
        REQUIRE(host.load(scenario::requireBundle("deck")));
        const Channel channel(host);
        openRender(host, channel, "EFFECT");
        const DeckStatus atSongEnd = renderPieces(host, channel, transport, kRemainder, output);
        CHECK(atSongEnd.block.engineState == static_cast<int>(EngineState::Behind));
        CHECK(atSongEnd.block.lastRenderDetector == static_cast<int>(RenderDetector::OfflineFlag));
        const DeckStatus atRemainderEnd = channel.status();
        CHECK(atRemainderEnd.block.rendering == 1);
        CHECK(atRemainderEnd.block.engineState == static_cast<int>(EngineState::Stopped));
        CHECK(atRemainderEnd.block.lag == 0.0);
        REQUIRE(host.release()); // FL leaves offline mode
        CHECK((channel.status().notes & spool::deck::kNoteEffectBacklogCut) == 0);

        // The head at the song's end, and the sample at which it passes the song's last sound at RESULT 140.
        const double head = headOf(atSongEnd);
        const std::int64_t expectedEnd =
            kSong + static_cast<std::int64_t>(std::floor((static_cast<double>(last) - head) / kRate)) + 1;
        CAPTURE(head, expectedEnd);
        // About 65.6 s x (1 - 140/150) = 4.37 s of input behind the head, 4.69 s at RESULT 140.
        CHECK(static_cast<double>(expectedEnd - kSong) / kFs > 4.6);
        CHECK(static_cast<double>(expectedEnd - kSong) / kFs < 4.8);

        host.idle(std::chrono::milliseconds(150)); // the Deck's timer writes the log
        CHECK(logged(host, "the transport stopped at w=" + std::to_string(kSong) + " in the EFFECT render: TAPE plays out"));
        std::int64_t stoppedAt = -1;
        for (const Transition& t : transitions(host))
            if (t.from == "BEHIND" && t.to == "STOPPED")
                stoppedAt = t.w;
        CAPTURE(stoppedAt);
        CHECK(std::abs(stoppedAt - expectedEnd) <= 2);
        REQUIRE(stoppedAt > kSong);

        // Playing on: the same Deck and blocks with a transport that never stops.
        const Transport playingOn = Transport(kFs).tempo(kBpm).play();
        Channels reference;
        {
            FakeHost other;
            REQUIRE(other.load(scenario::requireBundle("deck")));
            const Channel otherChannel(other);
            openRender(other, otherChannel, "EFFECT");
            (void)renderPieces(other, otherChannel, playingOn, kRemainder, reference);
            REQUIRE(other.release());
            finish(other);
        }
        // FL's file: what playing on gives until the head has passed the last sound, bit for bit; the stop's fade; then
        // exact silence. So "Leave remainder" renders until the backlog has played out.
        Channels head0(2);
        Channels ref0(2);
        for (std::size_t c = 0; c < 2; ++c)
        {
            head0[c].assign(output[c].begin(), output[c].begin() + stoppedAt);
            ref0[c].assign(reference[c].begin(), reference[c].begin() + stoppedAt);
        }
        CHECK(firstDifference(head0, ref0) == -1);
        CHECK(maxAbs(output, static_cast<std::size_t>(stoppedAt + kStopFade), static_cast<std::size_t>(kSong + kRemainder)) == 0.0);
        const std::int64_t flEnd = lastAbove(output, kFlEndLevel);
        CAPTURE(flEnd);
        CHECK(flEnd > stoppedAt - 64);
        CHECK(flEnd < stoppedAt + kStopFade);
        finish(host);
    }

    SECTION("EFFECT role, the render ends early: the note says how much was cut")
    {
        struct Variant
        {
            const char* name;
            bool stops;          // FL's stop at the song's end
            std::int64_t after;  // samples rendered after the song's end
            bool reactivate;     // the host activates the Deck again before it deactivates it
        };
        for (const Variant& variant : {Variant{"the host stops calling at the song's end", false, 0, false},
                                       Variant{"Cut remainder: FL's one stopped block", true, 512, false},
                                       Variant{"the render ends 2 s into the play-out", true, 96000, false},
                                       Variant{"a re-activation ends it 2 s into the play-out", true, 96000, true}})
        {
            INFO(variant.name);
            const Transport transport = variant.stops ? flSong() : Transport(kFs).tempo(kBpm).play();
            Channels output;
            FakeHost host;
            REQUIRE(host.load(scenario::requireBundle("deck")));
            const Channel channel(host);
            openRender(host, channel, "EFFECT");
            const DeckStatus atSongEnd = renderPieces(host, channel, transport, variant.after, output);
            // JUCE prepares the Deck again at a second setActive(true): the render ends there, and its note is read
            // before the engine is prepared afresh. FL deactivates first (M26); then the render ends at the release.
            if (variant.reactivate)
                REQUIRE(host.setActive(true));
            REQUIRE(host.release()); // the host leaves offline mode
            const DeckStatus s = channel.status();

            // The input the head had not reached when the render ended: the head moved at RESULT 140 after the song.
            const double head = headOf(atSongEnd) + kRate * static_cast<double>(variant.after);
            const double expected = (static_cast<double>(last + 1) - head) / kFs / kRate;
            CAPTURE(expected, s.effectCutSeconds);
            CHECK((s.notes & spool::deck::kNoteEffectBacklogCut) != 0);
            CHECK(std::abs(s.effectCutSeconds - expected) <= 512.0 / kFs);
            CHECK(s.effectCutSeconds > 2.0);
            finish(host);
        }
    }

    SECTION("MASTER role, the same host: FL's file is the input 66 samples late and ends with the song")
    {
        const Transport transport = flSong();
        Channels output;
        FakeHost host;
        REQUIRE(host.load(scenario::requireBundle("deck")));
        const Channel channel(host);
        openRender(host, channel, "MASTER");
        (void)renderPieces(host, channel, transport, kRemainder, output);
        const DeckStatus s = channel.status();
        CHECK(s.block.masterOverride == 1);
        CHECK(s.exportRole == static_cast<int>(spool::deck::ExportRole::Master));
        REQUIRE(host.release());
        CHECK(firstDelayMismatch(output, song(), kLatency) == -1);
        CHECK(maxAbs(output, static_cast<std::size_t>(kSong + kLatency), static_cast<std::size_t>(kSong + kRemainder)) == 0.0);
        CHECK(lastAbove(output, kFlEndLevel) < kSong + kLatency);
        host.idle(std::chrono::milliseconds(150));
        CHECK_FALSE(logged(host, "TAPE plays out"));
        CHECK((channel.status().notes & spool::deck::kNoteEffectBacklogCut) == 0);
        finish(host);
    }

    SECTION("MASTER role, a dip under way at the song's end: the stop still fades, flushes and goes STOPPED")
    {
        // A gesture engages TAPE in a MASTER render (6.7), so at FL's stop slowed audio waits behind the head: the dip
        // (4 beats at x0.5, 1.6 s) began 0.8 s before it. Only the EFFECT role plays a backlog out.
        FakeHost host;
        REQUIRE(host.load(scenario::requireBundle("deck")));
        const Channel channel(host);
        openRender(host, channel, "MASTER");
        const auto dipId = parameterId(host, "Dip");
        constexpr std::int64_t dipAt = kShortPlayed - 75 * 512;
        const ShortStop r = shortStop(host, channel, {{dipAt, dipId, 1.0}, {dipAt + 512, dipId, 0.0}});
        CHECK(r.atStop.block.rendering == 1);
        CHECK(r.atStop.block.tapeEngaged == 1);
        CHECK(r.atStop.block.engineState == static_cast<int>(EngineState::Gesture));
        CAPTURE(r.atStop.block.lag / kFs);
        CHECK(r.atStop.block.lag > 0.3 * kFs); // 0.8 s at x0.5: 0.4 s behind
        CHECK(r.after.block.rendering == 1);
        checkFlushedAtStop(host, r, 0);
        REQUIRE(host.release());
        CHECK((channel.status().notes & spool::deck::kNoteEffectBacklogCut) == 0);
        finish(host);
    }

    SECTION("EFFECT role in real time: a stop fades, flushes and goes STOPPED, before and after an EFFECT render")
    {
        // 6.6.5 is unchanged outside a render: the play-out is an EFFECT render's only. The Deck stays in the EFFECT
        // role throughout, and after its EFFECT render the role of that render is still its last.
        FakeHost host;
        REQUIRE(host.load(scenario::requireBundle("deck")));
        const Channel channel(host);
        REQUIRE(host.prepare({.sampleRate = kFs, .maxBlock = 512}));
        channel.settings(R"({"exportRole":"EFFECT"})");
        channel.command(TestCommand::SetSpeedCents, kCents);
        channel.command(TestCommand::SetMode, 1.0);
        REQUIRE(channel.waitForRing(host));

        // Real time, slowed audio behind the head at the stop (about 1.49 s x (1 - 140/150) = 0.1 s): 6.6.5's stop.
        const auto checkRealTime = [&](const ShortStop& r, std::uint64_t renders, std::size_t playOuts) {
            for (const DeckStatus* s : {&r.atStop, &r.after})
            {
                CHECK(s->block.rendering == 0);
                CHECK(s->block.renders == renders);
            }
            CHECK(r.atStop.block.tapeEngaged == 1);
            CHECK(r.atStop.block.engineState == static_cast<int>(EngineState::Behind));
            CAPTURE(r.atStop.block.lag / kFs);
            CHECK(r.atStop.block.lag > 0.05 * kFs);
            checkFlushedAtStop(host, r, playOuts);
            CHECK((channel.status().notes & spool::deck::kNoteEffectBacklogCut) == 0);
        };

        {
            INFO("before any render");
            checkRealTime(shortStop(host, channel), 0, 0);
        }

        // The same song as an EFFECT render on the same Deck: there the same stop plays the backlog out.
        REQUIRE(host.release());
        REQUIRE(host.prepare({.sampleRate = kFs, .maxBlock = 512, .offline = true}));
        const ShortStop rendered = shortStop(host, channel);
        CHECK(rendered.atStop.block.rendering == 1);
        CHECK(rendered.atStop.block.renders == 1);
        CHECK(rendered.atStop.block.engineState == static_cast<int>(EngineState::Behind));
        CHECK(rendered.after.block.engineState == static_cast<int>(EngineState::Stopped));
        CHECK(maxAbs(rendered.output, static_cast<std::size_t>(kStopFade + kLatency), 4000) > 0.01);
        REQUIRE(host.release()); // the render ends, its backlog played
        host.idle(std::chrono::milliseconds(150));
        CHECK(countLogged(host, "TAPE plays out") == 1);
        CHECK((channel.status().notes & spool::deck::kNoteEffectBacklogCut) == 0);

        {
            INFO("after an EFFECT render");
            REQUIRE(host.prepare({.sampleRate = kFs, .maxBlock = 512}));
            checkRealTime(shortStop(host, channel), 1, 1);
        }
        REQUIRE(host.release());
        finish(host);
    }
}
