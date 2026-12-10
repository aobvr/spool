// DESIGN 13.4 #15 (PLAN T1.09): no tempo flag; stopped transport.
// Pass: the manual path is used; STOPPED at 1.00x; the reader at 66 while stopped, or at d0 when the lookahead is
// reported.
//
// The manual path (8.8): with no tempo from the host the Deck's BPM readouts use the manual BPM (120 by default),
// tagged MANUAL, and TAPE, whose ratio does not depend on tempo, works unchanged. EFFECT role: see deck_support.h.

#include "deck_support.h"

using namespace deckscenario;

namespace
{
    void finish(FakeHost& host)
    {
        CHECK(host.release());
        host.unload();
        CHECK(host.errors().empty());
        CHECK(host.juceAssertions() == 0);
    }
}

TEST_CASE("deck.15", "[fakehost-deck]")
{
    useLogFolder("deck.15");
    const double cents = -200.0;
    const double rate = ratioFromCents(cents);

    SECTION("no tempo flag")
    {
        FakeHost host;
        std::unique_ptr<Channel> channel;
        REQUIRE(host.load(scenario::requireBundle("deck")));
        channel = std::make_unique<Channel>(host);
        REQUIRE(host.prepare({.sampleRate = kFs, .maxBlock = 512}));
        channel->settings(R"({"exportRole":"EFFECT"})");
        channel->command(TestCommand::SetSpeedCents, cents);
        channel->command(TestCommand::SetMode, 1.0);
        REQUIRE(channel->waitForRing(host));

        const std::int64_t total = 144000;
        const auto transport = Transport(kFs).tempo(140.0).clearFlags(Steinberg::Vst::ProcessContext::kTempoValid).play();
        const Channels in = noise(static_cast<std::size_t>(total), 0.5, 1515);
        const auto run = host.run({.transport = &transport, .blocks = BlockPlan::flLike(transport, total),
                                   .input = InputSource::buffer(in)});
        INFO(host.report());
        CHECK(run.ok());
        const DeckStatus s = channel->status();
        CHECK(s.block.hostTempoValid == 0);
        CHECK(s.bpmManual == 1);
        CHECK(s.effectiveBpm == 120.0);
        // TAPE unchanged: behind at r, no seek faked by the missing tempo.
        CHECK(s.block.seeks == 0);
        CHECK(std::abs(s.block.lag - static_cast<double>(total) * (1.0 - rate)) < 1.0);
        CHECK(firstDelayMismatch(run.output, in, kLatency) != -1);
        channel.reset();
        finish(host);
    }

    SECTION("stopped transport")
    {
        FakeHost host;
        REQUIRE(host.load(scenario::requireBundle("deck")));
        const Channel channel(host);
        REQUIRE(host.prepare({.sampleRate = kFs, .maxBlock = 512}));
        channel.settings(R"({"exportRole":"EFFECT"})");
        channel.command(TestCommand::SetSpeedCents, cents);
        channel.command(TestCommand::SetMode, 1.0);
        REQUIRE(channel.waitForRing(host));

        const std::int64_t total = 96000;
        const auto transport = Transport(kFs).tempo(140.0); // never plays
        const Channels in = noise(static_cast<std::size_t>(total), 0.5, 1516);
        const auto run = host.run({.transport = &transport, .blocks = BlockPlan::flLike(transport, total),
                                   .input = InputSource::buffer(in)});
        INFO(host.report());
        CHECK(run.ok());
        // STOPPED at 1.00x: the delayed input, the reader at 66.
        CHECK(firstDelayMismatch(run.output, in, kLatency) == -1);
        const DeckStatus s = channel.status();
        CHECK(s.block.engineState == static_cast<int>(EngineState::Stopped));
        CHECK(s.block.restLag == kLatency);
        CHECK(s.block.starts == 0);
        CHECK(s.block.playedRate == 1.0);
        finish(host);
    }

    SECTION("stopped with a lookahead that is not reported")
    {
        FakeHost host;
        REQUIRE(host.load(scenario::requireBundle("deck")));
        const Channel channel(host);
        REQUIRE(host.prepare({.sampleRate = kFs, .maxBlock = 512}));
        channel.settings(R"({"exportRole":"EFFECT","lookaheadSec":0.25})");
        channel.command(TestCommand::SetSpeedCents, cents);
        channel.command(TestCommand::SetMode, 1.0);
        REQUIRE(channel.waitForRing(host));

        const std::int64_t total = 96000;
        const auto transport = Transport(kFs).tempo(140.0);
        const Channels in = noise(static_cast<std::size_t>(total), 0.5, 1517);
        const auto run = host.run({.transport = &transport, .blocks = BlockPlan::flLike(transport, total),
                                   .input = InputSource::buffer(in)});
        INFO(host.report());
        CHECK(run.ok());
        CHECK(firstDelayMismatch(run.output, in, kLatency) == -1);
        const DeckStatus s = channel.status();
        CHECK(s.block.appliedLookaheadSeconds == 0.25);
        CHECK(s.block.restLag == kLatency);
        host.idle(std::chrono::milliseconds(150));
        CHECK(host.latencySamples() == static_cast<std::uint32_t>(kLatency));
        finish(host);
    }

    SECTION("stopped with a reported lookahead")
    {
        FakeHost host;
        REQUIRE(host.load(scenario::requireBundle("deck")));
        const Channel channel(host);
        REQUIRE(host.prepare({.sampleRate = kFs, .maxBlock = 512}));
        channel.settings(R"({"exportRole":"EFFECT","lookaheadSec":0.25,"reportLookahead":true})");
        channel.command(TestCommand::SetSpeedCents, cents);
        channel.command(TestCommand::SetMode, 1.0);
        REQUIRE(channel.waitForRing(host));

        const std::int64_t total = 96000;
        const std::int64_t d0 = kLatency + 12000; // 66 + 0.25 s
        const auto transport = Transport(kFs).tempo(140.0);
        const Channels in = noise(static_cast<std::size_t>(total), 0.5, 1518);
        const auto run = host.run({.transport = &transport, .blocks = BlockPlan::flLike(transport, total),
                                   .input = InputSource::buffer(in)});
        INFO(host.report());
        CHECK(run.ok());
        const DeckStatus s = channel.status();
        CHECK(s.block.restLag == d0);
        CHECK(s.block.engineState == static_cast<int>(EngineState::Stopped));
        // The head settles at d0 behind the stop law's 10 ms crossfade, then reads the input d0 late, bit for bit.
        CHECK(firstDelayMismatch(run.output, in, d0, 480) == -1);
        // The latency follows (6.13), applied by the message thread while stopped, and the host is told.
        host.idle(std::chrono::milliseconds(150));
        CHECK(host.latencySamples() == static_cast<std::uint32_t>(d0));
        CHECK(host.params().restarts(Steinberg::Vst::kLatencyChanged) >= 1);
        CHECK(s.block.desiredLatency == d0);
        finish(host);
    }
}
