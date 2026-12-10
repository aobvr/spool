// DESIGN 13.4 #16 (PLAN T1.09): gaps in process calls, host reset.
// Pass: treated as a seek (6.6.5): the lag goes back to rest at the call after the gap or the reset, wD there.
//
// The gap needs a run at real-time pace: in a render (which the fake host's fast runs are, to the Deck) a pause in the
// calls is a slow plugin elsewhere, not a gap. The 0.7 s pause is longer than the Deck's 0.5 s threshold beyond the
// previous block's own length. EFFECT role: see deck_support.h.

#include "deck_support.h"

using namespace deckscenario;

namespace
{
    void openTape(FakeHost& host, const Channel& channel, double cents)
    {
        REQUIRE(host.prepare({.sampleRate = kFs, .maxBlock = 512}));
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

TEST_CASE("deck.16", "[fakehost-deck]")
{
    useLogFolder("deck.16");
    const double cents = -200.0;
    const double rate = ratioFromCents(cents);
    const auto transport = Transport(kFs).tempo(140.0).play();

    SECTION("a gap in the calls while playing")
    {
        FakeHost host;
        REQUIRE(host.load(scenario::requireBundle("deck")));
        const Channel channel(host);
        openTape(host, channel, cents);

        // Fixed 512-sample blocks at real-time pace; no call for 0.7 s before call 141 (sample 72,192).
        const std::int64_t total = 144000;
        constexpr std::size_t gapAt = 141;
        const auto run = host.run({.transport = &transport, .blocks = BlockPlan::fixed(total, 512),
                                   .threads = ThreadPlan().pause(gapAt, std::chrono::milliseconds(700)),
                                   .input = InputSource::sine(440.0, 0.25), .pace = Pace::realTime(1.0)});
        INFO(host.report());
        CHECK(run.ok());
        const DeckStatus s = channel.status();
        CHECK(s.block.gaps == 1);
        CHECK(s.block.seeks == 1);
        CHECK(s.block.lastRenderDetector == static_cast<int>(RenderDetector::None));
        const std::int64_t at = static_cast<std::int64_t>(gapAt) * 512;
        CHECK(s.block.lastDiscontinuity == at);
        // Back to rest at the gap, behind again since: exactly (samples since) * (1 - r).
        CHECK(std::abs(s.block.lag - static_cast<double>(total - at) * (1.0 - rate)) < 1e-3);
        host.idle(std::chrono::milliseconds(100));
        CHECK(logged(host, "in the host's calls, treated as a seek"));
        finish(host);
    }

    SECTION("a host reset while playing")
    {
        FakeHost host;
        REQUIRE(host.load(scenario::requireBundle("deck")));
        const Channel channel(host);
        openTape(host, channel, cents);

        // setProcessing(false) and (true) before call 200: JUCE calls the processor's reset().
        const std::int64_t total = 192000;
        constexpr std::size_t resetAt = 200;
        const auto threads = ThreadPlan()
                                 .setProcessing(resetAt, false, CallThread::message()).waited()
                                 .setProcessing(resetAt, true, CallThread::message()).waited();
        const auto run = host.run({.transport = &transport, .blocks = BlockPlan::fixed(total, 512), .threads = threads,
                                   .input = InputSource::sine(440.0, 0.25)});
        INFO(host.report());
        CHECK(run.ok());
        const DeckStatus s = channel.status();
        CHECK(s.block.resets == 1);
        CHECK(s.block.seeks == 1);
        const std::int64_t at = static_cast<std::int64_t>(resetAt) * 512;
        CHECK(s.block.lastDiscontinuity == at);
        CHECK(std::abs(s.block.lag - static_cast<double>(total - at) * (1.0 - rate)) < 1e-3);
        host.idle(std::chrono::milliseconds(100));
        CHECK(logged(host, "host reset, treated as a seek"));
        finish(host);
    }
}
