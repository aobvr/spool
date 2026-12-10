// The Deck engine, slice 1: slow tape (T1.07; DESIGN 6.6.1, 6.6.3, 6.6.5, 7.4 and 13.3 "Corridor").
//   - unity and THRU are the input delayed 66 samples bit for bit, across transport starts, stops, seeks, Returns,
//     TAPE switches and the ring's arrival;
//   - after 180 s at 14/15 the lag is 12.000 s within one sample, and the output is the sinc reader's output at
//     the exact positions;
//   - five block partitions give identical output, through RING FULL, HOLDING, a bank spent, the STARVED onset,
//     Return, a stop and a start, a host reset and TAPE switches, with no allocation in process();
//   - HOLDING after a return to speed 0, with the position made whole by the micro-glide within 16,384 samples,
//     and Return back to LOCKED;
//   - STARVED at rest, and a bank spent down to the near wall along the 50 ms sag, never nearer than L_D;
//   - RING FULL resyncs once per fill;
//   - in-place and mono buffers, and 44.1 and 96 kHz;
//   - THRU <-> TAPE crossfade over 10 ms.

#include "deck_harness.h"

#include "spool_core/CorridorEngine.h"
#include "spool_core/Fix.h"
#include "spool_core/SincReader.h"
#include "spool_core/SincTable.h"
#include "spool_core/Units.h"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

using namespace spool;
using namespace spool::test::deck;

namespace
{
    const double kSlow = units::centsFromRatio(14.0 / 15.0); // 150 -> 140 BPM, -119.44 c
    const double kFast = units::centsFromRatio(15.0 / 14.0); // 140 -> 150 BPM, +119.44 c

    std::size_t seconds(double s)
    {
        return static_cast<std::size_t>(std::llround(s * kFs));
    }

    // The trace entry whose block ended just before `end`.
    const Trace& traceAt(const Result& r, std::size_t end)
    {
        for (const Trace& t : r.trace)
            if (t.end == end)
                return t;
        throw std::logic_error("no trace entry ends at " + std::to_string(end));
    }
}

TEST_CASE("Corridor: state names", "[corridor]")
{
    std::set<std::string> names;
    for (const CorridorState s : {CorridorState::Idle, CorridorState::Stopped, CorridorState::Locked,
                                  CorridorState::Behind, CorridorState::Holding, CorridorState::Bank,
                                  CorridorState::Starved, CorridorState::RingFull})
        names.insert(toString(s));
    CHECK(names == std::set<std::string>{"IDLE", "STOPPED", "LOCKED", "BEHIND", "HOLDING", "BANK", "STARVED",
                                         "RING FULL"});
}

TEST_CASE("Corridor: empty calls return at once", "[corridor]")
{
    CorridorEngine engine;
    engine.prepare(kFs, 512);
    float buffer[4] = {1.0f, 2.0f, 3.0f, 4.0f};
    DeckTransport t;
    t.playing = true;
    DeckControls c;
    c.tape = true;
    engine.process(buffer, buffer, buffer, buffer, 0, t, c);
    engine.process(buffer, buffer, buffer, buffer, -3, t, c);
    CHECK(engine.written() == 0);
    CHECK(engine.status().starts == 0);
    CHECK(buffer[0] == 1.0f);
}

TEST_CASE("Corridor: THRU and TAPE at unity are the input delayed 66 samples bit for bit", "[corridor]")
{
    // 13.4 #1 at core level: every block pattern, across transport starts and stops, a seek, Returns, TAPE
    // switches, and the ring arriving while TAPE is engaged and playing.
    Session s;
    s.frames = seconds(5.0);
    s.playing0 = false;
    s.transport = {{24000, true}, {96000, false}, {120000, true}, {200000, false}, {216000, true}};
    s.seeks = {{144000, 40.0}};
    s.returns = {60000, 110000};
    const Stereo in = noise(s.frames, 1);
    const Stereo thru = delayed(in, CorridorEngine::kLatency);

    SECTION("THRU")
    {
        s.tape0 = false;
        for (std::size_t i = 0; const auto& blocks : fivePartitions(s))
        {
            INFO(partitionName(i++));
            const Result r = run(s, in, blocks);
            CHECK(firstDifference(r.out, thru) == kNone);
            CHECK(r.last().state == CorridorState::Idle);
            CHECK(r.allocations == 0);
        }
    }

    SECTION("TAPE at unity")
    {
        s.tape0 = true;
        s.ringSeconds = 10.0;
        s.ringAt = 30000;
        s.tape = {{160000, false}, {170000, true}};
        s.probes = {20000, 50000, 100000, 165000, 180000};
        for (std::size_t i = 0; const auto& blocks : fivePartitions(s))
        {
            INFO(partitionName(i++));
            const Result r = run(s, in, blocks);
            CHECK(firstDifference(r.out, thru) == kNone);
            CHECK(r.at(20000).state == CorridorState::Idle); // TAPE asked for, no ring yet ("PREPARING")
            CHECK(r.at(20000).tapeRequested);
            CHECK_FALSE(r.at(20000).ringReady);
            CHECK(r.at(50000).state == CorridorState::Locked);
            CHECK(r.at(100000).state == CorridorState::Stopped);
            CHECK(r.at(165000).state == CorridorState::Idle);
            CHECK(r.at(180000).state == CorridorState::Locked);
            CHECK(r.last().starts == 3);
            CHECK(r.last().stops == 2);
            CHECK(r.last().seeks == 1);
            CHECK(r.last().returns == 2);
            CHECK(r.last().wallViolations == 0);
            CHECK(r.allocations == 0);
        }
    }
}

TEST_CASE("Corridor: the lag after 180 s at 14/15 is 12.000 s within one sample", "[corridor]")
{
    // 13.3 "Corridor" and 4.1: 150 -> 140 BPM for a 3:00 song leaves the sound 12.0 s behind. The speed is set
    // before the start, so the ratio pipeline starts settled at 14/15 and the head runs at exactly that rate
    // from the first sample. The output is checked against the sinc reader at the exact 64.64 positions
    // p_n = -66 + n * fromDouble(r), the head's own arithmetic.
    Session s;
    s.maxBlock = 512;
    s.frames = seconds(180.0);
    s.speed0 = kSlow;
    const Stereo in = noise(s.frames, 2);
    const auto blocks = spool::testaudio::flLikeBlocks(s.frames, kFs, [](std::size_t) { return 140.0; }, 96, 512);

    CorridorEngine engine;
    const Result r = run(engine, s, in, blocks);

    const double lag = toDouble(engine.lagExact());
    INFO("lag " << std::format("{:.9f}", lag) << " samples");
    CHECK(std::abs(lag - 576000.0) < 1.0);
    CHECK(std::abs(lag / kFs - 12.0) < 1.0 / kFs);
    CHECK(r.last().state == CorridorState::Behind);
    CHECK(std::abs(r.last().lag - 576000.0) < 1.0);
    CHECK(r.last().wallViolations == 0);
    CHECK(r.allocations == 0);

    const double rate = units::ratioFromCents(kSlow);
    const SincReader reader(SincTable::live());
    const StereoSpan span{in.left.data(), in.right.data(), static_cast<std::int64_t>(s.frames)};
    const Fix step = fromDouble(rate);
    Fix p = fromInt(-CorridorEngine::kLatency);
    std::size_t checked = 0;
    std::size_t wrong = 0;
    std::size_t firstWrong = kNone;
    for (std::size_t n = 0; n < s.frames; ++n)
    {
        const bool window = n < 8192 || (n >= s.frames / 2 && n < s.frames / 2 + 8192) || n >= s.frames - 8192;
        if (window)
        {
            const StereoFrame f = reader.read(span, p, rate);
            ++checked;
            if (!sameBits(f.left, r.out.left[n]) || !sameBits(f.right, r.out.right[n]))
            {
                if (firstWrong == kNone)
                    firstWrong = n;
                ++wrong;
            }
        }
        p = add(p, step);
    }
    INFO("first difference at output " << firstWrong);
    CHECK(checked == 3 * 8192);
    CHECK(wrong == 0);
}

TEST_CASE("Corridor: five block partitions give identical output including the STARVED onset", "[corridor]")
{
    // 13.3 "Corridor" and 13.4 #2. A 1.5 s ring so RING FULL comes early; then HOLDING, a speed-up that spends
    // the bank and sags into STARVED, a slow-down, Return, a stop and a start, a host reset, and TAPE off and on.
    Session s;
    s.frames = seconds(12.0);
    s.corridorFrames = seconds(1.5);
    s.speed0 = -1200.0;
    s.speeds = {{168000, 0.0}, {216000, 300.0}, {312000, -200.0}, {480000, 0.0}};
    s.returns = {360000};
    s.transport = {{384000, false}, {408000, true}};
    s.resets = {432000};
    s.tape = {{528000, false}, {552000, true}};
    s.probes = {163200, 211200, 240000, 307200, 336000, 393600, 456000, 523200, 540000, 571200};
    const Stereo in = noise(s.frames, 3);

    std::vector<Result> results;
    for (const auto& blocks : fivePartitions(s))
        results.push_back(run(s, in, blocks));

    const Result& first = results.front();
    CHECK(first.at(163200).state == CorridorState::Behind);
    CHECK(first.at(163200).ringFulls == 1);
    CHECK(first.at(211200).state == CorridorState::Holding);
    CHECK(first.at(240000).state == CorridorState::Bank);
    CHECK(first.at(307200).state == CorridorState::Starved);
    CHECK(first.at(336000).state == CorridorState::Behind);
    CHECK(first.at(393600).state == CorridorState::Stopped);
    CHECK(first.at(456000).state == CorridorState::Behind);
    CHECK(first.at(456000).seeks == 1);
    CHECK(first.at(523200).state == CorridorState::Holding);
    CHECK(first.at(540000).state == CorridorState::Idle);
    CHECK(first.at(571200).state == CorridorState::Locked);
    CHECK(first.last().sags == 1);
    CHECK(first.last().sagStartedAt > 280000);
    CHECK(first.last().sagStartedAt < 307200);
    CHECK(first.at(307200).stateSince == first.last().sagStartedAt + first.last().sagLength);
    CHECK(first.last().wallViolations == 0);

    for (std::size_t i = 0; i < results.size(); ++i)
    {
        INFO(partitionName(i));
        const Result& r = results[i];
        CHECK(r.allocations == 0);
        CHECK(firstDifference(r.out, first.out) == kNone);
        for (const std::size_t at : s.probes)
        {
            INFO("probe " << at);
            const CorridorStatus& a = r.at(at);
            const CorridorStatus& b = first.at(at);
            CHECK(a.state == b.state);
            CHECK(a.stateSince == b.stateSince);
            CHECK(a.lag == b.lag);
            CHECK(a.bank == b.bank);
            CHECK(a.playedRate == b.playedRate);
            CHECK(a.requestedRate == b.requestedRate);
            CHECK(a.sagStartedAt == b.sagStartedAt);
            CHECK(a.ringFulls == b.ringFulls);
        }
        CHECK(r.finalPosition == first.finalPosition);
    }
}

TEST_CASE("Corridor: HOLDING after a return to speed 0 and Return back to LOCKED", "[corridor]")
{
    // 6.6.3 HOLDING [rev-dsp F15]: back at exactly ratio 1 with the lag of a slow-down left over. The fraction of
    // the position is glided away at 1 + 2^-14, so the head copies samples: the output is the input delayed by a
    // whole number of samples. Return (MS1: an immediate resync) goes back to LOCKED behind the crossfade.
    Session s;
    s.frames = seconds(6.0);
    s.speed0 = kSlow;
    s.speeds = {{seconds(2.0), 0.0}};
    s.returns = {seconds(4.0)};
    s.probes = {seconds(3.0), seconds(4.1), seconds(5.9)};
    const Stereo in = noise(s.frames, 4);
    const Result r = run(s, in, spool::testaudio::fixedBlocks(s.frames, 512));

    // By 3.0 s the glide has snapped to exactly 0 c (about 0.4 s for a 119 c step at 80 ms) and the micro-glide
    // has made the position whole (at most 16,384 samples, 0.34 s).
    const CorridorStatus& holding = r.at(seconds(3.0));
    CHECK(holding.state == CorridorState::Holding);
    CHECK(holding.playedRate == 1.0);
    CHECK(holding.lag > 6500.0);
    CHECK(holding.lag < 6800.0);
    CHECK(holding.lag == std::floor(holding.lag));
    const auto whole = static_cast<std::size_t>(holding.lag);
    CHECK(firstDifference(r.out, delayed(in, CorridorEngine::kLatency + whole), seconds(3.0), seconds(4.0)) == kNone);

    CHECK(r.at(seconds(4.1)).state == CorridorState::Locked);
    CHECK(r.at(seconds(4.1)).lag == 0.0);
    CHECK(r.last().returns == 1);
    CorridorEngine probe;
    probe.prepare(kFs, 512);
    const std::size_t afterFade = seconds(4.0) + static_cast<std::size_t>(probe.resyncOutLength());
    CHECK(firstDifference(r.out, delayed(in, CorridorEngine::kLatency), afterFade) == kNone);
    CHECK(r.last().wallViolations == 0);
}

TEST_CASE("Corridor: HOLDING makes the position whole within 16384 samples of settling at 1", "[corridor]")
{
    // The micro-glide of 6.4.4, used by the Deck as [rev-dsp F15] proposes: +2^-14 per sample (+0.1 c) while the
    // ratio is exactly 1 and the position has a fraction, the last step landing exactly on the whole sample.
    Session s;
    s.frames = seconds(1.6);
    s.speed0 = kSlow;
    s.speeds = {{seconds(0.5), 0.0}};
    const Stereo in = noise(s.frames, 9);
    const Result r = runPerSample(s, in);

    // Entry `end == n + 1` holds sample n's rates; entry `end == n` holds the lag before sample n.
    std::size_t settled = kNone; // the first sample from which the requested rate is exactly 1
    for (const Trace& t : r.trace)
        if (t.requestedRate == 1.0 && settled == kNone)
            settled = t.end - 1;
        else if (t.requestedRate != 1.0)
            settled = kNone;
    REQUIRE(settled != kNone);
    std::size_t whole = kNone; // the first sample whose position is whole, from `settled` on
    for (const Trace& t : r.trace)
        if (t.end >= settled && whole == kNone && t.lag == std::floor(t.lag))
            whole = t.end;
    REQUIRE(whole != kNone);
    INFO("settled at " << settled << ", whole at " << whole);
    CHECK(whole > settled);
    CHECK(whole - settled <= 16384);

    std::size_t wrongStep = 0;
    for (std::size_t n = settled; n + 1 < whole; ++n)
        if (traceAt(r, n + 1).playedRate != 1.0 + 0x1p-14)
            ++wrongStep;
    CHECK(wrongStep == 0);
    const double last = traceAt(r, whole).playedRate; // the landing step
    CHECK(last > 1.0);
    CHECK(last <= 1.0 + 0x1p-14);
    CHECK(traceAt(r, whole + 1).playedRate == 1.0);
    CHECK(r.last().state == CorridorState::Holding);
    const auto lag = static_cast<std::size_t>(r.last().lag);
    CHECK(firstDifference(r.out, delayed(in, CorridorEngine::kLatency + lag), whole) == kNone);
}

TEST_CASE("Corridor: STARVED at rest plays the input at 1.00x bit for bit", "[corridor]")
{
    // A speed-up with nothing banked (LA = 0): "1.00x (STARVED)", the output never earlier than the latency.
    Session s;
    s.frames = seconds(2.0);
    s.probes = {seconds(1.0)};
    const Stereo in = noise(s.frames, 5);
    const Stereo thru = delayed(in, CorridorEngine::kLatency);

    SECTION("from the start")
    {
        s.speed0 = kFast;
        const Result r = run(s, in, spool::testaudio::fixedBlocks(s.frames, 512));
        const CorridorStatus& st = r.at(seconds(1.0));
        CHECK(st.state == CorridorState::Starved);
        CHECK(st.lag == 0.0);
        CHECK(st.bank == 0.0);
        CHECK(st.playedRate == 1.0);
        CHECK(std::abs(st.requestedRate - 15.0 / 14.0) < 1e-12);
        CHECK(st.sagStartedAt == -1);
        CHECK(firstDifference(r.out, thru) == kNone);
    }

    SECTION("after a move from unity")
    {
        s.speeds = {{seconds(0.5), kFast}};
        const Result r = run(s, in, spool::testaudio::fixedBlocks(s.frames, 512));
        CHECK(r.at(seconds(1.0)).state == CorridorState::Starved);
        CHECK(firstDifference(r.out, thru) == kNone);
    }
}

TEST_CASE("Corridor: a speed-up spends the bank then sags to 1.00x at the near wall", "[corridor]")
{
    // 6.6.3: the bank is d - L_D. A speed-up spends it at the requested rate until exactly (r - 1) T / 2 is left,
    // then decelerates linearly to 1.00x over T = 50 ms and lands on the near wall at a whole position: STARVED,
    // copying samples. The rate glides continuously, and the head is never nearer than L_D [rev-dsp F10].
    Session s;
    s.frames = seconds(3.0);
    s.speed0 = kSlow;                         // 1 s at 14/15 banks 3,200 samples
    s.speeds = {{seconds(1.0), kFast}};       // then 15/14
    const Stereo in = noise(s.frames, 6);
    const Result r = runPerSample(s, in);

    const CorridorStatus& last = r.last();
    REQUIRE(last.sags == 1);
    CHECK(last.wallViolations == 0);
    const auto start = static_cast<std::size_t>(last.sagStartedAt);
    const auto length = static_cast<std::size_t>(last.sagLength);
    CHECK(length == 2400);
    REQUIRE(start > seconds(1.5));
    REQUIRE(start + length + 2 < s.frames);

    // Never nearer than the latency, and never faster than asked (beyond the +2^-14 of a micro-glide).
    std::size_t nearer = 0;
    std::size_t faster = 0;
    for (const Trace& t : r.trace)
    {
        if (t.bank < 0.0)
            ++nearer;
        if (t.playedRate > std::max(t.requestedRate, 1.0 + 0x1p-14) + 1e-15)
            ++faster;
    }
    CHECK(nearer == 0);
    CHECK(faster == 0);

    // The sag starts at the first sample whose bank has fallen to (r - 1) T / 2. Entry `end == n` holds the bank of
    // sample n; entry `end == n + 1` holds the rate requested at sample n.
    const double halfT = static_cast<double>(length) / 2.0;
    CHECK(traceAt(r, start).bank <= (traceAt(r, start + 1).requestedRate - 1.0) * halfT);
    CHECK(traceAt(r, start - 1).bank > (traceAt(r, start).requestedRate - 1.0) * halfT);

    // It lands exactly T samples later, on the wall, and stays there (entry `end == n + 1` holds sample n's state).
    CHECK(traceAt(r, start + length - 1).bank > 0.0);
    CHECK(traceAt(r, start + length).bank == 0.0);
    CHECK(traceAt(r, start + length).state == CorridorState::Bank);
    CHECK(traceAt(r, start + length + 1).state == CorridorState::Starved);
    CHECK(traceAt(r, start + length + 1).playedRate == 1.0);

    // Linear deceleration: the rate falls every sample of the sag and stays above 1 until it lands, and it does
    // not jump where the sag begins.
    std::size_t notFalling = 0;
    for (std::size_t n = start + 1; n < start + length; ++n)
        if (!(traceAt(r, n + 1).playedRate < traceAt(r, n).playedRate) || !(traceAt(r, n + 1).playedRate > 1.0))
            ++notFalling;
    CHECK(notFalling == 0);
    const double before = traceAt(r, start).playedRate;    // sample start - 1
    const double first = traceAt(r, start + 1).playedRate; // sample start
    CHECK(std::abs(first - before) <= (before - 1.0) * 3.0 / static_cast<double>(length));

    // From the landing on, the output is the input delayed by L_D, bit for bit.
    CHECK(last.state == CorridorState::Starved);
    CHECK(last.lag == 0.0);
    CHECK(firstDifference(r.out, delayed(in, CorridorEngine::kLatency), start + length) == kNone);
}

TEST_CASE("Corridor: RING FULL resyncs to rest once per fill", "[corridor]")
{
    // 6.6.3: d reached C. At half speed d grows half a sample per sample, so a 24,000-sample corridor fills
    // 47,868 samples after each rest (d0 = 66), and 5 s hold five fills.
    Session s;
    s.frames = seconds(5.0);
    s.corridorFrames = 24000;
    s.speed0 = -1200.0;
    s.trace = true;
    const Stereo in = noise(s.frames, 7);
    const Result r = run(s, in, spool::testaudio::fixedBlocks(s.frames, 64));

    CHECK(r.last().ringFulls == 5);
    CHECK(r.last().wallViolations == 0);
    std::size_t ringFull = 0;
    std::size_t beyond = 0;
    std::size_t firstFull = kNone;
    for (const Trace& t : r.trace)
    {
        if (t.state == CorridorState::RingFull)
        {
            ++ringFull;
            if (firstFull == kNone)
                firstFull = t.end;
        }
        if (t.lag + CorridorEngine::kLatency > 24000.0 + 1.0)
            ++beyond;
    }
    CHECK(ringFull > 5 * 8);
    CHECK(beyond == 0);
    CHECK(firstFull > 47868);
    CHECK(firstFull <= 47868 + 64);
}

TEST_CASE("Corridor: in-place and mono buffers", "[corridor]")
{
    // JUCE hands the processor one buffer for input and output, and a mono bus has one channel: the engine reads
    // each input sample before it writes that output sample, so both work.
    constexpr std::size_t kFrames = 48000;
    const Stereo in = noise(kFrames, 10);
    DeckTransport t;
    t.playing = true;
    DeckControls c;
    c.tape = true;
    c.speedCents = kSlow;

    auto runWith = [&](bool mono) {
        CorridorEngine engine;
        engine.prepare(kFs, 512);
        engine.ringMailbox().offer(std::make_unique<SourceRing>(CorridorEngine::ringFramesFor(10.0, kFs)));
        Stereo buffer = in;
        if (mono)
            buffer.right = buffer.left;
        for (std::size_t at = 0; at < kFrames; at += 500)
        {
            float* l = buffer.left.data() + at;
            float* r = mono ? l : buffer.right.data() + at;
            engine.process(l, r, l, r, 500, t, c);
        }
        return buffer;
    };

    Session s;
    s.frames = kFrames;
    s.speed0 = kSlow;
    s.ringSeconds = 10.0;
    const Result separate = run(s, in, spool::testaudio::fixedBlocks(kFrames, 500));
    const Stereo inPlace = runWith(false);
    CHECK(firstDifference(inPlace, separate.out) == kNone);

    Stereo monoIn = in;
    monoIn.right = monoIn.left;
    const Result monoSeparate = run(s, monoIn, spool::testaudio::fixedBlocks(kFrames, 500));
    const Stereo mono = runWith(true);
    std::size_t wrong = 0;
    for (std::size_t n = 0; n < kFrames; ++n)
        if (!sameBits(mono.left[n], monoSeparate.out.left[n]))
            ++wrong;
    CHECK(wrong == 0);
}

TEST_CASE("Corridor: other sample rates", "[corridor]")
{
    // The walls, lengths and lag are in samples at the host's rate: unity stays bit-exact across a start and a
    // stop, and 10 s at 14/15 leave a lag of fs * 10 / 15 samples, at 44.1 and 96 kHz as at 48.
    for (const double fs : {44100.0, 96000.0})
    {
        INFO(fs << " Hz");
        const auto frames = static_cast<std::size_t>(10.0 * fs);
        Session s;
        s.fs = fs;
        s.frames = frames;
        s.playing0 = false;
        s.transport = {{frames / 10, true}, {frames / 2, false}, {frames / 2 + frames / 10, true}};
        const Stereo in = noise(frames, 11);
        const auto blocks = spool::testaudio::flLikeBlocks(frames, fs, [](std::size_t) { return 140.0; }, 96, 512);
        const Result unity = run(s, in, blocks);
        CHECK(firstDifference(unity.out, delayed(in, CorridorEngine::kLatency)) == kNone);
        CHECK(unity.allocations == 0);

        Session slow;
        slow.fs = fs;
        slow.frames = frames;
        slow.speed0 = kSlow;
        const Result behind = run(slow, in, blocks);
        CHECK(std::abs(behind.last().lag - static_cast<double>(frames) / 15.0) < 1.0);
        CHECK(behind.last().wallViolations == 0);
    }
}

TEST_CASE("Corridor: THRU to TAPE and back crossfade over 10 ms", "[corridor]")
{
    // 6.6.5 and 7.4: "at once, behind a 10 ms crossfade", linear. Back in THRU the head returns to rest.
    Session s;
    s.frames = seconds(3.0);
    s.speed0 = -1200.0;
    s.tape0 = false;
    s.tape = {{seconds(1.0), true}, {seconds(2.0), false}};
    s.probes = {seconds(1.5), seconds(2.5)};
    const Stereo in = noise(s.frames, 8);
    const Stereo thru = delayed(in, CorridorEngine::kLatency);
    const Result r = run(s, in, spool::testaudio::fixedBlocks(s.frames, 512));

    CorridorEngine probe;
    probe.prepare(kFs, 512);
    const auto fade = static_cast<std::size_t>(probe.modeFadeLength());
    CHECK(fade == 480);

    // THRU until the switch, and its first sample is still THRU; TAPE after the fade.
    CHECK(firstDifference(r.out, thru, 0, seconds(1.0) + 1) == kNone);
    CHECK(firstDifference(r.out, thru, seconds(1.0) + fade, seconds(1.0) + fade + 1000) != kNone);
    CHECK(r.at(seconds(1.5)).state == CorridorState::Behind);
    // Back to THRU: the output is THRU once the fade is over, and the head waits at rest.
    CHECK(firstDifference(r.out, thru, seconds(2.0) + fade) == kNone);
    CHECK(r.at(seconds(2.5)).state == CorridorState::Idle);
    CHECK(r.at(seconds(2.5)).lag == 0.0);
}
