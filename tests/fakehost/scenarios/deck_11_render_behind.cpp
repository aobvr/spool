// DESIGN 13.4 #10 and #11 (PLAN T1.09), with TAPE already behind when the render starts: the MASTER role's own
// 66-sample line (6.8.4).
//
// In the MASTER role a render's output is the plain input, 66 samples late, the held speed ignored. A render found at
// once (the host's offline flag, or process() on the message thread) gets it from its first block, bit for bit, from
// the processor's own delay line: the engine's THRU path would come in only behind its 10 ms crossfade out of TAPE.
// deck.10 and deck.11 start their renders on the first block after a prepare, before TAPE has engaged, where the
// engine alone gives the same output. Here TAPE plays about 1 s at -200 c first, at real-time pace (no detector fires,
// and the head falls 0.1 s behind), and then the render starts with the transport running on:
//   - process() moves to the message thread (an export on FL's main thread);
//   - the host switches to offline in setupProcessing between two blocks (the flag, as JUCE's wrapper passes it).
// Pass: up to the render, TAPE (not the delayed input); from the render's first sample on, the delayed input, bit for
// bit, under spool_fakehost and FLFakeHost.

#include "deck_support.h"

using namespace deckscenario;

namespace
{
    constexpr double kCents = -200.0;
    constexpr std::int32_t kBlock = 512;
    constexpr std::int64_t kPlayed = 94 * std::int64_t{kBlock};  // 48,128 samples, about 1 s in real time: TAPE behind
    constexpr std::int64_t kRendered = 48000;      // then 1 s as a render

    void openTape(FakeHost& host, const Channel& channel)
    {
        REQUIRE(host.prepare({.sampleRate = kFs, .maxBlock = kBlock}));
        channel.command(TestCommand::SetSpeedCents, kCents);
        channel.command(TestCommand::SetMode, 1.0);
        REQUIRE(channel.waitForRing(host));
        CHECK(channel.status().exportRole == static_cast<int>(spool::deck::ExportRole::Master));
    }

    // The input 66 samples late from timeline sample `from` on, for `length` samples: what a MASTER render gives there.
    Channels delayedFrom(const Channels& in, std::int64_t from, std::int64_t length)
    {
        Channels out(in.size());
        for (std::size_t c = 0; c < in.size(); ++c)
        {
            const auto& x = in[c];
            for (std::int64_t n = 0; n < length; ++n)
            {
                const std::int64_t source = from + n - kLatency;
                out[c].push_back(source >= 0 && source < static_cast<std::int64_t>(x.size()) ? x[static_cast<std::size_t>(source)]
                                                                                            : 0.0f);
            }
        }
        return out;
    }

    // TAPE as the render found it: playing behind, no render yet.
    void checkBehind(const DeckStatus& s)
    {
        CHECK(s.block.engineState == static_cast<int>(EngineState::Behind));
        CHECK(s.block.tapeEngaged == 1);
        CHECK(s.block.renders == 0);
        CHECK(s.block.rendering == 0);
        CHECK(s.block.gaps == 0);
        CHECK(s.block.seeks == 0);
        // About 1 s at 2^(-200/1200) = 0.891: 0.109 s behind, less what the 80 ms glide took.
        CAPTURE(s.block.lag / kFs);
        CHECK(s.block.lag > 0.09 * kFs);
    }
}

TEST_CASE("deck.11.behind", "[fakehost-deck]")
{
    useLogFolder("deck.11.behind");
    const auto transport = Transport(kFs).tempo(140.0).play();
    const Channels in = noise(static_cast<std::size_t>(kPlayed + kRendered), 0.5, 1113);

    FakeHost host;
    REQUIRE(host.load(scenario::requireBundle("deck")));
    const Channel channel(host);
    openTape(host, channel);

    SECTION("process() moves to the message thread")
    {
        const auto played = host.run({.transport = &transport, .blocks = BlockPlan::fixed(kPlayed, kBlock),
                                      .input = InputSource::buffer(in), .pace = Pace::realTime(1.0)});
        INFO(host.report());
        REQUIRE(played.ok());
        checkBehind(channel.status());
        CHECK(firstDelayMismatch(played.output, in, kLatency) != -1); // TAPE, not the delayed input

        // The transport runs on from where it was: no seek, and the render is found at its first block.
        const auto rendered = host.run({.transport = &transport, .blocks = BlockPlan::fixed(kRendered, kBlock),
                                        .threads = ThreadPlan().processOnMessageThread(), .input = InputSource::buffer(in),
                                        .startSample = kPlayed});
        CHECK(rendered.ok());
        REQUIRE(rendered.samples == kRendered);
        CHECK(firstDelayMismatch(rendered.output, delayedFrom(in, kPlayed, kRendered), 0) == -1);
        const DeckStatus s = channel.status();
        CHECK(s.block.lastRenderDetector == static_cast<int>(RenderDetector::MessageThread));
        CHECK(s.block.renderStartedAt == kPlayed);
        CHECK(s.block.masterOverride == 1);
        CHECK(s.block.renders == 1);
        CHECK(s.block.seeks == 0);
        CHECK(s.block.gaps == 0);
    }

    SECTION("the host switches to offline between two blocks")
    {
        constexpr std::size_t switchAt = static_cast<std::size_t>(kPlayed / kBlock);
        DeckStatus before;
        bool readBefore = false;
        const auto threads = ThreadPlan()
                                 .call(switchAt, "the status before the switch",
                                       [&](FakeHost&) { readBefore = channel.tryStatus(before); }, CallThread::message())
                                 .waited()
                                 .setupProcessing(switchAt, {.sampleRate = kFs, .maxBlock = kBlock, .offline = true},
                                                  CallThread::message())
                                 .waited();
        const auto run = host.run({.transport = &transport, .blocks = BlockPlan::fixed(kPlayed + kRendered, kBlock),
                                   .threads = threads, .input = InputSource::buffer(in), .pace = Pace::realTime(1.0)});
        INFO(host.report());
        CHECK(run.ok());
        REQUIRE(readBefore);
        checkBehind(before);
        // TAPE up to the switch; the delayed input from it on, bit for bit.
        CHECK(firstDelayMismatch(run.output, in, kLatency, 0, static_cast<std::size_t>(kPlayed)) != -1);
        CHECK(firstDelayMismatch(run.output, in, kLatency, static_cast<std::size_t>(kPlayed)) == -1);
        const DeckStatus s = channel.status();
        CHECK(s.block.lastRenderDetector == static_cast<int>(RenderDetector::OfflineFlag));
        CHECK(s.block.renderStartedAt == kPlayed);
        CHECK(s.block.masterOverride == 1);
        CHECK(s.block.renders == 1);
        CHECK(s.block.seeks == 0);
    }

    CHECK(host.release());
    host.unload();
    CHECK(host.errors().empty());
    CHECK(host.juceAssertions() == 0);
}
