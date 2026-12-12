// DESIGN 13.4 #7 (PLAN T3.04): stop, hold, start.
// Pass: with a bank of at least r T / 2 the start lands exactly; with none it ends r T / 2 late, then returns on the next
// bar as heard.
//
// The `Tape stop` parameter is automated as FL would: on, held, off. The stop ramps the rate to 0 over 0.5 s (stopMs);
// stopped, the output is silent; released, the head is placed r T / 2 ahead of steady playback and spins up over 0.5 s
// (startMs), landing on it (6.7). A reported lookahead is the bank (it stays d0 in the fast run, which the Deck takes for
// a render, 6.6.1); without one the start lands late by T / 2 = 12,000 samples, holds that lag, and Return takes over at
// the next bar of the audio being heard (returnQuant BAR, the default; the bar is the host's time signature's), or at the
// next beat (returnQuant BEAT). JUCE applies a block's last automation point at
// the block's start, so the points sit on block edges (512-sample blocks). EFFECT role: see deck_support.h. The states
// are read as integers: spool::CorridorState::Gesture is 11 and Returning 12 (DeckStatus.h's EngineState gains them with
// the window's task, T3.07, and the fake host does not link spool_core).

#include "deck_support.h"

#include <string>

using namespace deckscenario;

namespace
{
    constexpr int kGesture = 11;
    constexpr int kReturning = 12;
    constexpr std::int64_t kRamp = 24000;       // 500 ms at 48 kHz: stopMs and startMs
    constexpr std::int64_t kResyncOut = 576;    // the fast-attack crossfade's 12 ms (7.4)
    constexpr double kBpm = 140.0;

    // The first sample whose PPQ (from 0 at sample 0) reaches `beats`, within the Deck's 1e-6 beat (GesturePlan).
    std::int64_t sampleOfBeat(double beats)
    {
        const double perSample = kBpm / 60.0 / kFs;
        auto s = static_cast<std::int64_t>(std::floor(beats / perSample));
        while (static_cast<double>(s) * perSample < beats - 1e-6)
            ++s;
        while (s > 0 && static_cast<double>(s - 1) * perSample >= beats - 1e-6)
            --s;
        return s;
    }

    // The next bar line (4/4) at or after the position, as the Deck's GesturePlan::nextGridLine.
    double nextBar(double ppq)
    {
        return std::ceil((ppq - 1e-6) / 4.0) * 4.0;
    }

    struct Pieces
    {
        Channels output{2};
        std::vector<DeckStatus> statuses;
    };

    // The run in pieces ending at `ends`, the status read at each piece's end.
    Pieces runPieces(FakeHost& host, const Channel& channel, const Transport& transport, const Channels& in,
                     const std::vector<ParamPoint>& automation, const std::vector<std::int64_t>& ends)
    {
        Pieces p;
        std::int64_t at = 0;
        for (const std::int64_t end : ends)
        {
            std::vector<ParamPoint> points;
            for (const ParamPoint& point : automation)
                if (point.sample >= at && point.sample < end)
                    points.push_back(point);
            const auto run = host.run({.transport = &transport, .blocks = BlockPlan::fixed(end - at, 512),
                                       .input = InputSource::buffer(in), .automation = points, .startSample = at});
            INFO(host.report());
            REQUIRE(run.ok());
            for (std::size_t c = 0; c < 2; ++c)
                p.output[c].insert(p.output[c].end(), run.output[c].begin(), run.output[c].end());
            p.statuses.push_back(channel.status());
            at = end;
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

TEST_CASE("deck.7", "[fakehost-deck]")
{
    useLogFolder("deck.7");
    const auto transport = Transport(kFs).tempo(kBpm).play();

    SECTION("with a bank of at least r T / 2 the start lands exactly")
    {
        // Unity, 0.3 s of lookahead reported: the Deck rests at d0 = 66 + 14,400 and has 14,400 banked, more than the
        // 12,000 a 0.5 s start needs.
        constexpr std::int64_t d0 = kLatency + 14400;
        constexpr std::int64_t stopOn = 94 * 512;
        constexpr std::int64_t stopOff = 235 * 512;
        constexpr std::int64_t landed = stopOff + kRamp;
        constexpr std::int64_t total = 400 * 512;
        FakeHost host;
        REQUIRE(host.load(scenario::requireBundle("deck")));
        const Channel channel(host);
        REQUIRE(host.prepare({.sampleRate = kFs, .maxBlock = 512}));
        channel.settings(R"({"exportRole":"EFFECT","lookaheadSec":0.3,"reportLookahead":true})");
        channel.command(TestCommand::SetMode, 1.0);
        REQUIRE(channel.waitForRing(host));
        const auto stopId = parameterId(host, "Tape stop");
        const Channels in = noise(static_cast<std::size_t>(total), 0.5, 707);
        const Pieces p = runPieces(host, channel, transport, in, {{stopOn, stopId, 1.0}, {stopOff, stopId, 0.0}},
                                   {150 * 512, 240 * 512, total});

        CHECK(p.statuses[0].block.engineState == kGesture); // stopped, held
        CHECK(p.statuses[1].block.engineState == kGesture); // starting
        const DeckStatus& last = p.statuses[2];
        CHECK(last.block.engineState == static_cast<int>(EngineState::Locked));
        CHECK(last.block.lag == 0.0);
        CHECK(last.block.returns == 0);
        CHECK(last.block.wallViolations == 0);
        CHECK(last.block.seeks == 0);

        CHECK(firstDelayMismatch(p.output, in, d0, 0, static_cast<std::size_t>(stopOn)) == -1);
        CHECK(firstDelayMismatch(p.output, in, d0, static_cast<std::size_t>(stopOn), static_cast<std::size_t>(landed)) != -1);
        // Stopped is silent.
        CHECK(maxAbs(p.output, static_cast<std::size_t>(stopOn + kRamp), static_cast<std::size_t>(stopOff)) == 0.0);
        // Landed: the input d0 late again, bit for bit.
        CHECK(firstDelayMismatch(p.output, in, d0, static_cast<std::size_t>(landed)) == -1);

        host.idle(std::chrono::milliseconds(150)); // the Deck's timer writes the log
        CHECK(logged(host, "state LOCKED -> GESTURE at w=" + std::to_string(stopOn)));
        CHECK(logged(host, "state GESTURE -> LOCKED at w=" + std::to_string(landed)));
        finish(host);
    }

    SECTION("with none it ends r T / 2 late, then returns on the next bar as heard")
    {
        constexpr std::int64_t stopOn = 94 * 512;
        constexpr std::int64_t stopOff = 188 * 512;
        constexpr std::int64_t landed = stopOff + kRamp;
        constexpr std::int64_t late = 12000; // r T / 2 at unity
        constexpr std::int64_t total = 400 * 512;
        // The audio heard at the landing is L_D + 12,000 behind the newest input; the return starts where the head reaches
        // the next bar line of it.
        const std::int64_t heard = landed - kLatency - late;
        const std::int64_t returnAt = sampleOfBeat(nextBar(static_cast<double>(heard) * kBpm / 60.0 / kFs)) + kLatency + late;
        INFO("landed at " << landed << ", return at " << returnAt);
        REQUIRE(returnAt > 260 * 512);
        REQUIRE(returnAt + kResyncOut < total);

        FakeHost host;
        REQUIRE(host.load(scenario::requireBundle("deck")));
        const Channel channel(host);
        REQUIRE(host.prepare({.sampleRate = kFs, .maxBlock = 512}));
        channel.settings(R"({"exportRole":"EFFECT"})");
        channel.command(TestCommand::SetMode, 1.0);
        REQUIRE(channel.waitForRing(host));
        const auto stopId = parameterId(host, "Tape stop");
        const Channels in = noise(static_cast<std::size_t>(total), 0.5, 708);
        const Pieces p = runPieces(host, channel, transport, in, {{stopOn, stopId, 1.0}, {stopOff, stopId, 0.0}},
                                   {260 * 512, total});

        const DeckStatus& waiting = p.statuses[0];
        CHECK(waiting.block.engineState == kReturning);
        CHECK(waiting.block.lag == static_cast<double>(late));
        const DeckStatus& last = p.statuses[1];
        CHECK(last.block.engineState == static_cast<int>(EngineState::Locked));
        CHECK(last.block.returns == 1);
        CHECK(last.block.lag == 0.0);
        CHECK(last.block.wallViolations == 0);

        CHECK(firstDelayMismatch(p.output, in, kLatency, 0, static_cast<std::size_t>(stopOn)) == -1);
        // Late: the input 12,066 late, until the return's crossfade (its first sample is still all old).
        CHECK(firstDelayMismatch(p.output, in, kLatency + late, static_cast<std::size_t>(landed)) == returnAt + 1);
        CHECK(firstDelayMismatch(p.output, in, kLatency, static_cast<std::size_t>(returnAt + kResyncOut)) == -1);

        host.idle(std::chrono::milliseconds(150));
        CHECK(logged(host, "state GESTURE -> RETURNING at w=" + std::to_string(landed)));
        CHECK(logged(host, "state RETURNING -> LOCKED at w=" + std::to_string(returnAt)));
        finish(host);
    }

    SECTION("Return's line is the host's bar, 3 beats in 3/4, or the next beat with returnQuant BEAT")
    {
        // As above, but the bar comes from the host's time signature (3/4: 3 beats), or Return waits for the next beat
        // (returnQuant BEAT). The audio heard at the landing is at beat 5.26: the next line is beat 6 in both, where 4/4's
        // bar would be beat 8.
        struct Variant
        {
            const char* name;
            int numerator;
            const char* settings;
            double grid;
        };
        for (const Variant& variant : {Variant{"3/4, BAR", 3, R"({"exportRole":"EFFECT"})", 3.0},
                                       Variant{"4/4, BEAT", 4, R"({"exportRole":"EFFECT","returnQuant":"BEAT"})", 1.0}})
        {
            INFO(variant.name);
            constexpr std::int64_t stopOn = 94 * 512;
            constexpr std::int64_t stopOff = 188 * 512;
            constexpr std::int64_t landed = stopOff + kRamp;
            constexpr std::int64_t late = 12000;
            constexpr std::int64_t total = 400 * 512;
            const std::int64_t heard = landed - kLatency - late;
            const double heardBeats = static_cast<double>(heard) * kBpm / 60.0 / kFs;
            const double line = std::ceil((heardBeats - 1e-6) / variant.grid) * variant.grid;
            REQUIRE(line == 6.0);
            REQUIRE(nextBar(heardBeats) == 8.0);
            const std::int64_t returnAt = sampleOfBeat(line) + kLatency + late;
            INFO("landed at " << landed << ", return at " << returnAt);
            REQUIRE(returnAt > 260 * 512);
            REQUIRE(returnAt + kResyncOut < total);

            const auto signedTransport = Transport(kFs).tempo(kBpm).timeSignature(variant.numerator, 4).play();
            FakeHost host;
            REQUIRE(host.load(scenario::requireBundle("deck")));
            const Channel channel(host);
            REQUIRE(host.prepare({.sampleRate = kFs, .maxBlock = 512}));
            channel.settings(variant.settings);
            channel.command(TestCommand::SetMode, 1.0);
            REQUIRE(channel.waitForRing(host));
            const auto stopId = parameterId(host, "Tape stop");
            const Channels in = noise(static_cast<std::size_t>(total), 0.5, 712);
            const Pieces p = runPieces(host, channel, signedTransport, in,
                                       {{stopOn, stopId, 1.0}, {stopOff, stopId, 0.0}}, {260 * 512, total});
            CHECK(p.statuses[0].block.engineState == kReturning);
            CHECK(p.statuses[1].block.engineState == static_cast<int>(EngineState::Locked));
            CHECK(p.statuses[1].block.returns == 1);
            CHECK(firstDelayMismatch(p.output, in, kLatency + late, static_cast<std::size_t>(landed)) == returnAt + 1);
            CHECK(firstDelayMismatch(p.output, in, kLatency, static_cast<std::size_t>(returnAt + kResyncOut)) == -1);
            host.idle(std::chrono::milliseconds(150));
            CHECK(logged(host, "state RETURNING -> LOCKED at w=" + std::to_string(returnAt)));
            finish(host);
        }
    }

    SECTION("the stop and start times and Return's quantisation are the window's settings")
    {
        // stopMs 250 and startMs 1000: the stop is silent from 12,000 samples after the press, and the 1 s start lands
        // late by T / 2 = 24,000. With returnQuant OFF, Return then acts at once: from the landing's next sample the
        // resync to rest runs (its first sample still all old).
        constexpr std::int64_t stopOn = 94 * 512;
        constexpr std::int64_t stopOff = 188 * 512;
        constexpr std::int64_t landed = stopOff + 48000;
        constexpr std::int64_t late = 24000;
        constexpr std::int64_t total = 300 * 512;
        FakeHost host;
        REQUIRE(host.load(scenario::requireBundle("deck")));
        const Channel channel(host);
        REQUIRE(host.prepare({.sampleRate = kFs, .maxBlock = 512}));
        channel.settings(R"({"exportRole":"EFFECT","stopMs":250,"startMs":1000,"returnQuant":"OFF"})");
        channel.command(TestCommand::SetMode, 1.0);
        REQUIRE(channel.waitForRing(host));
        const auto stopId = parameterId(host, "Tape stop");
        const Channels in = noise(static_cast<std::size_t>(total), 0.5, 711);
        const Pieces p = runPieces(host, channel, transport, in, {{stopOn, stopId, 1.0}, {stopOff, stopId, 0.0}},
                                   {total});
        CHECK(maxAbs(p.output, static_cast<std::size_t>(stopOn), static_cast<std::size_t>(stopOn + 12000)) > 0.0);
        CHECK(maxAbs(p.output, static_cast<std::size_t>(stopOn + 12000), static_cast<std::size_t>(stopOff)) == 0.0);
        // The last 24,000 samples of the start: the head is less than 24,000 + 66 late, so not yet the input that late.
        CHECK(firstDelayMismatch(p.output, in, kLatency + late, static_cast<std::size_t>(landed - 24000),
                                 static_cast<std::size_t>(landed)) != -1);
        CHECK(firstDelayMismatch(p.output, in, kLatency + late, static_cast<std::size_t>(landed)) == landed + 1);
        CHECK(firstDelayMismatch(p.output, in, kLatency, static_cast<std::size_t>(landed + kResyncOut)) == -1);
        const DeckStatus& last = p.statuses[0];
        CHECK(last.block.returns == 1);
        CHECK(last.block.engineState == static_cast<int>(EngineState::Locked));
        finish(host);
    }

    SECTION("at 140 -> 150 spending a bank, it lands where steady playback is")
    {
        // r = 15/14 with 0.5 s reported: BANK. A start needs r T / 2 = 12,857 samples ahead of steady playback; at the
        // release 17,125 are. The same run without the gesture is steady playback: from the landing on, the two are the
        // same, bit for bit.
        const double cents = 1200.0 * std::log2(150.0 / 140.0);
        constexpr std::int64_t stopOn = 94 * 512;
        constexpr std::int64_t stopOff = 235 * 512;
        constexpr std::int64_t landed = stopOff + kRamp;
        constexpr std::int64_t total = 330 * 512;
        const Channels in = noise(static_cast<std::size_t>(total), 0.5, 709);
        std::vector<Channels> outputs;
        for (const bool gesture : {true, false})
        {
            FakeHost host;
            REQUIRE(host.load(scenario::requireBundle("deck")));
            const Channel channel(host);
            REQUIRE(host.prepare({.sampleRate = kFs, .maxBlock = 512}));
            channel.settings(R"({"exportRole":"EFFECT","lookaheadSec":0.5,"reportLookahead":true})");
            channel.command(TestCommand::SetSpeedCents, cents);
            channel.command(TestCommand::SetMode, 1.0);
            REQUIRE(channel.waitForRing(host));
            const auto stopId = parameterId(host, "Tape stop");
            std::vector<ParamPoint> automation;
            if (gesture)
                automation = {{stopOn, stopId, 1.0}, {stopOff, stopId, 0.0}};
            const Pieces p = runPieces(host, channel, transport, in, automation, {total});
            const DeckStatus& last = p.statuses[0];
            CHECK(last.block.engineState == static_cast<int>(EngineState::Bank));
            CHECK(last.block.wallViolations == 0);
            CHECK(last.block.returns == 0);
            outputs.push_back(p.output);
            finish(host);
        }
        const auto slice = [&](const Channels& c, std::int64_t from, std::int64_t to) {
            Channels s(2);
            for (std::size_t ch = 0; ch < 2; ++ch)
                s[ch].assign(c[ch].begin() + from, c[ch].begin() + to);
            return s;
        };
        CHECK(firstDifference(slice(outputs[0], 0, stopOn), slice(outputs[1], 0, stopOn)) == -1);
        CHECK(firstDifference(slice(outputs[0], stopOn, landed), slice(outputs[1], stopOn, landed)) != -1);
        CHECK(firstDifference(slice(outputs[0], landed, total), slice(outputs[1], landed, total)) == -1);
    }

    SECTION("a 1-sample pulse is not lost")
    {
        // On for the last sample of a block, off from the next block's first: JUCE gives the block the pulse's value at
        // its start, the next block the release. The latched press stops the tape, which then starts at once (the level
        // is off), landing exactly with 0.3 s banked.
        constexpr std::int64_t d0 = kLatency + 14400;
        constexpr std::int64_t pulse = 94 * 512 - 1;
        constexpr std::int64_t pressedAt = 93 * 512;  // the block holding the pulse
        constexpr std::int64_t landed = pressedAt + 2 * kRamp;
        constexpr std::int64_t total = 250 * 512;
        FakeHost host;
        REQUIRE(host.load(scenario::requireBundle("deck")));
        const Channel channel(host);
        REQUIRE(host.prepare({.sampleRate = kFs, .maxBlock = 512}));
        channel.settings(R"({"exportRole":"EFFECT","lookaheadSec":0.3,"reportLookahead":true})");
        channel.command(TestCommand::SetMode, 1.0);
        REQUIRE(channel.waitForRing(host));
        const auto stopId = parameterId(host, "Tape stop");
        const Channels in = noise(static_cast<std::size_t>(total), 0.5, 710);
        const Pieces p = runPieces(host, channel, transport, in, {{pulse, stopId, 1.0}, {pulse + 1, stopId, 0.0}},
                                   {total});
        CHECK(firstDelayMismatch(p.output, in, d0, 0, static_cast<std::size_t>(pressedAt)) == -1);
        CHECK(firstDelayMismatch(p.output, in, d0, static_cast<std::size_t>(pressedAt), static_cast<std::size_t>(landed)) != -1);
        CHECK(firstDelayMismatch(p.output, in, d0, static_cast<std::size_t>(landed)) == -1);
        host.idle(std::chrono::milliseconds(150));
        CHECK(logged(host, "state LOCKED -> GESTURE at w=" + std::to_string(pressedAt)));
        CHECK(logged(host, "state GESTURE -> LOCKED at w=" + std::to_string(landed)));
        finish(host);
    }
}
