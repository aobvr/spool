// DESIGN 13.4 #18 (PLAN T1.09): HOLDING.
// Pass: after a slow-down returns to speed 0, HOLDING shows the lag; Return goes back to rest.
//
// MS1's Return is the window's button and an immediate resync (T1.07); "on the next bar" needs the tag table and
// waits for MS3 (T3.01, T3.08). The `return` parameter is declared but inert until then (6.14), so the scenario presses
// the window's button through the test channel. EFFECT role: see deck_support.h.

#include "deck_support.h"

using namespace deckscenario;

TEST_CASE("deck.18", "[fakehost-deck]")
{
    useLogFolder("deck.18");
    FakeHost host;
    REQUIRE(host.load(scenario::requireBundle("deck")));
    const Channel channel(host);
    REQUIRE(host.prepare({.sampleRate = kFs, .maxBlock = 512}));
    channel.settings(R"({"exportRole":"EFFECT"})");
    channel.command(TestCommand::SetMode, 1.0);
    REQUIRE(channel.waitForRing(host));

    // -300 c for 2 s, then 0: the 80 ms glide brings the rate back to exactly 1, the unity micro-glide makes the
    // position whole, and the Deck holds the lag it built, playing the input at 1.00x.
    const std::int64_t first = 192000; // 4 s: HOLDING is reached about 0.8 s after the speed is back at 0
    const std::int64_t total = 288000; // 6 s
    const auto transport = Transport(kFs).tempo(140.0).play();
    const Channels in = noise(static_cast<std::size_t>(total), 0.5, 1818);
    const auto speedId = parameterId(host, "Speed");
    const std::vector<ParamPoint> automation = {
        {0, speedId, normalisedFromCents(-300.0)},
        {96000, speedId, normalisedFromCents(0.0)},
    };
    const auto run = host.run({.transport = &transport, .blocks = BlockPlan::fixed(first, 512),
                               .input = InputSource::buffer(in), .automation = automation});
    INFO(host.report());
    CHECK(run.ok());
    const DeckStatus holding = channel.status();
    CHECK(holding.block.engineState == static_cast<int>(EngineState::Holding));
    CHECK(holding.block.requestedRate == 1.0);
    CHECK(holding.block.playedRate == 1.0);
    // 2 s at 2^(-300/1200) builds 0.32 s, plus what the glide back adds.
    CAPTURE(holding.block.lag);
    CHECK(holding.block.lag > 0.3 * kFs);
    CHECK(holding.block.lag < 0.4 * kFs);
    CHECK(holding.block.lag == std::floor(holding.block.lag)); // whole: HOLDING copies samples
    // HOLDING is the input at 1.00x, (66 + lag) samples late, bit for bit: over the last half second.
    const auto late = static_cast<std::int64_t>(kLatency + holding.block.lag);
    CHECK(firstDelayMismatch(run.output, in, late, static_cast<std::size_t>(first) - 24000) == -1);

    // Return, pressed before the 10th block of the next run: the lag goes back to rest behind the normalised
    // crossfade (1.5 ms in, 12 ms out), and the output is the delayed input again.
    bool pressed = false;
    constexpr std::size_t returnAt = 10;
    const auto threads = ThreadPlan().call(returnAt, "Return", [&](FakeHost&) { pressed = channel.tryCommand(TestCommand::Return); },
                                           CallThread::message()).waited();
    const auto after = host.run({.transport = &transport, .blocks = BlockPlan::fixed(total - first, 512), .threads = threads,
                                 .input = InputSource::buffer(in), .startSample = first});
    CHECK(after.ok());
    CHECK(pressed);
    const DeckStatus back = channel.status();
    CHECK(back.block.returns == 1);
    CHECK(back.block.engineState == static_cast<int>(EngineState::Locked));
    CHECK(back.block.lag == 0.0);
    CHECK(back.block.wallViolations == 0);

    // From the crossfade's end on, the input delayed 66 samples, bit for bit.
    const std::size_t from = returnAt * 512 + 576;
    std::int64_t mismatch = -1;
    for (std::size_t c = 0; c < 2 && mismatch < 0; ++c)
        for (std::size_t i = from; i < after.output[c].size(); ++i)
        {
            const float expected = in[c][static_cast<std::size_t>(first) + i - kLatency];
            if (std::memcmp(&after.output[c][i], &expected, sizeof(float)) != 0)
            {
                mismatch = static_cast<std::int64_t>(i);
                break;
            }
        }
    CHECK(mismatch == -1);

    CHECK(host.release());
    host.unload();
    CHECK(host.errors().empty());
    CHECK(host.juceAssertions() == 0);
}
