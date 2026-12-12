// DESIGN 13.4 #8 (PLAN T3.04): dip.
// Pass: returns exactly; never reads unwritten input.
//
// The `Dip` parameter's rising edge plays the input at dipRatio (0.5 by default) for dipBeats (4: one bar at 140 BPM,
// 82,286 samples), then catches up at 2x for (1 - x) of that, landing exactly on the input with nothing banked (6.7).
// Before the dip and from the landing on, the output is the input 66 samples late, bit for bit; the head never comes
// nearer than L_D (no wall violation) and never reads older than its floor. Gestures also render in a MASTER-role export
// (6.6.3 EXPORT, 6.7): the dip is in FL's file, the held speed is not.

#include "deck_support.h"

#include <string>

using namespace deckscenario;

namespace
{
    constexpr std::int64_t kBar = 82286; // GesturePlan::dipSamples(4, 140, 48000)

    struct Played
    {
        Channels output;
        DeckStatus before;
        DeckStatus after;
    };

    // Two pieces: up to the dip, then the rest.
    Played play(FakeHost& host, const Channel& channel, const Transport& transport, const Channels& in, std::int64_t dipAt,
                std::int64_t total)
    {
        const auto dipId = parameterId(host, "Dip");
        Played p;
        p.output.resize(2);
        const auto first = host.run({.transport = &transport, .blocks = BlockPlan::fixed(dipAt, 512),
                                     .input = InputSource::buffer(in)});
        INFO(host.report());
        REQUIRE(first.ok());
        p.before = channel.status();
        const std::vector<ParamPoint> automation = {{dipAt, dipId, 1.0}, {dipAt + 512, dipId, 0.0}};
        const auto second = host.run({.transport = &transport, .blocks = BlockPlan::fixed(total - dipAt, 512),
                                      .input = InputSource::buffer(in), .automation = automation, .startSample = dipAt});
        REQUIRE(second.ok());
        p.after = channel.status();
        for (std::size_t c = 0; c < 2; ++c)
        {
            p.output[c] = first.output[c];
            p.output[c].insert(p.output[c].end(), second.output[c].begin(), second.output[c].end());
        }
        return p;
    }

    void finish(FakeHost& host)
    {
        checkNoAllocations(host);
        CHECK(host.release());
        host.unload();
        CHECK(host.errors().empty());
        CHECK(host.juceAssertions() == 0);
    }
}

TEST_CASE("deck.8", "[fakehost-deck]")
{
    useLogFolder("deck.8");
    const auto transport = Transport(kFs).tempo(140.0).play();
    constexpr std::int64_t dipAt = 94 * 512;

    SECTION("the dip returns exactly and never reads unwritten input")
    {
        struct Case
        {
            const char* settings;
            double x;
            std::int64_t length;
        };
        // One bar at x = 0.5 (the defaults), and half a bar at x = 0.25 (dipRatio and dipBeats from the window).
        for (const Case c : {Case{R"({"exportRole":"EFFECT"})", 0.5, kBar},
                             Case{R"({"exportRole":"EFFECT","dipRatio":0.25,"dipBeats":2})", 0.25, 41143}})
        {
            INFO("x = " << c.x);
            const auto catchUp = static_cast<std::int64_t>(std::ceil((1.0 - c.x) * static_cast<double>(c.length) - 1e-9));
            const std::int64_t landed = dipAt + c.length + catchUp;
            const std::int64_t total = landed + 48000;
            FakeHost host;
            REQUIRE(host.load(scenario::requireBundle("deck")));
            const Channel channel(host);
            REQUIRE(host.prepare({.sampleRate = kFs, .maxBlock = 512}));
            channel.settings(c.settings);
            channel.command(TestCommand::SetMode, 1.0);
            REQUIRE(channel.waitForRing(host));
            const Channels in = noise(static_cast<std::size_t>(total), 0.5, 808);
            const Played p = play(host, channel, transport, in, dipAt, total);

            CHECK(firstDelayMismatch(p.output, in, kLatency, 0, static_cast<std::size_t>(dipAt)) == -1);
            CHECK(firstDelayMismatch(p.output, in, kLatency, static_cast<std::size_t>(dipAt), static_cast<std::size_t>(landed)) != -1);
            CHECK(firstDelayMismatch(p.output, in, kLatency, static_cast<std::size_t>(landed)) == -1);
            CHECK(p.after.block.engineState == static_cast<int>(EngineState::Locked));
            CHECK(p.after.block.lag == 0.0);
            CHECK(p.after.block.wallViolations == 0);
            CHECK(p.after.block.floorReads == p.before.block.floorReads);
            CHECK(p.after.block.seeks == 0);
            CHECK(p.after.block.returns == 0);

            host.idle(std::chrono::milliseconds(150));
            CHECK(logged(host, "state LOCKED -> GESTURE at w=" + std::to_string(dipAt)));
            CHECK(logged(host, "state GESTURE -> LOCKED at w=" + std::to_string(landed)));
            finish(host);
        }
    }

    SECTION("in a MASTER-role export the dip is in FL's file and the held speed is not")
    {
        // The offline flag from the first block, TAPE at +119.44 c: FL's file is the input 66 samples late, the speed
        // ignored (6.8.4), except for the dip, which renders as heard at x times the ignored speed's 1.00x.
        const std::int64_t landed = dipAt + kBar + kBar / 2;
        const std::int64_t total = landed + 48000;
        FakeHost host;
        REQUIRE(host.load(scenario::requireBundle("deck")));
        const Channel channel(host);
        REQUIRE(host.prepare({.sampleRate = kFs, .maxBlock = 512, .offline = true}));
        channel.command(TestCommand::SetSpeedCents, 119.44);
        channel.command(TestCommand::SetMode, 1.0);
        REQUIRE(channel.waitForRing(host));
        const Channels in = noise(static_cast<std::size_t>(total), 0.5, 809);
        const Played p = play(host, channel, transport, in, dipAt, total);

        CHECK(p.before.block.rendering == 1);
        CHECK(p.before.block.renderDetector == static_cast<int>(RenderDetector::OfflineFlag));
        CHECK(p.before.block.masterOverride == 1);
        CHECK(p.after.block.masterOverride == 0); // the 66-sample line gave way to the engine
        CHECK(p.after.block.tapeEngaged == 1);
        CHECK(firstDelayMismatch(p.output, in, kLatency, 0, static_cast<std::size_t>(dipAt)) == -1);
        CHECK(firstDelayMismatch(p.output, in, kLatency, static_cast<std::size_t>(dipAt), static_cast<std::size_t>(landed)) != -1);
        CHECK(firstDelayMismatch(p.output, in, kLatency, static_cast<std::size_t>(landed)) == -1);
        CHECK(p.after.block.engineState == static_cast<int>(EngineState::Locked));
        CHECK(p.after.block.wallViolations == 0);
        finish(host);
    }
}
