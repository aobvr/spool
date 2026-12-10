// The fake host's Transport: tempo map, position, jumps, loops and the ProcessContext it reports.

#include "fakehost/Transport.h"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstdint>

using namespace spool::fakehost;
using Steinberg::Vst::ProcessContext;

namespace
{
    // The DSP review's host tempo (DESIGN 7.3): 140 BPM, a ramp to 150 from 0.5 s to 1.5 s at 48 kHz.
    double reviewTempo(std::int64_t n)
    {
        if (n <= 24000)
            return 140.0;
        if (n >= 72000)
            return 150.0;
        return 140.0 + 10.0 * static_cast<double>(n - 24000) / 48000.0;
    }
}

TEST_CASE("selftest.transport.constant tempo", "[fakehost-self]")
{
    const auto t = Transport(48000.0).tempo(120.0).play();
    CHECK(t.ppqAt(0) == 0.0);
    CHECK(t.ppqAt(48000) == 2.0);  // two beats a second
    CHECK(t.tempoAt(123456) == 120.0);
    CHECK(t.playingAt(0));
    const auto jumps = t.jumps(0, 100000);
    REQUIRE(jumps.size() == 1);
    CHECK(jumps[0].sample == 0);
    CHECK(jumps[0].kind == Jump::Start);
}

TEST_CASE("selftest.transport.review ramp position is the sum of the tempo", "[fakehost-self]")
{
    const auto t = Transport(48000.0).tempo(140.0).tempoRamp(24000, 72000, 150.0).play();
    double sum = 0.0;  // the review's model: the position advances tempo(n) / 60 / fs at sample n
    for (std::int64_t n = 0; n <= 124800; ++n)
    {
        if (n % 9600 == 0 || n == 24001 || n == 71999)
        {
            INFO("sample " << n);
            CHECK(std::abs(t.ppqAt(n) - sum) < 1e-9);
            CHECK(t.tempoAt(n) == reviewTempo(n));
        }
        sum += reviewTempo(n) / 60.0 / 48000.0;
    }
}

TEST_CASE("selftest.transport.stop seek and start", "[fakehost-self]")
{
    const auto t = Transport(48000.0).tempo(120.0).play(0).stop(48000).seek(96000, 8.0).play(144000);
    CHECK(t.ppqAt(48000) == 2.0);
    CHECK_FALSE(t.playingAt(48000));
    CHECK(t.ppqAt(90000) == 2.0);   // stopped: the position holds
    CHECK(t.ppqAt(96000) == 8.0);   // the seek
    CHECK(t.ppqAt(140000) == 8.0);
    CHECK(t.playingAt(144000));
    CHECK(t.ppqAt(144000 + 24000) == 9.0);
    const auto jumps = t.jumps(0, 200000);
    REQUIRE(jumps.size() == 4);
    CHECK(jumps[1].kind == Jump::Stop);
    CHECK(jumps[1].sample == 48000);
    CHECK(jumps[2].kind == Jump::Seek);
    CHECK(jumps[3].kind == Jump::Start);
    CHECK(jumps[3].sample == 144000);
}

TEST_CASE("selftest.transport.loop wraps and reports its range after the first wrap", "[fakehost-self]")
{
    // 4 beats at 120 BPM: two seconds, 96000 samples.
    const auto t = Transport(48000.0).tempo(120.0).loop(0.0, 4.0, LoopReport::AfterFirstWrap).play();
    CHECK(t.ppqAt(95999) < 4.0);
    CHECK(t.ppqAt(96000) == 0.0);
    CHECK(t.ppqAt(96000 + 24000) == 1.0);
    const auto jumps = t.jumps(1, 200000);
    REQUIRE(jumps.size() == 2);
    CHECK(jumps[0].kind == Jump::Wrap);
    CHECK(jumps[0].sample == 96000);
    CHECK(jumps[1].sample == 192000);

    const ProcessContext before = t.context(1000, 1000);
    CHECK((before.state & ProcessContext::kCycleValid) == 0);
    const ProcessContext after = t.context(96000, 96000);
    CHECK((after.state & ProcessContext::kCycleValid) != 0);
    CHECK((after.state & ProcessContext::kCycleActive) != 0);
    CHECK(after.cycleStartMusic == 0.0);
    CHECK(after.cycleEndMusic == 4.0);

    const auto never = Transport(48000.0).tempo(120.0).loop(0.0, 4.0, LoopReport::Never).play();
    CHECK(never.ppqAt(96000) == 0.0);
    CHECK((never.context(100000, 0).state & ProcessContext::kCycleValid) == 0);
}

TEST_CASE("selftest.transport.a loop is entered from below only", "[fakehost-self]")
{
    // Playing from beat 6 past a loop of 0..4 does not wrap; playing from 2 does.
    const auto past = Transport(48000.0).tempo(120.0).startAt(6.0).loop(0.0, 4.0).play();
    CHECK(past.ppqAt(96000) == 10.0);
    CHECK(past.jumps(1, 200000).empty());
    const auto inside = Transport(48000.0).tempo(120.0).startAt(2.0).loop(0.0, 4.0).play();
    CHECK(inside.ppqAt(48000) == 0.0);
}

TEST_CASE("selftest.transport.context fields and flags", "[fakehost-self]")
{
    const auto t = Transport(48000.0).tempo(90.0).timeSignature(3, 4).play();
    const ProcessContext c = t.context(48000 * 4, 777);  // 6 beats in: bar 3 of 3/4 starts at beat 6
    CHECK(c.sampleRate == 48000.0);
    CHECK(c.tempo == 90.0);
    CHECK(c.projectTimeMusic == 6.0);
    CHECK(c.barPositionMusic == 6.0);
    CHECK(c.timeSigNumerator == 3);
    CHECK(c.timeSigDenominator == 4);
    CHECK(c.continousTimeSamples == 777);
    CHECK(c.projectTimeSamples == 48000 * 4);
    const std::uint32_t expected = ProcessContext::kPlaying | ProcessContext::kTempoValid | ProcessContext::kTimeSigValid
                                   | ProcessContext::kProjectTimeMusicValid | ProcessContext::kBarPositionValid
                                   | ProcessContext::kSystemTimeValid | ProcessContext::kContTimeValid;
    CHECK(c.state == expected);

    const auto bare = Transport(48000.0).tempo(90.0).clearFlags(ProcessContext::kTempoValid).continuousTimeZero().play();
    const ProcessContext b = bare.context(1000, 777);
    CHECK((b.state & ProcessContext::kTempoValid) == 0);
    CHECK((b.state & ProcessContext::kContTimeValid) == 0);
    CHECK(b.continousTimeSamples == 0);

    const auto stopped = Transport(48000.0).tempo(90.0);
    CHECK((stopped.context(1000, 0).state & ProcessContext::kPlaying) == 0);
}

TEST_CASE("selftest.transport.quantised PPQ", "[fakehost-self]")
{
    // 60 BPM: one 96-PPQ tick is 500 samples (10.4 ms at 48 kHz is the same tick at 60 BPM, DESIGN 6.6.5).
    const auto t = Transport(48000.0).tempo(60.0).quantisePpq(96).play();
    CHECK(t.reportedPpqAt(499) == 0.0);
    CHECK(t.reportedPpqAt(500) == 1.0 / 96.0);
    CHECK(t.reportedPpqAt(999) == 1.0 / 96.0);
    CHECK(t.ppqAt(999) == 999.0 / 48000.0);
    // A seek to a third of a beat is on its tick despite rounding.
    const auto s = Transport(48000.0).tempo(60.0).quantisePpq(96).seek(10, 1.0 / 3.0).play();
    CHECK(s.reportedPpqAt(10) == 32.0 / 96.0);
}

TEST_CASE("selftest.transport.tempo steps and bad scripts", "[fakehost-self]")
{
    const auto t = Transport(48000.0).tempo(100.0).tempoStep(48000, 200.0).play();
    CHECK(t.tempoAt(47999) == 100.0);
    CHECK(t.tempoAt(48000) == 200.0);
    CHECK(std::abs(t.ppqAt(96000) - (100.0 / 60.0 + 200.0 / 60.0)) < 1e-12);

    CHECK_THROWS(Transport(48000.0).tempo(0.0));
    CHECK_THROWS(Transport(48000.0).tempoRamp(100, 50, 120.0));
    CHECK_THROWS(Transport(48000.0).loop(4.0, 4.0));
    CHECK_THROWS(Transport(48000.0).tempoRamp(0, 1000, 130.0).tempoStep(500, 90.0).tempoAt(0));
}
