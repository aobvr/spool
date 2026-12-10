// The Deck's host parameters as a VST3 host sees them (DESIGN 6.13, 6.14; PLAN T1.09): the six parameters declared
// now so their IDs never change, the speed taper, the Deck's own bypass, and the gesture parameters inert until MS3.
//
//   - Speed (amount): continuous, default at the taper's centre (0 c), units "c", text with two decimals.
//   - Tape stop, Dip, Return and Bypass: two-step choices (a JUCE boolean trips a validator false alarm, 13.7).
//   - Bend: continuous, -1 .. +1, default 0.
//   - Bypass carries VST3's kIsBypass. It is THRU behind the 10 ms crossfade, and the latency stays 66.
//   - Moving stop, dip, bend and return changes nothing in MS1.
//   - A stored setting changed in the window (here the mode) tells the host the project changed (setDirty).

#include "deck_support.h"

#include "pluginterfaces/vst/ivsteditcontroller.h"

using namespace deckscenario;

TEST_CASE("deck.parameters", "[fakehost-deck]")
{
    useLogFolder("deck.parameters");
    FakeHost host;
    REQUIRE(host.load(scenario::requireBundle("deck")));
    const Channel channel(host);
    using Info = Steinberg::Vst::ParameterInfo;

    const auto parameters = host.parameters();
    REQUIRE(parameters.size() == 6);
    const char* titles[] = {"Speed", "Tape stop", "Dip", "Bend", "Return", "Bypass"};
    for (std::size_t i = 0; i < 6; ++i)
    {
        INFO(titles[i]);
        CHECK(parameters[i].title == titles[i]);
        CHECK((parameters[i].flags & Info::kCanAutomate) != 0);
    }
    CHECK(parameters[0].stepCount == 0);
    CHECK(parameters[0].units == "c");
    CHECK(parameters[0].defaultValue == 0.5);
    CHECK(parameters[3].stepCount == 0);
    CHECK(parameters[3].defaultValue == 0.5);
    for (const std::size_t i : {1u, 2u, 4u, 5u})
        CHECK(parameters[i].stepCount == 1);
    CHECK((parameters[5].flags & Info::kIsBypass) != 0);
    for (std::size_t i = 0; i < 5; ++i)
        CHECK((parameters[i].flags & Info::kIsBypass) == 0);

    // The speed's text, through the controller as a host asks for it.
    {
        Steinberg::Vst::String128 text{};
        REQUIRE(host.controller()->getParamStringByValue(parameters[0].id, normalisedFromCents(119.4428), text) == Steinberg::kResultOk);
        const std::u16string shown(reinterpret_cast<const char16_t*>(text));
        CHECK(shown == u"+119.44");
    }

    REQUIRE(host.prepare({.sampleRate = kFs, .maxBlock = 512}));
    channel.settings(R"({"exportRole":"EFFECT"})");
    channel.command(TestCommand::SetMode, 1.0);
    REQUIRE(channel.waitForRing(host));

    // A stored setting changed in the window marks the project modified, as a parameter edit would.
    host.idle(std::chrono::milliseconds(50));
    const auto events = host.params().events();
    CHECK(std::any_of(events.begin(), events.end(), [](const ParamEvent& e) {
        return e.kind == ParamEvent::Kind::SetDirty && e.value == 1.0;
    }));

    SECTION("bypass: THRU behind the crossfade, the latency kept")
    {
        // TAPE at -200 c, so TAPE runs behind; bypass on about 2 s in, off about 3 s in. JUCE applies a block's last
        // automation point at the block's start, so the points sit on block edges (512-sample blocks).
        const std::int64_t total = 192000;
        const std::int64_t on = 188 * 512;
        const std::int64_t off = 281 * 512;
        const auto transport = Transport(kFs).tempo(140.0).play();
        const Channels in = noise(static_cast<std::size_t>(total), 0.5, 2020);
        const std::vector<ParamPoint> automation = {
            {0, parameters[0].id, normalisedFromCents(-200.0)},
            {on, parameters[5].id, 1.0},
            {off, parameters[5].id, 0.0},
        };
        const auto run = host.run({.transport = &transport, .blocks = BlockPlan::fixed(total, 512),
                                   .input = InputSource::buffer(in), .automation = automation});
        INFO(host.report());
        CHECK(run.ok());
        // Before: TAPE, behind. Bypassed, after the 10 ms crossfade: the input 66 samples late, bit for bit.
        CHECK(firstDelayMismatch(run.output, in, kLatency, static_cast<std::size_t>(on) - 512, static_cast<std::size_t>(on)) != -1);
        CHECK(firstDelayMismatch(run.output, in, kLatency, static_cast<std::size_t>(on) + 480, static_cast<std::size_t>(off)) == -1);
        // Bypass off: TAPE again, from rest, so it starts as the delayed input and falls behind.
        CHECK(firstDelayMismatch(run.output, in, kLatency, static_cast<std::size_t>(off) + 9600, static_cast<std::size_t>(total)) != -1);
        const DeckStatus s = channel.status();
        CHECK(s.block.bypassed == 0);
        CHECK(s.block.tapeEngaged == 1);
        CHECK(host.latencySamples() == static_cast<std::uint32_t>(kLatency));
    }

    SECTION("the gesture parameters are inert until MS3")
    {
        // TAPE at unity: anything a gesture did would show against the delayed input.
        const std::int64_t total = 144000;
        const auto transport = Transport(kFs).tempo(140.0).play();
        const Channels in = noise(static_cast<std::size_t>(total), 0.5, 2021);
        const std::vector<ParamPoint> automation = {
            {10000, parameters[1].id, 1.0},  // stop
            {20000, parameters[2].id, 1.0},  // dip
            {30000, parameters[3].id, 0.9},  // bend
            {40000, parameters[4].id, 1.0},  // return
            {60000, parameters[1].id, 0.0},
            {70000, parameters[2].id, 0.0},
            {80000, parameters[3].id, 0.1},
            {90000, parameters[4].id, 0.0},
            {100000, parameters[4].id, 1.0},
        };
        const auto run = host.run({.transport = &transport, .blocks = BlockPlan::flLike(transport, total),
                                   .input = InputSource::buffer(in), .automation = automation});
        INFO(host.report());
        CHECK(run.ok());
        CHECK(firstDelayMismatch(run.output, in, kLatency) == -1);
        const DeckStatus s = channel.status();
        CHECK(s.block.returns == 0);
        CHECK(s.block.engineState == static_cast<int>(EngineState::Locked));
    }

    CHECK(host.release());
    host.unload();
    CHECK(host.errors().empty());
    CHECK(host.juceAssertions() == 0);
}
