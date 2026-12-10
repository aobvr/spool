// DESIGN 13.4 #10, the part MS1 has (PLAN T1.09): an offline render in the MASTER role, with the offline flag, TAPE at
// +119.44 c, and the speed automated during the render.
// Pass: the main output equals the delayed input bit for bit, the automation included (FL's file is the original);
// after the render, the sticky note "Speed automation was not rendered (MASTER role)".
//
// Also checked here, from 6.13 and 6.8.4: the tail reported at activation (infinite in TAPE in real time; 0 in a
// MASTER-role render; the ring's capacity in an EFFECT-role render of TAPE, and 0 in one of THRU, a reopened TAPE save
// waiting for its resume included), and the standing export warning, shown in TAPE with a speed until the offline flag
// has been seen and gone after it.
//
// The armed export print, its length and back-pressure, the lookahead and Stop variants, the EFFECT role's notes and
// the short-render rule are MS3's (T3.05, T3.08).

#include "deck_support.h"

using namespace deckscenario;

TEST_CASE("deck.10", "[fakehost-deck]")
{
    useLogFolder("deck.10");
    const double cents = 1200.0 * std::log2(150.0 / 140.0); // +119.44 c

    FakeHost host;
    REQUIRE(host.load(scenario::requireBundle("deck")));
    const Channel channel(host);
    REQUIRE(host.prepare({.sampleRate = kFs, .maxBlock = 512}));
    channel.command(TestCommand::SetSpeedCents, cents);
    channel.command(TestCommand::SetMode, 1.0);
    REQUIRE(channel.waitForRing(host));

    // Activated in real time with TAPE selected: an infinite tail; TAPE with a speed and no notified render yet in
    // this session: the standing line.
    REQUIRE(host.release());
    REQUIRE(host.prepare({.sampleRate = kFs, .maxBlock = 512}));
    CHECK(host.tailSamples() == Steinberg::Vst::kInfiniteTail);
    {
        const DeckStatus s = channel.status();
        CHECK(s.tapeEffective == 1);
        CHECK(s.exportRole == static_cast<int>(spool::deck::ExportRole::Master));
        CHECK(s.notificationSeen == 0);
        CHECK(s.standingWarning == 1);
    }

    // The render: the host says offline at setup and on every block. MASTER role: no tail.
    REQUIRE(host.release());
    REQUIRE(host.prepare({.sampleRate = kFs, .maxBlock = 512, .offline = true}));
    CHECK(host.tailSamples() == Steinberg::Vst::kNoTail);

    const std::int64_t total = 240000; // 5 s
    const auto transport = Transport(kFs).tempo(140.0).play();
    const Channels in = noise(static_cast<std::size_t>(total), 0.5, 1010);
    const auto speedId = parameterId(host, "Speed");
    const std::vector<ParamPoint> automation = {
        {48000, speedId, normalisedFromCents(300.0)},
        {96000, speedId, normalisedFromCents(-300.0)},
        {144000, speedId, normalisedFromCents(cents)},
    };
    const auto run = host.run({.transport = &transport, .blocks = BlockPlan::flLike(transport, total),
                               .input = InputSource::buffer(in), .automation = automation});
    INFO(host.report());
    CHECK(run.ok());
    CHECK(firstDelayMismatch(run.output, in, kLatency) == -1);
    {
        const DeckStatus s = channel.status();
        CHECK(s.block.rendering == 1);
        CHECK(s.block.lastRenderDetector == static_cast<int>(RenderDetector::OfflineFlag));
        CHECK(s.block.masterOverride == 1);
        CHECK(s.block.renderStartedAt == 0);
        CHECK(s.notificationSeen == 1);
        CHECK(s.standingWarning == 0);
        CHECK((s.notes & spool::deck::kNoteSpeedNotRendered) == 0); // not before the render ends
    }

    // The host leaves offline mode: the render is over, and the speed moved in it.
    REQUIRE(host.release());
    {
        const DeckStatus s = channel.status();
        CHECK(s.block.rendering == 0);
        CHECK((s.notes & spool::deck::kNoteSpeedNotRendered) != 0);
        channel.command(TestCommand::ClearNotes, spool::deck::kNoteSpeedNotRendered);
        CHECK((channel.status().notes & spool::deck::kNoteSpeedNotRendered) == 0);
    }

    // An EFFECT-role render: the tail is the ring's capacity (60 s).
    channel.settings(R"({"exportRole":"EFFECT"})");
    REQUIRE(host.prepare({.sampleRate = kFs, .maxBlock = 512, .offline = true}));
    CHECK(host.tailSamples() == 60u * 48000u);
    REQUIRE(host.release());

    // In THRU there is no tail, in the EFFECT role too (6.13): with FL's "Leave remainder" one would add silence to the
    // export.
    channel.command(TestCommand::SetMode, 0.0);
    REQUIRE(host.prepare({.sampleRate = kFs, .maxBlock = 512, .offline = true}));
    CHECK(host.tailSamples() == Steinberg::Vst::kNoTail);
    REQUIRE(host.release());

    // A TAPE save reopened plays THRU until its resume (11.2): no tail; resumed, the ring's capacity again.
    channel.command(TestCommand::SetMode, 1.0);
    const auto saved = host.getState();
    REQUIRE(saved.has_value());
    REQUIRE(host.setState(*saved));
    CHECK(channel.status().resumePending == 1);
    CHECK(channel.status().exportRole == static_cast<int>(spool::deck::ExportRole::Effect));
    REQUIRE(host.prepare({.sampleRate = kFs, .maxBlock = 512, .offline = true}));
    CHECK(host.tailSamples() == Steinberg::Vst::kNoTail);
    REQUIRE(host.release());
    channel.command(TestCommand::Resume);
    REQUIRE(host.prepare({.sampleRate = kFs, .maxBlock = 512, .offline = true}));
    CHECK(host.tailSamples() == 60u * 48000u);
    REQUIRE(host.release());

    host.idle(std::chrono::milliseconds(100)); // the Deck's timer writes the log
    CHECK(logged(host, "render detected by the host's offline flag"));
    host.unload();
    CHECK(host.errors().empty());
    CHECK(host.juceAssertions() == 0);
}
