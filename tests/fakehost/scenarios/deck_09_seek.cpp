// DESIGN 13.4 #9 (PLAN T1.09): seek with and without a backlog; tick-quantised PPQ at 60 BPM.
// Pass: no audio older than wD - d0 after the fade; quantised PPQ does not fake a seek.
//
//   - Without a backlog (TAPE at unity, at rest): a seek changes nothing audible; the head is at rest already, so the
//     output stays the input delayed 66 samples, bit for bit, across the seek (6.6.3: a head at rest is not moved).
//   - With a backlog (TAPE at -200 c, 0.33 s behind after 3 s): the input is noise before the seek and silence after
//     it. Once the resync's crossfade is over, the head reads only from wD - d0 on: the output is exactly zero.
//   - At 60 BPM with the PPQ rounded down to 96-PPQ ticks (10.4 ms each, as FL reports it in slow projects): 10 s of
//     slow-down without a single seek, the lag growing as it should.
// EFFECT role: see deck_support.h.

#include "deck_support.h"

using namespace deckscenario;

namespace
{
    struct Deck
    {
        FakeHost host;
        std::unique_ptr<Channel> channel;

        void open(double speedCents)
        {
            REQUIRE(host.load(scenario::requireBundle("deck")));
            channel = std::make_unique<Channel>(host);
            REQUIRE(host.prepare({.sampleRate = kFs, .maxBlock = 512}));
            channel->settings(R"({"exportRole":"EFFECT"})");
            channel->command(TestCommand::SetSpeedCents, speedCents);
            channel->command(TestCommand::SetMode, 1.0);
            REQUIRE(channel->waitForRing(host));
        }

        void close()
        {
            CHECK(host.release());
            channel.reset();
            host.unload();
            CHECK(host.errors().empty());
            CHECK(host.juceAssertions() == 0);
        }
    };
}

TEST_CASE("deck.9", "[fakehost-deck]")
{
    useLogFolder("deck.9");

    SECTION("without a backlog")
    {
        const std::int64_t total = 192000;
        const std::int64_t seekAt = 96000;
        const auto transport = Transport(kFs).tempo(120.0).play().seek(seekAt, 64.0);
        const Channels in = noise(static_cast<std::size_t>(total), 0.5, 909);
        Deck deck;
        deck.open(0.0);
        const auto run = deck.host.run({.transport = &transport, .blocks = BlockPlan::flLike(transport, total),
                                        .input = InputSource::buffer(in)});
        INFO(deck.host.report());
        CHECK(run.ok());
        CHECK(firstDelayMismatch(run.output, in, kLatency) == -1);
        const DeckStatus s = deck.channel->status();
        CHECK(s.block.seeks == 1);
        CHECK(s.block.lastDiscontinuity == seekAt);  // wD is the jump's sample
        CHECK(s.block.engineState == static_cast<int>(EngineState::Locked));
        deck.close();
    }

    SECTION("with a backlog")
    {
        const std::int64_t total = 288000;
        const std::int64_t seekAt = 144000;
        const double cents = -200.0;
        const double rate = ratioFromCents(cents);
        const auto transport = Transport(kFs).tempo(120.0).play().seek(seekAt, 100.0);
        Channels in = noise(static_cast<std::size_t>(total), 0.5, 919);
        for (auto& channel : in)
            std::fill(channel.begin() + seekAt, channel.end(), 0.0f);

        Deck deck;
        deck.open(cents);
        const auto run = deck.host.run({.transport = &transport, .blocks = BlockPlan::flLike(transport, total),
                                        .input = InputSource::buffer(in)});
        INFO(deck.host.report());
        CHECK(run.ok());
        const DeckStatus s = deck.channel->status();
        CHECK(s.block.seeks == 1);
        CHECK(s.block.lastDiscontinuity == seekAt);
        CHECK(s.block.engineState == static_cast<int>(EngineState::Behind));
        CHECK(s.block.wallViolations == 0);

        // Before the seek the Deck was behind: it played older noise. The seek is confirmed by the next block (at
        // most two FL blocks, 512 samples), the resync crossfade lasts 12 ms (576 samples), and the new head's kernel
        // reaches back at most 33 samples: from there on everything it reads is at or after the seek.
        CHECK(maxAbs(run.output, static_cast<std::size_t>(seekAt) - 1000, static_cast<std::size_t>(seekAt)) > 0.1);
        const std::size_t quietFrom = static_cast<std::size_t>(seekAt) + 1024 + 576 + 200;
        CHECK(maxAbs(run.output, quietFrom, static_cast<std::size_t>(total)) == 0.0);

        // The lag went back to rest at the seek and has grown again since.
        const double since = static_cast<double>(total - seekAt);
        CHECK(s.block.lag <= since * (1.0 - rate) + 1.0);
        CHECK(s.block.lag >= (since - 1024.0) * (1.0 - rate) - 1.0);
        deck.close();
    }

    SECTION("tick-quantised PPQ at 60 BPM")
    {
        const std::int64_t total = 480000; // 10 s
        const double cents = -200.0;
        const double rate = ratioFromCents(cents);
        const auto transport = Transport(kFs).tempo(60.0).quantisePpq(96).play();
        Deck deck;
        deck.open(cents);
        const auto run = deck.host.run({.transport = &transport, .blocks = BlockPlan::flLike(transport, total),
                                        .input = InputSource::sine(440.0, 0.25)});
        INFO(deck.host.report());
        CHECK(run.ok());
        const DeckStatus s = deck.channel->status();
        CHECK(s.block.seeks == 0);
        CHECK(s.block.starts == 1);
        CHECK(std::abs(s.block.lag - static_cast<double>(total) * (1.0 - rate)) < 1.0);
        deck.close();
    }
}
