// DESIGN 13.4 #17 (PLAN T1.09): blocks and rates, as the Host's row m; zero allocations.
// Pass: empty calls, one-sample blocks, 8192-sample blocks, 44.1 to 96 kHz and re-prepare cycles (an unchanged setup
// keeps the ring) all run clean; process() allocates nothing (the development build's counting allocator, 7.8).
//
// Calls with samples but no buses (reported from Live, M18): JUCE 9.0.7's VST3 wrapper meets them with two assertions
// ("the host is ignoring the bus layout we requested", juce_VST3Common.h) and hands the plugin a blank buffer, which
// the Deck cannot tell from silence: it processes it as such. The check below pins that behaviour; passing a "flush"
// flag instead is the JUCE patch's job (T2.03), if M18 shows the calls in a host we use.

#include "deck_support.h"

using namespace deckscenario;

namespace
{
    void finish(FakeHost& host, std::size_t expectedAssertions = 0)
    {
        CHECK(host.release());
        host.unload();
        CHECK(host.errors().empty());
        CHECK(host.juceAssertions() == expectedAssertions);
    }

    // A Deck, prepared, in TAPE (EFFECT role) or THRU.
    void open(FakeHost& host, const Channel& channel, double rate, std::int32_t maxBlock, bool tape, std::uint64_t ring = 1)
    {
        REQUIRE(host.prepare({.sampleRate = rate, .maxBlock = maxBlock}));
        if (!tape)
            return;
        channel.settings(R"({"exportRole":"EFFECT"})");
        channel.command(TestCommand::SetMode, 1.0);
        REQUIRE(channel.waitForRing(host, ring));
    }

    void checkClean(const RunResult& run, const DeckStatus& s)
    {
        CHECK(run.ok());
        CHECK(run.nonFiniteSamples == 0);
        CHECK(s.allocationCounter == 1);
        CHECK(s.block.allocations == 0);
        CHECK(s.block.wallViolations == 0);
    }
}

TEST_CASE("deck.17", "[fakehost-deck]")
{
    useLogFolder("deck.17");

    SECTION("44.1, 48 and 96 kHz with empty calls, in both modes")
    {
        for (const double rate : {44100.0, 48000.0, 96000.0})
        {
            for (const bool tape : {false, true})
            {
                INFO(rate << " Hz, " << (tape ? "TAPE" : "THRU"));
                FakeHost host;
                REQUIRE(host.load(scenario::requireBundle("deck")));
                const Channel channel(host);
                open(host, channel, rate, 512, tape);

                const auto total = static_cast<std::int64_t>(3.0 * rate);
                const auto transport = Transport(rate).tempo(140.0).play();
                const auto speedId = parameterId(host, "Speed");
                const std::vector<ParamPoint> automation = {
                    {0, speedId, normalisedFromCents(-150.0)},
                    {total / 3, speedId, normalisedFromCents(100.0)},
                    {2 * total / 3, speedId, normalisedFromCents(0.0)},
                };
                const auto blocks = BlockPlan::flLike(transport, total)
                                        .withRandomSplits(0.25, 17)
                                        .flushEvery(25, CallKind::Flush)
                                        .flushEvery(31, CallKind::EmptyWithBuses);
                const auto run = host.run({.transport = &transport, .blocks = blocks,
                                           .input = InputSource::sine(440.0, 0.25), .automation = automation});
                INFO(host.report());
                const DeckStatus s = channel.status();
                checkClean(run, s);
                CHECK(run.samples == total);
                CHECK(s.block.written == total);  // empty calls do not move the Deck
                if (tape)
                    CHECK(s.block.tapeEngaged == 1);
                finish(host);
            }
        }
    }

    SECTION("one-sample and 8192-sample blocks")
    {
        for (const bool tape : {false, true})
        {
            INFO((tape ? "TAPE at unity" : "THRU"));
            const Channels in = noise(48000, 0.5, 1717);
            const auto transport = Transport(kFs).tempo(140.0).play(4000);
            {
                FakeHost host;
                REQUIRE(host.load(scenario::requireBundle("deck")));
                const Channel channel(host);
                open(host, channel, kFs, 512, tape);
                const auto run = host.run({.transport = &transport, .blocks = BlockPlan::singleSamples(12000),
                                           .input = InputSource::buffer(in)});
                INFO(host.report());
                checkClean(run, channel.status());
                CHECK(firstDelayMismatch(run.output, in, kLatency) == -1);
                finish(host);
            }
            {
                FakeHost host;
                REQUIRE(host.load(scenario::requireBundle("deck")));
                const Channel channel(host);
                open(host, channel, kFs, 8192, tape);
                const auto run = host.run({.transport = &transport, .blocks = BlockPlan::fixed(48000, 8192),
                                           .input = InputSource::buffer(in)});
                INFO(host.report());
                checkClean(run, channel.status());
                CHECK(firstDelayMismatch(run.output, in, kLatency) == -1);
                finish(host);
            }
        }
    }

    SECTION("re-prepare cycles")
    {
        FakeHost host;
        REQUIRE(host.load(scenario::requireBundle("deck")));
        const Channel channel(host);
        open(host, channel, kFs, 512, true);
        const auto transport = Transport(kFs).tempo(140.0).play();
        for (int cycle = 0; cycle < 4; ++cycle)
        {
            INFO("cycle " << cycle);
            const auto run = host.run({.transport = &transport, .blocks = BlockPlan::flLike(transport, 24000),
                                       .input = InputSource::sine(440.0, 0.25)});
            const DeckStatus s = channel.status();
            checkClean(run, s);
            // The same setup keeps the ring: no new one asked for, and TAPE has it from the first block.
            CHECK(s.ringRequests == 1);
            CHECK(s.ringsBuilt == 1);
            CHECK(s.block.ringReady == 1);
            REQUIRE(host.release());
            REQUIRE(host.prepare({.sampleRate = kFs, .maxBlock = 512}));
        }
        // Another rate needs another ring.
        REQUIRE(host.release());
        REQUIRE(host.prepare({.sampleRate = 96000.0, .maxBlock = 512}));
        REQUIRE(channel.waitForRing(host, 2));
        const auto fast = Transport(96000.0).tempo(140.0).play();
        const auto run = host.run({.transport = &fast, .blocks = BlockPlan::flLike(fast, 48000),
                                   .input = InputSource::sine(440.0, 0.25)});
        const DeckStatus s = channel.status();
        checkClean(run, s);
        CHECK(s.ringRequests == 2);
        CHECK(s.block.ringReady == 1);
        CHECK(s.block.corridor >= static_cast<std::int64_t>(60.0 * 96000.0));
        finish(host);
    }

    SECTION("calls with samples but no buses")
    {
        FakeHost host;
        REQUIRE(host.load(scenario::requireBundle("deck")));
        const Channel channel(host);
        open(host, channel, kFs, 512, false);
        const auto transport = Transport(kFs).tempo(140.0).play();
        const auto blocks = BlockPlan::fixed(24000, 512).flushEvery(10, CallKind::NoBuses, 256);
        const std::size_t noBusCalls = blocks.size() - blocks.audioBlocks();
        const auto run = host.run({.transport = &transport, .blocks = blocks, .input = InputSource::sine(440.0, 0.25)});
        INFO(host.report());
        checkClean(run, channel.status());
        // JUCE asserts twice for each, and the Deck processed each as 256 samples of silence.
        CHECK(channel.status().block.written == 24000 + static_cast<std::int64_t>(noBusCalls) * 256);
        finish(host, 2 * noBusCalls);
    }
}
