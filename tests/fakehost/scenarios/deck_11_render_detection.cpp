// DESIGN 13.4 #11 (PLAN T1.09): offline without the flag.
// Pass: process() on the message thread gives MASTER behaviour from the first block. Faster than real time only:
// MASTER after 2 s, with the sticky note. The standing line shows until a flagged render.
//
// The Deck is in TAPE at -119.44 c in the MASTER role throughout, so TAPE's output visibly differs from the delayed
// input, and "MASTER behaviour" (the delayed input, bit for bit) shows in the audio.
//
// deck.11.print (T3.05): the armed export print without the flag (6.8.3, 6.8.4). A render found at once on the message
// thread is captured from its first block, its head from the PPQ (no presentation latency came); one found only by its
// speed, 2 s in, has lost its head and makes no print, and the tile says why.

#include "deck_export_support.h"

#include <catch2/generators/catch_generators.hpp>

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

TEST_CASE("deck.11.print", "[fakehost-deck]")
{
    useLogFolder("deck.11.print");
    const ExportPlace place("deck.11.print");
    const double cents = 1200.0 * std::log2(140.0 / 150.0);
    const std::string project = "deck11";
    const auto transport = Transport(kFs).tempo(140.0).play();
    const std::int64_t total = 12 * 48000;
    const Channels in = noise(static_cast<std::size_t>(total), 0.5, 1114);

    FakeHost host;
    REQUIRE(host.load(scenario::requireBundle("deck")));
    const Channel channel(host);
    // Armed before the prepare (the FIFO is made there), and armed after it (made at once): both capture.
    const bool armBeforePrepare = GENERATE(true, false);
    if (armBeforePrepare)
        channel.settings(place.armedSettings(project));
    openTape(host, channel, cents);
    if (!armBeforePrepare)
        channel.settings(place.armedSettings(project));

    SECTION("process() on the message thread: printed from the first block")
    {
        const auto run = host.run({.transport = &transport, .blocks = BlockPlan::flLike(transport, total),
                                   .threads = ThreadPlan().processOnMessageThread(), .input = InputSource::buffer(in)});
        INFO(host.report());
        CHECK(run.ok());
        CHECK(firstDelayMismatch(run.output, in, kLatency) == -1);
        REQUIRE(host.release());  // the render ends
        const DeckStatus s = waitForExport(host, channel);
        CHECK(s.block.lastRenderDetector == static_cast<int>(RenderDetector::MessageThread));
        CHECK(s.exportStatus == static_cast<int>(spool::deck::ExportPrintStatus::Done));
        CHECK(s.exportHead == static_cast<int>(spool::deck::ExportHeadSource::Ppq));
        CHECK(s.exportHeadFrames == 0);
        CHECK(s.exportSourceFrames == total);
        CHECK(s.exportFrames == printFrames(total, 14.0 / 15.0));
        const auto files = place.files(project);
        REQUIRE(files.size() == 1);
        CAPTURE(ExportPlace::utf8(files[0].filename()));
        CHECK(ExportPlace::utf8(files[0].filename()).find(" [140-130.667bpm -119c") != std::string::npos);
    }

    SECTION("faster than real time only: no print, and the tile says why")
    {
        const auto run = host.run({.transport = &transport, .blocks = BlockPlan::flLike(transport, total),
                                   .input = InputSource::buffer(in)});
        CHECK(run.ok());
        REQUIRE(host.release());
        const DeckStatus s = waitForExport(host, channel, std::chrono::seconds(10));
        CHECK(s.block.lastRenderDetector == static_cast<int>(RenderDetector::FastCalls));
        CHECK(s.exportStatus == static_cast<int>(spool::deck::ExportPrintStatus::Skipped));
        CHECK(place.files(project).empty());
        host.idle(std::chrono::milliseconds(100));
        CHECK(logged(host, "skipped: no print: the export was recognised only from its speed"));
    }

    host.unload();
    CHECK(host.errors().empty());
    CHECK(host.juceAssertions() == 0);
}
