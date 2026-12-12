// The Deck's host parameters as a VST3 host sees them (DESIGN 6.13, 6.14; PLAN T1.09, T3.04): the six parameters
// declared in MS1 so their IDs never change, the speed taper, the Deck's own bypass, and the gesture parameters, which
// act from MS3 on (T3.04 wired them; in MS1 they were inert, and this scenario checked that).
//
//   - Speed (amount): continuous, default at the taper's centre (0 c), units "c", text with two decimals.
//   - Tape stop, Dip, Return and Bypass: two-step choices (a JUCE boolean trips a validator false alarm, 13.7).
//   - Bend: continuous, -1 .. +1, default 0.
//   - Bypass carries VST3's kIsBypass. It is THRU behind the 10 ms crossfade, and the latency stays 66.
//   - Each of stop, dip, bend and return moves the tape when automated (6.7); scenarios 7 and 8 check the moves exactly.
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

    SECTION("the gesture parameters act from MS3 on")
    {
        // TAPE at unity, one gesture after another, each departing from the delayed input where it is pressed and not
        // before: a stop held for a second and released (with nothing banked the start lands 12,000 samples late, and
        // Return takes over at the next bar as heard); a dip; a bend to 0.968 for a second, which leaves a lag; then the
        // return parameter, which takes the lag back at the next bar. At the end the Deck is at rest, the input 66 late.
        // The points sit on block edges (JUCE applies a block's last point at its start).
        const std::int64_t stopOn = 20 * 512;
        const std::int64_t stopOff = 113 * 512;
        const std::int64_t dipOn = 400 * 512;
        const std::int64_t bendOn = 660 * 512;
        const std::int64_t bendOff = 755 * 512;
        const std::int64_t returnOn = 900 * 512;
        const std::int64_t total = 1150 * 512;
        const auto transport = Transport(kFs).tempo(140.0).play();
        const Channels in = noise(static_cast<std::size_t>(total), 0.5, 2021);
        const std::vector<ParamPoint> automation = {
            {stopOn, parameters[1].id, 1.0},
            {stopOff, parameters[1].id, 0.0},
            {dipOn, parameters[2].id, 1.0},
            {dipOn + 512, parameters[2].id, 0.0},
            {bendOn, parameters[3].id, 0.1},   // -0.8 of the 4 % range
            {bendOff, parameters[3].id, 0.5},
            {returnOn, parameters[4].id, 1.0},
        };
        const auto run = host.run({.transport = &transport, .blocks = BlockPlan::fixed(total, 512),
                                   .input = InputSource::buffer(in), .automation = automation});
        INFO(host.report());
        CHECK(run.ok());
        const auto delayedFrom = [&](std::int64_t begin, std::int64_t end) {
            return firstDelayMismatch(run.output, in, kLatency, static_cast<std::size_t>(begin), static_cast<std::size_t>(end));
        };
        CHECK(delayedFrom(0, stopOn) == -1);
        CHECK(delayedFrom(stopOn, dipOn) != -1);
        // Back at rest before the dip (the late start's Return came within a bar), and before the bend (the dip's bar and
        // its half-bar catch-up end at dipOn + 123,429).
        CHECK(delayedFrom(dipOn - 24000, dipOn) == -1);
        CHECK(delayedFrom(dipOn, bendOn) != -1);
        CHECK(delayedFrom(dipOn + 123429, bendOn) == -1);
        CHECK(delayedFrom(bendOn, returnOn) != -1);
        CHECK(delayedFrom(total - 24000, total) == -1);
        const DeckStatus s = channel.status();
        CHECK(s.block.returns == 2); // the late start's, and the parameter's
        CHECK(s.block.engineState == static_cast<int>(EngineState::Locked));
        CHECK(s.block.lag == 0.0);
        CHECK(s.block.wallViolations == 0);
    }

    CHECK(host.release());
    host.unload();
    CHECK(host.errors().empty());
    CHECK(host.juceAssertions() == 0);
}
