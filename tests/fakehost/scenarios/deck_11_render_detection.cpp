// DESIGN 13.4 #11 (PLAN T1.09): offline without the flag.
// Pass: process() on the message thread gives MASTER behaviour from the first block. Faster than real time only:
// MASTER after 2 s, with the sticky note. The standing line shows until a flagged render.
//
// The Deck is in TAPE at -119.44 c in the MASTER role throughout, so TAPE's output visibly differs from the delayed
// input, and "MASTER behaviour" (the delayed input, bit for bit) shows in the audio.

#include "deck_support.h"

using namespace deckscenario;

namespace
{
    constexpr std::int64_t kFastAudio = 96000; // 2 s at 48 kHz: detector 3's threshold (6.8.4)

    void openTape(FakeHost& host, const Channel& channel, double cents)
    {
        REQUIRE(host.prepare({.sampleRate = kFs, .maxBlock = 512}));
        channel.command(TestCommand::SetSpeedCents, cents);
        channel.command(TestCommand::SetMode, 1.0);
        REQUIRE(channel.waitForRing(host));
    }
}

TEST_CASE("deck.11", "[fakehost-deck]")
{
    useLogFolder("deck.11");
    const double cents = 1200.0 * std::log2(140.0 / 150.0);
    const auto transport = Transport(kFs).tempo(140.0).play();

    FakeHost host;
    REQUIRE(host.load(scenario::requireBundle("deck")));
    const Channel channel(host);
    openTape(host, channel, cents);
    CHECK(channel.status().standingWarning == 1);

    SECTION("process() on the message thread")
    {
        const std::int64_t total = 144000;
        const Channels in = noise(static_cast<std::size_t>(total), 0.5, 1111);
        const auto run = host.run({.transport = &transport, .blocks = BlockPlan::flLike(transport, total),
                                   .threads = ThreadPlan().processOnMessageThread(), .input = InputSource::buffer(in)});
        INFO(host.report());
        CHECK(run.ok());
        // MASTER behaviour from the first block: FL's file is the delayed input, bit for bit.
        CHECK(firstDelayMismatch(run.output, in, kLatency) == -1);
        const DeckStatus s = channel.status();
        CHECK(s.block.lastRenderDetector == static_cast<int>(RenderDetector::MessageThread));
        CHECK(s.block.renderStartedAt == 0);
        CHECK(s.block.masterOverride == 1);
        CHECK(s.block.renders == 1);
        CHECK(s.standingWarning == 1); // no flag: the line stays
        CHECK((s.notes & spool::deck::kNoteLateRenderDetection) == 0);
        host.idle(std::chrono::milliseconds(100));
        CHECK(logged(host, "render detected by process() on the message thread"));
    }

    SECTION("faster than real time only")
    {
        const std::int64_t total = 288000; // 6 s, as fast as the fake host goes
        const Channels in = noise(static_cast<std::size_t>(total), 0.5, 1112);
        const auto run = host.run({.transport = &transport, .blocks = BlockPlan::flLike(transport, total),
                                   .input = InputSource::buffer(in)});
        INFO(host.report());
        CHECK(run.ok());
        const DeckStatus s = channel.status();
        CHECK(s.block.lastRenderDetector == static_cast<int>(RenderDetector::FastCalls));
        CHECK(s.block.masterOverride == 0);
        // Detected 2 s in, at the first block after 2 s of audio.
        const std::int64_t found = s.block.renderStartedAt;
        CAPTURE(found);
        CHECK(found >= kFastAudio);
        CHECK(found < kFastAudio + 512);
        // Before: TAPE (behind, so not the delayed input). After TAPE's 10 ms crossfade to THRU: the delayed input,
        // bit for bit.
        CHECK(firstDelayMismatch(run.output, in, kLatency, 0, static_cast<std::size_t>(found)) != -1);
        CHECK(firstDelayMismatch(run.output, in, kLatency, static_cast<std::size_t>(found) + 480) == -1);
        // The sticky note, and still the standing line (detector 3 is not a notification).
        CHECK((s.notes & spool::deck::kNoteLateRenderDetection) != 0);
        CHECK(s.standingWarning == 1);
        CHECK(s.notificationSeen == 0);
        host.idle(std::chrono::milliseconds(100));
        CHECK(logged(host, "render detected by calls faster than real time for 2 s"));
    }

    SECTION("the standing line until a flagged render")
    {
        CHECK(channel.status().standingWarning == 1);
        REQUIRE(host.release());
        REQUIRE(host.prepare({.sampleRate = kFs, .maxBlock = 512, .offline = true}));
        const std::int64_t total = 48000;
        const auto run = host.run({.transport = &transport, .blocks = BlockPlan::flLike(transport, total),
                                   .input = InputSource::sine(440.0, 0.25)});
        CHECK(run.ok());
        REQUIRE(host.release());
        REQUIRE(host.prepare({.sampleRate = kFs, .maxBlock = 512}));
        const DeckStatus s = channel.status();
        CHECK(s.notificationSeen == 1);
        CHECK(s.standingWarning == 0);
        CHECK(s.tapeEffective == 1);
        CHECK(s.speedCents == cents);
    }

    CHECK(host.release());
    host.unload();
    CHECK(host.errors().empty());
    CHECK(host.juceAssertions() == 0);
}
