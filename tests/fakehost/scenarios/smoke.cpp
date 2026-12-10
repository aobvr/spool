// The fake host's smoke scenarios (PLAN T1.03), on the Deck: they show the four builders at work on a
// real bundle and are the template for the Deck and Host scenarios of DESIGN 13.4.

#include "Scenario.h"

#include <catch2/catch_test_macros.hpp>

#include <cmath>

using namespace spool::fakehost;

namespace
{
    double rms(const std::vector<float>& samples)
    {
        double sum = 0.0;
        for (float s : samples)
            sum += static_cast<double>(s) * s;
        return samples.empty() ? 0.0 : std::sqrt(sum / static_cast<double>(samples.size()));
    }
}

// The Deck loads, processes 10 s of a sine in FL-like blocks, takes and restores its state, and
// unloads, with no error. The same runs under FLFakeHost.exe.
TEST_CASE("smoke", "[fakehost-deck]")
{
    FakeHost host;
    REQUIRE(host.load(scenario::requireBundle("deck")));
    const Setup setup{.sampleRate = 48000.0, .maxBlock = 512};
    REQUIRE(host.prepare(setup));

    // 140 BPM in FL's blocks: an edge at each 96-PPQ tick and at each 512-sample buffer.
    const auto transport = Transport(setup.sampleRate).tempo(140.0).play();
    const auto run = host.run({.transport = &transport,
                               .blocks = BlockPlan::flLike(transport, 480000),
                               .input = InputSource::sine(440.0, 0.5)});
    INFO(host.report());
    CHECK(run.samples == 480000);
    REQUIRE(run.output.size() == 2);
    CHECK(rms(run.output[0]) > 0.3);  // a 0.5 sine is 0.354 rms: the Deck passes the audio

    const auto state = host.getState();
    REQUIRE(state);
    CHECK(host.setState(*state));
    CHECK(host.getState() == state);

    CHECK(host.release());
    host.unload();
    scenario::saveOutput(run, setup.sampleRate, scenario::outputDir("smoke") / "output.wav");
    scenario::saveReport(host, scenario::outputDir("smoke") / "report.txt");
    CHECK(host.errors().empty());
    CHECK(host.juceAssertions() == 0);
}

// The four builders together: getState again and again on a worker thread while process() runs on
// the audio thread, FL-like blocks with random splits and parameter flushes over a looping transport,
// then the state restored on the message thread, with Live's read-back after the values-changed notice.
TEST_CASE("smoke.threads", "[fakehost-deck]")
{
    FakeHost host({.readBackAfterValuesChanged = true});
    REQUIRE(host.load(scenario::requireBundle("deck")));
    REQUIRE(host.prepare({}));
    host.params().clear();  // load() has made a values-changed notice and a read-back already

    const auto transport = Transport(48000.0).tempo(150.0).loop(0.0, 4.0, LoopReport::AfterFirstWrap).play();
    const auto blocks = BlockPlan::flLike(transport, 5 * 48000).withRandomSplits(0.25, 7).flushEvery(50);
    const auto threads = ThreadPlan()
                             .getState(100, CallThread::worker(0)).repeatedUntil(400)
                             .setState(450, CallThread::message()).waited();
    const auto run = host.run({.transport = &transport, .blocks = blocks, .threads = threads,
                               .input = InputSource::sine(1000.0, 0.25), .pace = Pace::realTime(10.0)});
    INFO(host.report());
    CHECK(run.ok());
    REQUIRE(run.scheduled.size() == 2);
    CHECK(run.scheduled[0].overlappedProcess);
    CHECK(run.scheduled[0].thread == "worker 0");
    CHECK(run.scheduled[1].ok);
    CHECK(run.scheduled[1].thread == "message");
    CHECK(host.params().restarts(Steinberg::Vst::kParamValuesChanged) >= 1);  // the restore's notice
    REQUIRE(!host.params().readBacks().empty());                               // and Live's read-back
    CHECK(host.params().readBacks().front().onMessageThread);

    host.unload();
    CHECK(host.errors().empty());
    CHECK(host.juceAssertions() == 0);
}

// FLFakeHost.exe exists so that a JUCE plugin takes its FL Studio paths (DESIGN 13.1). One of them shows
// from the host's side: JUCE 9.0.7's setState asks every host's stream for ISizeableStream except an
// FL host's. So this scenario passes under both programs only if the FL name does its job.
TEST_CASE("smoke.fl paths", "[fakehost-deck]")
{
    FakeHost host;
    REQUIRE(host.load(scenario::requireBundle("deck")));
    const auto state = host.getState();
    REQUIRE(state);
    const auto before = MemoryStream::sizeableQueries();
    REQUIRE(host.setState(*state));
    const auto asked = MemoryStream::sizeableQueries() - before;
    INFO(scenario::programName() << " asked " << asked << " times");
    if (scenario::runningAsFl())
        CHECK(asked == 0);
    else
        CHECK(asked > 0);
    host.unload();
    CHECK(host.errors().empty());
}
