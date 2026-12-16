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
// deck.10.print (T3.05) is the rest of 13.4 #10: the armed export print in a MASTER-role render with the flag, at
// +119.44 c. Pass: FL's file (the main output) is the delayed input bit for bit; the sidecar equals the offline resample
// of the input after the render's head (against the exact band-limited signal) with the exact length; no frame is
// dropped as fast as the host goes and at 50x real time (back-pressure). Variants: a 2 s lookahead left set and a Stop
// gesture (FL's output length and head unchanged apart from the gesture, the print unchanged); speed automation during
// the render (FL's output unchanged; the print at the start's value, with the note); the EFFECT role (TAPE output
// rendered, no print; the backlog and starve notes); a render shorter than 10 s (skipped, with the note).

#include "deck_export_support.h"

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

namespace
{
    constexpr std::int64_t kHead = 4800;  // the frames before the song's start: FL's latency makeup, 0.1 s (M7, M20)

    // The song: band-limited partials after kHead silent frames (and a 100 ms margin), gated, as float channels.
    struct Song
    {
        Partials signal;
        Channels frames;
        std::int64_t total = 0;
    };

    Song song(double seconds, std::uint64_t seed)
    {
        Song s;
        s.total = kHead + static_cast<std::int64_t>(seconds * kFs);
        s.signal = makePartials(static_cast<double>(s.total), 0.2, seed, static_cast<double>(kHead) + 4800.0);
        s.frames.assign(2, std::vector<float>(static_cast<std::size_t>(s.total)));
        for (int c = 0; c < 2; ++c)
            for (std::int64_t n = 0; n < s.total; ++n)
                s.frames[static_cast<std::size_t>(c)][static_cast<std::size_t>(n)] = static_cast<float>(s.signal.at(c, static_cast<double>(n)));
        return s;
    }

    // The first block edge at or after `sample` in a plan (JUCE applies a block's automation at its start).
    std::int64_t edgeAtOrAfter(const BlockPlan& plan, std::int64_t sample)
    {
        std::int64_t at = 0;
        for (const auto size : plan.audioBlockSizes())
        {
            if (at >= sample)
                return at;
            at += static_cast<std::int64_t>(size);
        }
        return at;
    }

    // Measured on 2026-12-12 against the exact signal, under both fake hosts alike: rms -137.6 dB and peak -134.3 dB
    // here, rms -134.9 and -136.6 dB in deck.12 (the print kernel's floor, as deck.13). Each limit is the worst measured
    // value plus 1 dB, to the tenth above.
    constexpr double kMaxPrintRmsDb = -133.9;
    constexpr double kMaxPrintPeakDb = -133.3;
}

TEST_CASE("deck.10.print", "[fakehost-deck]")
{
    useLogFolder("deck.10.print");
    const ExportPlace place("deck.10.print");
    const double cents = 1200.0 * std::log2(150.0 / 140.0); // +119.44 c
    const double rate = 15.0 / 14.0;
    const std::string project = "deck10";

    FakeHost host;
    REQUIRE(host.load(scenario::requireBundle("deck")));
    const Channel channel(host);
    channel.settings(place.armedSettings(project));
    channel.command(TestCommand::SetSpeedCents, cents);
    channel.command(TestCommand::SetMode, 1.0);
    REQUIRE(host.prepare({.sampleRate = kFs, .maxBlock = 512}));
    REQUIRE(channel.waitForRing(host));
    REQUIRE(host.release());
    CHECK(channel.status().printArmed == 1);

    const Song input = song(12.0, 1021);
    const auto transport = flRender(kHead);
    const BlockPlan blocks = BlockPlan::flLike(transport, input.total);

    // The render as FL makes it: the presentation latency (input: the frames before the song; output: the device's,
    // ignored), the offline setup, the blocks, and the end.
    auto render = [&](Run run, bool sendLatency = true) {
        if (sendLatency)
        {
            REQUIRE(presentationLatency(host, static_cast<std::uint32_t>(kHead)));
            REQUIRE(presentationLatency(host, 3291, Steinberg::Vst::kOutput));
        }
        REQUIRE(host.prepare({.sampleRate = kFs, .maxBlock = 512, .offline = true}));
        run.transport = &transport;
        const RunResult result = host.run(run);
        REQUIRE(host.release());
        return result;
    };

    // The sidecar: complete, alone in its folder, the exact length, and the resample of the input after the head.
    auto checkSidecar = [&](const DeckStatus& s) {
        CHECK(s.exportStatus == static_cast<int>(spool::deck::ExportPrintStatus::Done));
        CHECK(s.exportHead == static_cast<int>(spool::deck::ExportHeadSource::PresentationLatency));
        CHECK(s.exportHeadFrames == kHead);
        CHECK(s.exportSourceFrames == input.total - kHead);
        CHECK(s.exportFrames == printFrames(input.total - kHead, rate));
        CHECK(s.exportDroppedFrames == 0);
        CHECK(s.exportMissingFrames == 0);
        // 13.4 #17: nothing allocated inside process(), the capture into the FIFO included (development builds count).
        CHECK(s.allocationCounter == 1);
        CHECK(s.block.allocations == 0);
        const auto files = place.files(project);
        REQUIRE(files.size() == 1);
        const std::string name = ExportPlace::utf8(files[0].filename());
        CAPTURE(name);
        CHECK(name.rfind(project + " ", 0) == 0);
        // The BPM pair and the speed; the key the analysis found in the capture may follow (9.7).
        CHECK(name.find(" [140-150bpm +119c") != std::string::npos);
        CHECK(name.find(".partial") == std::string::npos);
        const PrintCheck print = againstExact(files[0], input.signal, rate, kHead);
        CAPTURE(print.residual.rmsDbRelative(), print.residual.peakDbRelative());
        CHECK(print.headerComplete);
        CHECK(static_cast<std::int64_t>(print.frames) == s.exportFrames);
        CHECK(print.residual.rmsDbRelative() <= kMaxPrintRmsDb);
        CHECK(print.residual.peakDbRelative() <= kMaxPrintPeakDb);
    };

    SECTION("as fast as the host goes, the writer slowed: back-pressure, no frame dropped")
    {
        // A Deck whose writer sleeps 10 ms after each piece it takes from the FIFO (development builds): the render
        // outruns it, fills the 2 s FIFO and waits (6.8.3 step 3).
        host.unload();
        scenario::setEnvironment("SPOOL_TEST_SLOW_CAPTURE_MS", "10");
        const bool reloaded = host.load(scenario::requireBundle("deck"));
        scenario::setEnvironment("SPOOL_TEST_SLOW_CAPTURE_MS", std::nullopt);
        REQUIRE(reloaded);
        channel.settings(place.armedSettings(project));
        channel.command(TestCommand::SetSpeedCents, cents);
        channel.command(TestCommand::SetMode, 1.0);
        REQUIRE(host.prepare({.sampleRate = kFs, .maxBlock = 512}));
        REQUIRE(channel.waitForRing(host));
        REQUIRE(host.release());
        const RunResult run = render({.blocks = blocks, .input = InputSource::buffer(input.frames)});
        INFO(host.report());
        CHECK(run.ok());
        CHECK(firstDelayMismatch(run.output, input.frames, kLatency) == -1);
        const DeckStatus s = waitForExport(host, channel);
        checkSidecar(s);
        // The render outran the writer, so it waited for room in the FIFO (6.8.3 step 3).
        CHECK(s.captureWaits > 0);
        host.idle(std::chrono::milliseconds(100));
        CHECK(logged(host, "export print: capture started"));
        CHECK(logged(host, "input presentation latency 4800 samples"));
    }

    SECTION("at 50 times real time")
    {
        const RunResult run = render({.blocks = blocks, .input = InputSource::buffer(input.frames), .pace = Pace::realTime(50.0)});
        CHECK(run.ok());
        CHECK(firstDelayMismatch(run.output, input.frames, kLatency) == -1);
        checkSidecar(waitForExport(host, channel));
    }

    SECTION("a 2 s lookahead left set")
    {
        channel.settings(R"({"lookaheadSec":2})");
        const RunResult run = render({.blocks = blocks, .input = InputSource::buffer(input.frames)});
        CHECK(run.ok());
        CHECK(firstDelayMismatch(run.output, input.frames, kLatency) == -1);
        checkSidecar(waitForExport(host, channel));
    }

    SECTION("a Stop gesture")
    {
        const auto stopId = parameterId(host, "Tape stop");
        const std::int64_t press = edgeAtOrAfter(blocks, kHead + 5 * 48000);
        const std::int64_t lift = edgeAtOrAfter(blocks, kHead + 6 * 48000);
        const RunResult run = render({.blocks = blocks, .input = InputSource::buffer(input.frames),
                                      .automation = {{press, stopId, 1.0}, {lift, stopId, 0.0}}});
        CHECK(run.ok());
        // FL's file: the same length, the delayed input up to the gesture, and the gesture after it.
        CHECK(run.samples == input.total);
        CHECK(firstDelayMismatch(run.output, input.frames, kLatency, 0, static_cast<std::size_t>(press)) == -1);
        CHECK(firstDelayMismatch(run.output, input.frames, kLatency) >= press);
        CHECK(firstDelayMismatch(run.output, input.frames, kLatency) != -1);
        // The print is taken from the input: unchanged.
        checkSidecar(waitForExport(host, channel));
    }

    SECTION("speed automation during the render")
    {
        const auto speedId = parameterId(host, "Speed");
        const std::int64_t moved = edgeAtOrAfter(blocks, kHead + 6 * 48000);
        const RunResult run = render({.blocks = blocks, .input = InputSource::buffer(input.frames),
                                      .automation = {{moved, speedId, normalisedFromCents(300.0)}}});
        CHECK(run.ok());
        CHECK(firstDelayMismatch(run.output, input.frames, kLatency) == -1);
        // The print stays at the start's speed, and its tile says where the speed moved: 6 s at 140 is bar 4.
        checkSidecar(waitForExport(host, channel));
        host.idle(std::chrono::milliseconds(100));
        CHECK(logged(host, "speed moved during the export at bar 4; this print is at +119.44 c"));
        CHECK((channel.status().notes & spool::deck::kNoteSpeedNotRendered) != 0);
    }

    SECTION("the EFFECT role: TAPE is rendered, no print, and the backlog and starve notes")
    {
        channel.settings(R"({"exportRole":"EFFECT"})");
        // A slow-down: FL's file gets TAPE, and the slowed audio still behind the head when the render ends is cut.
        channel.command(TestCommand::SetSpeedCents, -cents);
        RunResult run = render({.blocks = blocks, .input = InputSource::buffer(input.frames)}, false);
        CHECK(run.ok());
        CHECK(firstDelayMismatch(run.output, input.frames, kLatency) != -1);
        DeckStatus s = channel.status();
        CHECK((s.notes & spool::deck::kNoteEffectBacklogCut) != 0);
        // 12 s at 14/15 leave about 0.8 s of input behind the head, heard as 0.8 / (14/15) s.
        CAPTURE(s.effectCutSeconds);
        CHECK(s.effectCutSeconds > 0.5);
        CHECK(s.effectCutSeconds < 1.0);
        CHECK((s.notes & spool::deck::kNoteEffectStarved) == 0);

        // A speed-up with nothing banked plays at 1.00x from its first bar.
        channel.command(TestCommand::ClearNotes, spool::deck::kNoteEffectBacklogCut);
        channel.command(TestCommand::SetSpeedCents, cents);
        run = render({.blocks = blocks, .input = InputSource::buffer(input.frames)}, false);
        CHECK(run.ok());
        s = channel.status();
        CHECK((s.notes & spool::deck::kNoteEffectStarved) != 0);
        CAPTURE(s.effectStarvedBar);
        CHECK(s.effectStarvedBar >= 1.0);
        CHECK(s.effectStarvedBar < 2.0);

        // No print in the EFFECT role (6.8.4).
        host.idle(std::chrono::milliseconds(300));
        CHECK(channel.status().exportStatus == static_cast<int>(spool::deck::ExportPrintStatus::None));
        CHECK(place.files(project).empty());
    }

    SECTION("a render shorter than 10 s is skipped")
    {
        const Song shortSong = song(8.0, 1022);
        const BlockPlan shortBlocks = BlockPlan::flLike(transport, shortSong.total);
        const RunResult run = render({.blocks = shortBlocks, .input = InputSource::buffer(shortSong.frames)});
        CHECK(run.ok());
        const DeckStatus s = waitForExport(host, channel);
        CHECK(s.exportStatus == static_cast<int>(spool::deck::ExportPrintStatus::Skipped));
        CHECK(place.files(project).empty());
        host.idle(std::chrono::milliseconds(100));
        CHECK(logged(host, "skipped: short render skipped"));
    }

    host.unload();
    CHECK(host.errors().empty());
    CHECK(host.juceAssertions() == 0);
}
