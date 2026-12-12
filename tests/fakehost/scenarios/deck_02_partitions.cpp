// DESIGN 13.4 #2 (PLAN T1.09; splices T3.08): block invariance.
// Pass: identical outputs for five partitions of the same run, including the STARVED onset.
//
// The run: TAPE at -200 c for 2 s (a slow-down banks 0.22 s), then +300 c (the bank is spent at 1.19x, the pitch sags
// to 1.00x as it runs out, STARVED), then back to 0 at 5 s. The speed moves by host automation. Knots sit at block
// starts (7.3), so in every partition each change starts a block and the 64 samples before it are one block: a moving
// control's ramp is 7.3's one inherent block dependence (withChangeBlocks, deck_support.h). Everywhere else the five
// partitions cut as they like, down to one sample. The splices of loop slip (MS3, T3.02) are in deck.2.splices below.

#include "deck_support.h"

#include <string>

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

        checkNoAllocations(host);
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

// 13.4 #2 with loop slip (MS3, T3.02): the same five partitions through splices. A 1-bar loop at 140 BPM (82,285.714
// samples) with its loop points from the first block (FL 26.2 M4), exactly periodic audio (partials at whole multiples
// of fs / Lambda), and TAPE at +702 c (r = 1.5, typed before the play): PRIMING, the loop confirmed by the audio, the
// first splice from the wall, then a splice every 2 Lambda at the near wall. The speed never moves, so no block before a
// change matters (7.3); and the plans do not split their blocks at the wraps, so three of the five meet each wrap inside
// a block (the tag table moves it back to its sample, T3.01).
//
// The audio dips once a loop, down to 3 % at its quietest, so each splice goes where the dip is (6.6.4: the quietest
// 20 ms). The dip is placed so that the first splice's quietest window starts 40 samples after where the head stands
// when the audio confirms the loop (sample 87,153, a loop and 101 ms in; T3.01): a Deck that took the decision at a
// block's edge instead would search from later, miss that window, and splice elsewhere in each partition.
TEST_CASE("deck.2.splices", "[fakehost-deck]")
{
    useLogFolder("deck.2.splices");
    const std::int64_t total = 576000; // 12 s
    const double lambda = 4.0 * 60.0 * kFs / 140.0;
    constexpr std::int64_t confirmed = 87153;
    const double dipAt = static_cast<double>(confirmed - kLatency + 1 + 40 + 480) - lambda; // the dip's bottom in the loop
    const auto dip = [&](double n) {
        const double phase = n - lambda * std::floor(n / lambda);
        return 1.0 - 0.97 * std::max(0.0, 1.0 - std::abs(phase - dipAt) / 1500.0);
    };
    const auto transport = Transport(kFs).tempo(140.0).loop(0.0, 4.0).play();
    const double cents = 1200.0 * std::log2(1.5);
    std::vector<spool::testaudio::Partial> partials;
    {
        std::uint64_t state = 2002;
        for (int k = 0; k < 8; ++k)
        {
            const double hz = 80.0 * std::pow(12000.0 / 80.0, spool::testaudio::nextUniform(state));
            partials.push_back({std::round(hz * lambda / kFs) * kFs / lambda, 0.05,
                                2.0 * std::numbers::pi * spool::testaudio::nextUniform(state)});
        }
    }
    Channels in(2, std::vector<float>(static_cast<std::size_t>(total)));
    for (std::int64_t n = 0; n < total; ++n)
    {
        double x = 0.0;
        for (const auto& p : partials)
        {
            const double turns = p.hz * static_cast<double>(n) / kFs;
            x += p.amplitude * std::sin(2.0 * std::numbers::pi * (turns - std::floor(turns)) + p.phaseRadians);
        }
        x *= dip(static_cast<double>(n));
        in[0][static_cast<std::size_t>(n)] = static_cast<float>(x);
        in[1][static_cast<std::size_t>(n)] = static_cast<float>(-x);
    }

    struct Partition
    {
        const char* name;
        BlockPlan plan;
    };
    const Partition partitions[] = {
        {"FL-like", BlockPlan::flLike(transport, total)},
        {"fixed 512", BlockPlan::fixed(total, 512)},
        {"FL-like with random splits", BlockPlan::flLike(transport, total).withRandomSplits(0.3, 5)},
        {"random 1 to 1000", BlockPlan::random(total, 1, 1000, 11)},
        {"one-sample blocks", BlockPlan::singleSamples(total)},
    };

    std::vector<std::vector<std::vector<float>>> outputs;
    std::vector<DeckStatus> statuses;
    for (const Partition& partition : partitions)
    {
        INFO(partition.name);
        FakeHost host;
        REQUIRE(host.load(scenario::requireBundle("deck")));
        const Channel channel(host);
        REQUIRE(host.prepare({.sampleRate = kFs, .maxBlock = 1024}));
        channel.settings(R"({"exportRole":"EFFECT"})");
        channel.command(TestCommand::SetSpeedCents, cents);
        channel.command(TestCommand::SetMode, 1.0);
        REQUIRE(channel.waitForRing(host));

        const auto run = host.run({.transport = &transport, .blocks = partition.plan, .input = InputSource::buffer(in)});
        INFO(host.report());
        CHECK(run.ok());
        REQUIRE(run.samples == total);
        outputs.push_back(run.output);
        statuses.push_back(channel.status());
        host.idle(std::chrono::milliseconds(150)); // the Deck's timer writes the log
        CHECK(logged(host, "state PRIMING -> LOOP at w=" + std::to_string(confirmed)));

        checkNoAllocations(host);
        CHECK(host.release());
        host.unload();
        CHECK(host.errors().empty());
        CHECK(host.juceAssertions() == 0);
    }

    // The run did what it should: the loop confirmed, splices made at the near wall, LOOP at the end.
    const DeckStatus& first = statuses.front();
    CHECK(first.block.engineState == static_cast<int>(EngineState::Loop));
    CHECK(first.block.splices >= 3);
    CHECK(first.block.refusals == 0);
    CHECK(first.block.lastSpliceCorrelation >= 0.999);
    CHECK(first.block.wallViolations == 0);
    CHECK(first.block.seeks == 0);

    for (std::size_t i = 1; i < outputs.size(); ++i)
    {
        INFO("partition " << partitions[i].name << " against " << partitions[0].name);
        CHECK(firstDifference(outputs[i], outputs[0]) == -1);
        CHECK(statuses[i].block.splices == first.block.splices);
        CHECK(statuses[i].block.lastSpliceAt == first.block.lastSpliceAt);
        CHECK(statuses[i].block.lastSpliceCorrelation == first.block.lastSpliceCorrelation);
        CHECK(statuses[i].block.bank == first.block.bank);
        CHECK(statuses[i].block.engineState == first.block.engineState);
    }
}
