// DESIGN 13.4 #1 (PLAN T1.09): THRU, and TAPE at unity including a transport start, every block pattern.
// Pass: the output equals the input delayed 66 samples, bit for bit.
//
// The run is stopped for 0.5 s, plays, stops at 2.5 s and plays again from 3 s, so TAPE meets two transport starts
// and a stop. Each block pattern gets a fresh Deck: fixed 512, FL-like with random splits and parameter flushes,
// random lengths, 8192-sample blocks and one-sample blocks; then mono buses. TAPE runs in the EFFECT role, so the
// fake host's faster-than-real-time calls (a render, to the Deck) still play TAPE (deck_support.h).

#include "deck_support.h"

using namespace deckscenario;

namespace
{
    struct Pattern
    {
        const char* name;
        std::int32_t maxBlock;
        BlockPlan plan;
    };

    std::vector<Pattern> patterns(const Transport& transport, std::int64_t total)
    {
        return {
            {"fixed 512", 512, BlockPlan::fixed(total, 512)},
            {"FL-like with random splits and flushes", 512,
             BlockPlan::flLike(transport, total).withRandomSplits(0.25, 11).flushEvery(40).flushEvery(97, CallKind::EmptyWithBuses)},
            {"random 1 to 700", 700, BlockPlan::random(total, 1, 700, 5)},
            {"fixed 8192", 8192, BlockPlan::fixed(total, 8192)},
            {"one-sample blocks", 512, BlockPlan::singleSamples(total / 4)},
        };
    }

    void checkUnity(bool tape, const Pattern& pattern, const Transport& transport, const Channels& in, int channels)
    {
        INFO((tape ? "TAPE at unity, " : "THRU, ") << pattern.name << ", " << channels << " channel(s)");
        FakeHost host;
        REQUIRE(host.load(scenario::requireBundle("deck")));
        const Channel channel(host);
        REQUIRE(host.prepare({.sampleRate = kFs, .maxBlock = pattern.maxBlock, .inputChannels = channels, .outputChannels = channels}));
        if (tape)
        {
            channel.settings(R"({"exportRole":"EFFECT"})");
            channel.command(TestCommand::SetMode, 1.0);
            REQUIRE(channel.waitForRing(host));
        }

        const auto run = host.run({.transport = &transport, .blocks = pattern.plan, .input = InputSource::buffer(in)});
        INFO(host.report());
        CHECK(run.ok());
        REQUIRE(run.output.size() == static_cast<std::size_t>(channels));
        CHECK(firstDelayMismatch(run.output, in, kLatency) == -1);

        const DeckStatus s = channel.status();
        CHECK(s.block.wallViolations == 0);
        if (tape)
        {
            // TAPE really ran: the ring was in use and the engine was in the corridor's states, not IDLE.
            CHECK(s.block.ringReady == 1);
            CHECK(s.block.tapeEngaged == 1);
            CHECK(s.block.starts >= 1);
            CHECK((s.block.engineState == static_cast<int>(EngineState::Locked)
                   || s.block.engineState == static_cast<int>(EngineState::Stopped)));
        }
        else
        {
            CHECK(s.block.engineState == static_cast<int>(EngineState::Idle));
            CHECK(s.ringRequests == 0);  // a Deck that stays in THRU costs no ring (6.6.1)
        }

        CHECK(host.release());
        host.unload();
        CHECK(host.errors().empty());
        CHECK(host.juceAssertions() == 0);
    }
}

TEST_CASE("deck.1", "[fakehost-deck]")
{
    useLogFolder("deck.1");
    const std::int64_t total = 192000; // 4 s
    const auto transport = Transport(kFs).tempo(140.0).play(24000).stop(120000).play(144000);
    const Channels in = noise(static_cast<std::size_t>(total), 0.5, 101);

    for (const bool tape : {false, true})
        for (const Pattern& pattern : patterns(transport, total))
            checkUnity(tape, pattern, transport, in, 2);

    // Mono in and out (6.13), both modes.
    const Channels mono = noise(static_cast<std::size_t>(total), 0.5, 707, 1);
    const Pattern flLike{"FL-like", 512, BlockPlan::flLike(transport, total)};
    for (const bool tape : {false, true})
        checkUnity(tape, flLike, transport, mono, 1);
}
