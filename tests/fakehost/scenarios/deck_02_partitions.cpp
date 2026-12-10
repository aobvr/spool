// DESIGN 13.4 #2 (PLAN T1.09): block invariance.
// Pass: identical outputs for five partitions of the same run, including the STARVED onset.
//
// The run: TAPE at -200 c for 2 s (a slow-down banks 0.22 s), then +300 c (the bank is spent at 1.19x, the pitch sags
// to 1.00x as it runs out, STARVED), then back to 0 at 5 s. The speed moves by host automation. Knots sit at block
// starts (7.3), so in every partition each change starts a block and the 64 samples before it are one block: a moving
// control's ramp is 7.3's one inherent block dependence (withChangeBlocks, deck_support.h). Everywhere else the five
// partitions cut as they like, down to one sample. Loop-slip splices are MS3's (T3.02), so MS1 has none to include.

#include "deck_support.h"

using namespace deckscenario;

TEST_CASE("deck.2", "[fakehost-deck]")
{
    useLogFolder("deck.2");
    const std::int64_t total = 288000; // 6 s
    const std::int64_t upAt = 96000;
    const std::int64_t unityAt = 240000;
    const auto transport = Transport(kFs).tempo(140.0).play();
    const Channels in = noise(static_cast<std::size_t>(total), 0.4, 202);

    struct Partition
    {
        const char* name;
        BlockPlan plan;
    };
    const Partition partitions[] = {
        {"fixed 512", withChangeBlocks(BlockPlan::fixed(total, 512), {upAt, unityAt})},
        {"fixed 37", withChangeBlocks(BlockPlan::fixed(total, 37), {upAt, unityAt})},
        {"FL-like with random splits", withChangeBlocks(BlockPlan::flLike(transport, total).withRandomSplits(0.3, 3), {upAt, unityAt})},
        {"random 1 to 1000", withChangeBlocks(BlockPlan::random(total, 1, 1000, 9), {upAt, unityAt})},
        {"one-sample blocks", withChangeBlocks(BlockPlan::singleSamples(total), {upAt, unityAt})},
    };

    std::vector<std::vector<std::vector<float>>> outputs;
    std::vector<DeckStatus> statuses;
    for (const Partition& partition : partitions)
    {
        INFO(partition.name);
        FakeHost host;
        REQUIRE(host.load(scenario::requireBundle("deck")));
        const Channel channel(host);
        // One prepared block size for all: the ratio pipeline's delay D is the prepared maximum (7.3).
        REQUIRE(host.prepare({.sampleRate = kFs, .maxBlock = 1024}));
        channel.settings(R"({"exportRole":"EFFECT"})");
        channel.command(TestCommand::SetMode, 1.0);
        REQUIRE(channel.waitForRing(host));

        const auto speedId = parameterId(host, "Speed");
        const std::vector<ParamPoint> automation = {
            {0, speedId, normalisedFromCents(-200.0)},
            {upAt, speedId, normalisedFromCents(300.0)},
            {unityAt, speedId, normalisedFromCents(0.0)},
        };
        const auto run = host.run({.transport = &transport, .blocks = partition.plan, .input = InputSource::buffer(in),
                                   .automation = automation});
        INFO(host.report());
        CHECK(run.ok());
        REQUIRE(run.samples == total);
        outputs.push_back(run.output);
        statuses.push_back(channel.status());

        CHECK(host.release());
        host.unload();
        CHECK(host.errors().empty());
        CHECK(host.juceAssertions() == 0);
    }

    // The run did what it should: a bank spent, the sag to 1.00x, STARVED, then unity at the near wall.
    const DeckStatus& first = statuses.front();
    CHECK(first.block.sags == 1);
    CHECK(first.block.sagStartedAt > upAt);
    CHECK(first.block.sagStartedAt < unityAt);
    CHECK(first.block.engineState == static_cast<int>(EngineState::Locked));
    CHECK(first.block.wallViolations == 0);
    CHECK(firstDelayMismatch(outputs.front(), in, kLatency) != -1); // TAPE changed the audio

    for (std::size_t i = 1; i < outputs.size(); ++i)
    {
        INFO("partition " << partitions[i].name << " against " << partitions[0].name);
        CHECK(firstDifference(outputs[i], outputs[0]) == -1);
        CHECK(statuses[i].block.sagStartedAt == first.block.sagStartedAt);
        CHECK(statuses[i].block.sags == first.block.sags);
        CHECK(statuses[i].block.lag == first.block.lag);
    }
}
