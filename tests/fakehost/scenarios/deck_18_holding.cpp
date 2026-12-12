// DESIGN 13.4 #18 (PLAN T1.09; the next bar T3.08): HOLDING.
// Pass: after a slow-down returns to speed 0, HOLDING shows the lag; Return splices back on the next bar.
//
// deck.18 presses the window's Return button through the test channel: MS1's immediate resync (T1.07), which the window's
// HOLDING line still offers. deck.18.bar automates the `return` parameter (MS3, T3.04): RETURNING until the head reaches
// the next bar line of the audio it plays (returnQuant BAR, the default), then the resync behind the fast-attack
// crossfade. EFFECT role: see deck_support.h.

#include "deck_support.h"

#include <string>

using namespace deckscenario;

namespace
{
    // The first sample whose PPQ (140 BPM from 0 at sample 0) reaches `beats`, within the Deck's 1e-6 beat.
    std::int64_t sampleOfBeat(double beats)
    {
        const double perSample = 140.0 / 60.0 / kFs;
        auto s = static_cast<std::int64_t>(std::floor(beats / perSample));
        while (static_cast<double>(s) * perSample < beats - 1e-6)
            ++s;
        while (s > 0 && static_cast<double>(s - 1) * perSample >= beats - 1e-6)
            --s;
        return s;
    }
}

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

    checkNoAllocations(host);
    CHECK(host.release());
    host.unload();
    CHECK(host.errors().empty());
    CHECK(host.juceAssertions() == 0);
}

TEST_CASE("deck.18.bar", "[fakehost-deck]")
{
    useLogFolder("deck.18.bar");
    FakeHost host;
    REQUIRE(host.load(scenario::requireBundle("deck")));
    const Channel channel(host);
    REQUIRE(host.prepare({.sampleRate = kFs, .maxBlock = 512}));
    channel.settings(R"({"exportRole":"EFFECT"})");
    channel.command(TestCommand::SetMode, 1.0);
    REQUIRE(channel.waitForRing(host));

    // HOLDING as in deck.18, then the `return` parameter pressed at 4.27 s (on, and off four blocks later; the points on
    // block edges, where JUCE applies them). The head plays the input (66 + lag) late; Return waits for the first
    // sample whose audio is at the next bar line (4/4 from PPQ 0), then resyncs to rest behind the 12 ms crossfade.
    constexpr std::int64_t holdingFrom = 192000;
    constexpr std::int64_t pressAt = 400 * 512;
    constexpr std::int64_t waitingAt = 410 * 512;
    constexpr std::int64_t total = 600 * 512;
    constexpr std::int64_t resyncOut = 576; // the fast-attack crossfade's 12 ms (7.4)
    const auto transport = Transport(kFs).tempo(140.0).play();
    const Channels in = noise(static_cast<std::size_t>(total), 0.5, 1819);
    const auto speedId = parameterId(host, "Speed");
    const auto returnId = parameterId(host, "Return");
    const std::vector<ParamPoint> slowDown = {
        {0, speedId, normalisedFromCents(-300.0)},
        {96000, speedId, normalisedFromCents(0.0)},
    };
    const auto first = host.run({.transport = &transport, .blocks = BlockPlan::fixed(holdingFrom, 512),
                                 .input = InputSource::buffer(in), .automation = slowDown});
    INFO(host.report());
    REQUIRE(first.ok());
    const DeckStatus holding = channel.status();
    REQUIRE(holding.block.engineState == static_cast<int>(EngineState::Holding));
    const auto lag = static_cast<std::int64_t>(holding.block.lag);
    REQUIRE(holding.block.lag == static_cast<double>(lag));
    const std::int64_t late = kLatency + lag;

    // The audio heard at the press is `late` behind; the return starts where the head reaches the next bar line of it.
    const double heardPpq = static_cast<double>(pressAt - late) * 140.0 / 60.0 / kFs;
    const double barLine = std::ceil((heardPpq - 1e-6) / 4.0) * 4.0;
    const std::int64_t returnAt = sampleOfBeat(barLine) + late;
    INFO("lag " << lag << ", pressed at " << pressAt << " hearing beat " << heardPpq << ", the bar line at beat " << barLine
                << ", the return at " << returnAt);
    REQUIRE(returnAt > waitingAt);
    REQUIRE(returnAt + resyncOut < total);

    // Until the press, HOLDING; from the press until the bar line, RETURNING, still `late` behind.
    const std::vector<ParamPoint> press = {{pressAt, returnId, 1.0}, {pressAt + 4 * 512, returnId, 0.0}};
    Channels output(2);
    std::int64_t at = holdingFrom;
    std::vector<DeckStatus> statuses;
    for (const std::int64_t end : {waitingAt, total})
    {
        std::vector<ParamPoint> points;
        for (const ParamPoint& point : press)
            if (point.sample >= at && point.sample < end)
                points.push_back(point);
        const auto run = host.run({.transport = &transport, .blocks = BlockPlan::fixed(end - at, 512),
                                   .input = InputSource::buffer(in), .automation = points, .startSample = at});
        REQUIRE(run.ok());
        for (std::size_t c = 0; c < 2; ++c)
            output[c].insert(output[c].end(), run.output[c].begin(), run.output[c].end());
        statuses.push_back(channel.status());
        at = end;
    }

    const DeckStatus& waiting = statuses[0];
    CHECK(waiting.block.engineState == static_cast<int>(EngineState::Returning));
    CHECK(waiting.block.returnPending == 1);
    CHECK(waiting.block.lag == static_cast<double>(lag));
    CHECK(waiting.block.returnBeatsLeft > 0.0);
    CHECK(waiting.block.returnBeatsLeft <= 4.0);
    const DeckStatus& last = statuses[1];
    CHECK(last.block.engineState == static_cast<int>(EngineState::Locked));
    CHECK(last.block.returns == 1);
    CHECK(last.block.lag == 0.0);
    CHECK(last.block.wallViolations == 0);
    CHECK(last.block.seeks == 0);

    // `late` behind until the return's crossfade (its first sample is still all old), then the input 66 late, bit for bit.
    const auto offset = static_cast<std::size_t>(holdingFrom);
    Channels shifted(2);
    for (std::size_t c = 0; c < 2; ++c)
    {
        shifted[c].assign(offset, 0.0f);
        shifted[c].insert(shifted[c].end(), output[c].begin(), output[c].end());
    }
    CHECK(firstDelayMismatch(shifted, in, late, offset) == returnAt + 1);
    CHECK(firstDelayMismatch(shifted, in, kLatency, static_cast<std::size_t>(returnAt + resyncOut)) == -1);

    host.idle(std::chrono::milliseconds(150)); // the Deck's timer writes the log
    CHECK(logged(host, "state HOLDING -> RETURNING at w=" + std::to_string(pressAt)));
    CHECK(logged(host, "state RETURNING -> LOCKED at w=" + std::to_string(returnAt)));

    checkNoAllocations(host);
    CHECK(host.release());
    host.unload();
    CHECK(host.errors().empty());
    CHECK(host.juceAssertions() == 0);
}
