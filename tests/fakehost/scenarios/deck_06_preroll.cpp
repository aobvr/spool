// DESIGN 13.4 #6 (PLAN T3.03): pre-roll: a known loop, play from its start, 4 and 8 bars at 15/14 and 1.12.
// Pass: PRE-ROLL of 0.51, 0.96, 0.89 and 1.72 s, then LOOP with no STARVED.
//
// The host loops bars 1 to 4 (or 1 to 8), its loop points sent from the first block (FL 26.2 M4), at 140 BPM for 15/14
// (140 -> 150) and 125 BPM for 1.12 (125 -> 140). The Deck in TAPE at the typed speed plays the loop once (PRIMING
// until the audio confirms the loop, then loop slip), the transport stops, goes back to the loop's start and plays
// again. The second start is at the remembered loop's start with a ratio above 1, so the Deck pre-rolls (6.6.4):
// silence for (Lambda + 1 beat)(1 - 1/r) + 20 ms beyond THRU's 66 samples, then BANK from the first note, then LOOP once
// the audio confirms the loop again, and the first splice at the near wall before the bank runs out: no STARVED, no
// PRIMING, no sag. The audio repeats exactly with the loop: partials whose phases follow the host's PPQ. The states are
// read from the Deck's log ("state X -> Y at w=..."), which gives the sample each began. EFFECT role (see
// deck_support.h).

#include "deck_support.h"

#include <cstdio>
#include <string>

using namespace deckscenario;

namespace
{
    // spool::CorridorState::Loop as the Deck publishes it (DeckStatus.h's EngineState gains LOOP and PRE-ROLL with the
    // window's task, T3.07; the fake host does not link spool_core).
    constexpr int kLoopState = 9;

    // Partials at whole multiples of the loop's own frequency, between 80 Hz and 6 kHz, their phases following the
    // host's position within the loop: exactly periodic in the loop, silent while the transport is stopped.
    Channels loopAudio(const Transport& transport, std::int64_t total, double loopBeats, double bpm, std::uint64_t seed)
    {
        const double lambda = loopBeats * 60.0 * kFs / bpm;
        const double f0 = kFs / lambda;
        std::uint64_t state = seed;
        std::vector<double> harmonic;
        std::vector<double> phase;
        for (int k = 0; k < 10; ++k)
        {
            const double hz = 80.0 * std::pow(6000.0 / 80.0, spool::testaudio::nextUniform(state));
            harmonic.push_back(std::round(hz / f0));
            phase.push_back(2.0 * std::numbers::pi * spool::testaudio::nextUniform(state));
        }
        Channels out(2, std::vector<float>(static_cast<std::size_t>(total)));
        for (std::int64_t n = 0; n < total; ++n)
        {
            if (!transport.playingAt(n))
                continue;
            const double cycle = transport.ppqAt(n) / loopBeats;
            double x = 0.0;
            for (std::size_t k = 0; k < harmonic.size(); ++k)
                x += 0.05 * std::sin(2.0 * std::numbers::pi * harmonic[k] * cycle + phase[k]);
            out[0][static_cast<std::size_t>(n)] = static_cast<float>(x);
            out[1][static_cast<std::size_t>(n)] = static_cast<float>(x);
        }
        return out;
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

    std::string twoDecimals(double seconds)
    {
        char text[32];
        std::snprintf(text, sizeof(text), "%.2f", seconds);
        return text;
    }
}

TEST_CASE("deck.6", "[fakehost-deck]")
{
    useLogFolder("deck.6");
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
        INFO(c.bars << " bars at " << c.bpm << " BPM, r = " << c.rate);
        const double cents = 1200.0 * std::log2(c.rate);
        const double rate = ratioFromCents(cents);
        const double loopBeats = c.bars * 4.0;
        const double lambda = loopBeats * 60.0 * kFs / c.bpm;
        const double beat = 60.0 * kFs / c.bpm;
        const double preRoll = (lambda + beat) * (1.0 - 1.0 / rate) + 0.020 * kFs;
        const auto stop = static_cast<std::int64_t>(std::ceil(lambda)) + 24000;
        // The second play starts on a whole beat of the timeline. At 125 BPM a beat is 23,040 samples, and from an
        // arbitrary sample the fake host's position can reach the loop's end 7e-15 beats short of it: a 1-sample tick
        // block, then the wrap 0.99999999982 sample past the start, which the tag table does not take for the loop's
        // wrap (a T3.01 edge, reported with T3.03; FL's passes land 0 to 0.43 sample past the start, M4).
        const auto again = static_cast<std::int64_t>(std::llround(std::ceil((static_cast<double>(stop) + 24000.0) / beat) * beat));
        const auto total = again + kLatency + static_cast<std::int64_t>(std::ceil(preRoll)) +
                           static_cast<std::int64_t>((lambda + beat) / rate) + 48000;
        const auto transport = Transport(kFs).tempo(c.bpm).loop(0.0, loopBeats).play(0).stop(stop).seek(stop + 12000, 0.0).play(again);
        const Channels in = loopAudio(transport, total, loopBeats, c.bpm, 606);

        FakeHost host;
        REQUIRE(host.load(scenario::requireBundle("deck")));
        const Channel channel(host);
        REQUIRE(host.prepare({.sampleRate = kFs, .maxBlock = 512}));
        channel.settings(R"({"exportRole":"EFFECT"})");
        channel.command(TestCommand::SetSpeedCents, cents);
        channel.command(TestCommand::SetMode, 1.0);
        REQUIRE(channel.waitForRing(host));

        // The first play and the stop; then the second play from the loop's start.
        const auto first = host.run({.transport = &transport, .blocks = BlockPlan::flLike(transport, again),
                                     .input = InputSource::buffer(in)});
        INFO(host.report());
        REQUIRE(first.ok());
        const DeckStatus beforeSecond = channel.status();
        CHECK(beforeSecond.block.engineState == static_cast<int>(EngineState::Stopped));
        const auto second = host.run({.transport = &transport,
                                      .blocks = BlockPlan::flLike(transport, total - again, 96, 512, true, again),
                                      .input = InputSource::buffer(in), .startSample = again});
        REQUIRE(second.ok());
        const DeckStatus last = channel.status();
        host.idle(std::chrono::milliseconds(150)); // the Deck's timer writes the log

        // PRE-ROLL from the start, ending at the first note L_D + F later, F the formula rounded up.
        const std::vector<Transition> states = transitions(host);
        std::string seen;
        for (const Transition& t : states)
            seen += t.from + " -> " + t.to + " at " + std::to_string(t.w) + "; ";
        INFO("the Deck's states: " << seen << "the second play from " << again);
        bool started = false;
        std::int64_t firstNote = -1;
        bool loop = false;
        std::size_t wrong = 0;
        for (const Transition& t : states)
        {
            if (t.w < again)
                continue;
            INFO(t.from << " -> " << t.to << " at " << t.w);
            started = started || (t.to == "PRE-ROLL" && t.w == again);
            if (t.from == "PRE-ROLL" && t.to == "BANK")
                firstNote = t.w;
            loop = loop || (t.to == "LOOP" && firstNote >= 0 && t.w > firstNote);
            if (t.to == "STARVED" || t.to == "PRIMING")
                ++wrong;
        }
        CHECK(started);
        REQUIRE(firstNote > again);
        const std::int64_t fill = firstNote - again - kLatency;
        CAPTURE(fill, preRoll);
        CHECK(std::abs(static_cast<double>(fill) - preRoll) < 1.0);
        CHECK(twoDecimals(static_cast<double>(fill) / kFs) == c.stated);
        CHECK(loop);
        CHECK(wrong == 0);
        // Silence until the first note.
        CHECK(maxAbs(second.output, 0, static_cast<std::size_t>(firstNote - again)) == 0.0);
        CHECK(maxAbs(second.output, static_cast<std::size_t>(firstNote - again),
                     static_cast<std::size_t>(firstNote - again + 4800)) > 0.01);

        // LOOP at the end, the bank never spent: no sag in the second play, the walls intact.
        CHECK(last.block.engineState == kLoopState);
        CHECK(last.block.sags == beforeSecond.block.sags);
        CHECK(last.block.seeks == 0);
        CHECK(last.block.wallViolations == 0);
        CHECK(last.block.starts == 2);

        checkNoAllocations(host);
        CHECK(host.release());
        host.unload();
        CHECK(host.errors().empty());
        CHECK(host.juceAssertions() == 0);
    }
}
