// DESIGN 13.4 #14 (PLAN T1.09): state at any time; reopen; lookahead and mode changes while playing.
// Pass: round trip; a Deck saved in TAPE reopens in THRU with the resume button unless restoreTape; a lookahead change
// is PENDING until stop; THRU <-> TAPE switches at once behind its crossfade.

#include "deck_support.h"

using namespace deckscenario;

namespace
{
    bool startsWith(const std::vector<std::uint8_t>& bytes, std::string_view text)
    {
        return bytes.size() >= text.size() && std::equal(text.begin(), text.end(), bytes.begin(),
                                                         [](char a, std::uint8_t b) { return static_cast<std::uint8_t>(a) == b; });
    }

    void openTape(FakeHost& host, const Channel& channel, double cents, bool effectRole = true)
    {
        REQUIRE(host.prepare({.sampleRate = kFs, .maxBlock = 512}));
        if (effectRole)
            channel.settings(R"({"exportRole":"EFFECT"})");
        channel.command(TestCommand::SetSpeedCents, cents);
        channel.command(TestCommand::SetMode, 1.0);
        REQUIRE(channel.waitForRing(host));
    }

    void finish(FakeHost& host)
    {
        CHECK(host.release());
        host.unload();
        CHECK(host.errors().empty());
        CHECK(host.juceAssertions() == 0);
    }
}

TEST_CASE("deck.14", "[fakehost-deck]")
{
    useLogFolder("deck.14");

    SECTION("state at any time")
    {
        FakeHost host({.readBackAfterValuesChanged = true});
        REQUIRE(host.load(scenario::requireBundle("deck")));
        const Channel channel(host);

        // A fresh instance has a valid state, made without touching the disk (11.4 rules 1 and 8), small, and the
        // same bytes when restored and taken again (rule 5).
        const auto fresh = host.getState();
        REQUIRE(fresh.has_value());
        CHECK(startsWith(fresh->component, "SPLD"));
        CHECK(fresh->component.size() < 4096);
        REQUIRE(host.setState(*fresh));
        CHECK(host.getState() == fresh);

        // With settings, a typed speed and a key: the same.
        REQUIRE(host.prepare({}));
        channel.settings(R"({"glideMs":20,"key":"A min","projectName":"beat \"one\" \\ two","printSpeeds":[-119.4428,196.2],"faderRange":"16"})");
        channel.command(TestCommand::SetSpeedCents, 1200.0 * std::log2(150.0 / 140.0));
        const auto saved = host.getState();
        REQUIRE(saved.has_value());
        REQUIRE(host.setState(*saved));
        CHECK(host.getState() == saved);

        // getState again and again from two worker threads while process() runs (FL's autosave), and setState from
        // the message thread mid-run.
        const auto transport = Transport(kFs).tempo(140.0).play();
        const auto blocks = BlockPlan::flLike(transport, 5 * 48000).withRandomSplits(0.25, 14);
        const auto threads = ThreadPlan()
                                 .getState(50, CallThread::worker(0)).repeatedUntil(900)
                                 .getState(60, CallThread::worker(1)).repeatedUntil(900)
                                 .setState(400, *saved, CallThread::message());
        const auto run = host.run({.transport = &transport, .blocks = blocks, .threads = threads,
                                   .input = InputSource::sine(440.0, 0.25), .pace = Pace::realTime(8.0)});
        INFO(host.report());
        CHECK(run.ok());
        REQUIRE(run.scheduled.size() == 3);
        CHECK(run.scheduled[0].overlappedProcess);
        CHECK(run.scheduled[1].overlappedProcess);
        CHECK(run.scheduled[0].repetitions > 1);
        for (const auto& call : run.scheduled)
            CHECK(call.ok);
        CHECK(host.getState() == saved);
        finish(host);
    }

    SECTION("reopening a Deck saved in TAPE")
    {
        const double cents = 1200.0 * std::log2(150.0 / 140.0);
        std::optional<PluginState> tapeState;
        std::optional<PluginState> restoreState;
        {
            FakeHost a;
            REQUIRE(a.load(scenario::requireBundle("deck")));
            const Channel channel(a);
            openTape(a, channel, cents, false);
            tapeState = a.getState();
            channel.settings(R"({"restoreTape":true})");
            restoreState = a.getState();
            finish(a);
        }
        REQUIRE(tapeState.has_value());
        REQUIRE(restoreState.has_value());

        // Saved in TAPE: it comes back in THRU, the resume offered with the speed. Saved again, the same bytes.
        FakeHost b;
        REQUIRE(b.load(scenario::requireBundle("deck")));
        const Channel channel(b);
        REQUIRE(b.setState(*tapeState));
        {
            const DeckStatus s = channel.status();
            CHECK(s.mode == static_cast<int>(spool::deck::DeckMode::Tape));
            CHECK(s.tapeEffective == 0);
            CHECK(s.resumePending == 1);
            CHECK(s.resumeCents == cents);
            CHECK(s.ringRequests == 0);    // not in TAPE yet: no ring
            CHECK(s.standingWarning == 0); // nothing pitched, nothing to warn about
        }
        CHECK(b.getState() == tapeState);

        // It plays THRU: the delayed input.
        REQUIRE(b.prepare({.sampleRate = kFs, .maxBlock = 512}));
        const auto transport = Transport(kFs).tempo(140.0).play();
        const Channels in = noise(48000, 0.5, 1414);
        {
            const auto run = b.run({.transport = &transport, .blocks = BlockPlan::flLike(transport, 48000),
                                    .input = InputSource::buffer(in)});
            CHECK(run.ok());
            CHECK(firstDelayMismatch(run.output, in, kLatency) == -1);
            CHECK(channel.status().block.engineState == static_cast<int>(EngineState::Idle));
        }

        // The resume button: TAPE, with its ring.
        channel.command(TestCommand::Resume);
        {
            const DeckStatus s = channel.status();
            CHECK(s.tapeEffective == 1);
            CHECK(s.resumePending == 0);
            CHECK(s.mode == static_cast<int>(spool::deck::DeckMode::Tape));
        }
        REQUIRE(channel.waitForRing(b));
        {
            const auto run = b.run({.transport = &transport, .blocks = BlockPlan::flLike(transport, 48000),
                                    .input = InputSource::sine(440.0, 0.25), .startSample = 48000});
            CHECK(run.ok());
            CHECK(channel.status().block.tapeEngaged == 1);
        }
        finish(b);

        // Saved with restoreTape on: it comes back in TAPE.
        FakeHost c;
        REQUIRE(c.load(scenario::requireBundle("deck")));
        const Channel channelC(c);
        REQUIRE(c.setState(*restoreState));
        {
            const DeckStatus s = channelC.status();
            CHECK(s.tapeEffective == 1);
            CHECK(s.resumePending == 0);
            CHECK(s.speedCents == cents);
        }
        CHECK(c.getState() == restoreState);
        finish(c);
    }

    SECTION("a lookahead change while playing waits for the stop")
    {
        FakeHost host;
        REQUIRE(host.load(scenario::requireBundle("deck")));
        const Channel channel(host);
        openTape(host, channel, 0.0);

        // Fixed 512-sample blocks: call i starts at sample 512 i. Plays for 2 s, then stops.
        const std::int64_t total = 144000;
        const auto transport = Transport(kFs).tempo(140.0).play().stop(96000);
        bool changed = false;
        bool read = false;
        DeckStatus whilePlaying;
        const auto threads = ThreadPlan()
                                 .call(40, "lookahead 0.25 s", [&](FakeHost&) { changed = channel.trySettings(R"({"lookaheadSec":0.25})"); },
                                       CallThread::message()).waited()
                                 .call(100, "status while playing", [&](FakeHost&) { read = channel.tryStatus(whilePlaying); },
                                       CallThread::message()).waited();
        const auto run = host.run({.transport = &transport, .blocks = BlockPlan::fixed(total, 512), .threads = threads,
                                   .input = InputSource::sine(440.0, 0.25)});
        INFO(host.report());
        CHECK(run.ok());
        CHECK(changed);
        REQUIRE(read);
        // While playing: PENDING, and the head still rests where it did.
        CHECK(whilePlaying.block.lookaheadPending == 1);
        CHECK(whilePlaying.block.restLag == kLatency);
        CHECK(whilePlaying.block.appliedLookaheadSeconds == 0.0);
        // Stopped: applied. Not reported, so the stopped head rests at 66 (6.6.1).
        const DeckStatus after = channel.status();
        CHECK(after.block.lookaheadPending == 0);
        CHECK(after.block.appliedLookaheadSeconds == 0.25);
        CHECK(after.block.restLag == kLatency);
        CHECK(after.block.engineState == static_cast<int>(EngineState::Stopped));
        finish(host);
    }

    SECTION("THRU <-> TAPE while playing")
    {
        FakeHost host;
        REQUIRE(host.load(scenario::requireBundle("deck")));
        const Channel channel(host);
        openTape(host, channel, -200.0);

        const std::int64_t total = 240000;
        const auto transport = Transport(kFs).tempo(140.0).play();
        const Channels in = sines(static_cast<std::size_t>(total), 220.0, 0.5);
        constexpr std::size_t toThru = 200;
        constexpr std::size_t toTape = 300;
        bool switchedToThru = false;
        bool switchedToTape = false;
        DeckStatus atThru;
        DeckStatus atTape;
        const auto threads = ThreadPlan()
                                 .call(toThru, "THRU", [&](FakeHost&) { switchedToThru = channel.tryCommand(TestCommand::SetMode, 0.0); },
                                       CallThread::message()).waited()
                                 .call(toThru + 1, "status", [&](FakeHost&) { channel.tryStatus(atThru); }, CallThread::message()).waited()
                                 .call(toTape, "TAPE", [&](FakeHost&) { switchedToTape = channel.tryCommand(TestCommand::SetMode, 1.0); },
                                       CallThread::message()).waited()
                                 .call(toTape + 1, "status", [&](FakeHost&) { channel.tryStatus(atTape); }, CallThread::message()).waited();
        const auto run = host.run({.transport = &transport, .blocks = BlockPlan::fixed(total, 512), .threads = threads,
                                   .input = InputSource::buffer(in)});
        INFO(host.report());
        CHECK(run.ok());
        CHECK(switchedToThru);
        CHECK(switchedToTape);

        const std::size_t thruAt = toThru * 512;
        const std::size_t tapeAt = toTape * 512;
        // The largest step the input itself has (the right channel's 330 Hz at 0.5); a switch without a crossfade
        // would jump by up to twice the amplitude, since TAPE was 0.2 s behind.
        const double signalStep = maxStep(in, 1, in[0].size());

        // TAPE before the switch: behind, not the delayed input.
        CHECK(firstDelayMismatch(run.output, in, kLatency, thruAt - 512, thruAt) != -1);
        // At once: the block after the switch already goes to THRU, and after the 10 ms crossfade (480 samples) the
        // output is the delayed input, bit for bit.
        CHECK(atThru.block.tapeEngaged == 0);
        CHECK(firstDelayMismatch(run.output, in, kLatency, thruAt + 480, tapeAt) == -1);
        CHECK(maxStep(run.output, thruAt - 1, thruAt + 481) < 1.5 * signalStep);

        // Back to TAPE at once, from rest (the head waits at rest in THRU), behind the same crossfade.
        CHECK(atTape.block.tapeEngaged == 1);
        CHECK(atTape.block.engineState == static_cast<int>(EngineState::Behind));
        CHECK(maxStep(run.output, tapeAt - 1, tapeAt + 2000) < 1.5 * signalStep);
        CHECK(firstDelayMismatch(run.output, in, kLatency, tapeAt + 4800, static_cast<std::size_t>(total)) != -1);
        finish(host);
    }
}
