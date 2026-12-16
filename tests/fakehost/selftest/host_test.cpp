// The fake host itself, against the in-process plugin of selftest/MockPlugin.h: the lifecycle calls,
// the contexts, blocks and flush calls a run delivers, automation and notes, the thread plan, the run's
// error detectors, the parameter recorder, state, streams, the debug output capture and the watchdog.

#include "Scenario.h"
#include "selftest/MockPlugin.h"

#include <catch2/catch_test_macros.hpp>

#if defined(_WIN32)
#include <windows.h>
#else
#include "selftest/ChildProcess.h"

#include <cstdio>
#include <cstdlib>
#endif

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iterator>
#include <limits>
#include <set>
#include <sstream>
#include <string>
#include <tuple>
#include <vector>

using namespace spool::fakehost;
using namespace spool::fakehost::selftest;
using Steinberg::Vst::ProcessContext;

namespace
{
    // A host with the mock plugin attached and prepared.
    struct Fixture
    {
        std::shared_ptr<MockLog> log = std::make_shared<MockLog>();
        MockPlugin plugin = makeMockPlugin(log);
        FakeHost host;

        explicit Fixture(HostOptions options = {}, const Setup& setup = {}) : host(std::move(options))
        {
            REQUIRE(host.attach(plugin.component, plugin.controller));
            REQUIRE(host.prepare(setup));
        }
    };

    std::vector<std::string> callNames(MockLog& log)
    {
        std::scoped_lock lock(log.mutex);
        std::vector<std::string> names;
        for (const CallLog& call : log.calls)
            names.push_back(call.call);
        return names;
    }
}

TEST_CASE("selftest.host.lifecycle and pass-through", "[fakehost-self]")
{
    Fixture f;
    const auto transport = Transport(48000.0).tempo(128.0).play();
    const auto run = f.host.run({.transport = &transport, .blocks = BlockPlan::fixed(48000, 480),
                                 .input = InputSource::sine(997.0, 0.5)});
    INFO(f.host.report());
    CHECK(run.ok());
    CHECK(run.processCalls == 100);
    CHECK(run.samples == 48000);

    std::vector<float> expected(48000);
    InputSource::sine(997.0, 0.5).fill(0, 48000, 0, 48000.0, expected.data());
    REQUIRE(run.output.size() == 2);
    CHECK(run.output[0] == expected);
    CHECK(run.output[1] == expected);

    const auto calls = f.log->processCalls();
    REQUIRE(calls.size() == 100);
    for (const ProcessLog& call : calls)
        REQUIRE(call.thread != std::this_thread::get_id());
    CHECK(run.blocks.front().thread == "audio");
    CHECK(calls.front().processMode == Steinberg::Vst::kRealtime);

    f.host.unload();
    CHECK(callNames(*f.log) == std::vector<std::string>{"initialize", "controller.initialize", "getState",
                                                        "setComponentState", "setupProcessing", "setActive(true)",
                                                        "setProcessing(true)", "setProcessing(false)",
                                                        "setActive(false)", "terminate", "controller.terminate"});
    CHECK(f.host.errors().empty());
}

TEST_CASE("selftest.host.every context follows the transport", "[fakehost-self]")
{
    Fixture f;
    const auto transport = Transport(48000.0)
                               .tempo(140.0)
                               .tempoRamp(24000, 72000, 150.0)
                               .loop(0.0, 4.0, LoopReport::AfterFirstWrap)
                               .play(0)
                               .stop(150000)
                               .seek(160000, 2.0)
                               .play(170000);
    const auto plan = BlockPlan::flLike(transport, 200000);
    const auto run = f.host.run({.transport = &transport, .blocks = plan});
    CHECK(run.ok());

    const auto calls = f.log->processCalls();
    REQUIRE(calls.size() == plan.size());
    std::int64_t start = 0;
    bool reportedLoop = false;
    for (std::size_t i = 0; i < calls.size(); ++i)
    {
        const ProcessLog& call = calls[i];
        INFO("call " << i << " at sample " << start);
        REQUIRE(call.hasContext);
        REQUIRE(call.numSamples == plan.calls()[i].samples);
        REQUIRE(call.numSamples <= 512);
        REQUIRE(call.context.projectTimeMusic == transport.reportedPpqAt(start));
        REQUIRE(call.context.tempo == transport.tempoAt(start));
        REQUIRE(((call.context.state & ProcessContext::kPlaying) != 0) == transport.playingAt(start));
        REQUIRE(call.context.continousTimeSamples == start);
        REQUIRE(call.context.sampleRate == 48000.0);
        if ((call.context.state & ProcessContext::kCycleValid) != 0)
            reportedLoop = true;
        if (i == 0)
            REQUIRE((call.context.state & ProcessContext::kCycleValid) == 0);
        start += call.numSamples;
    }
    CHECK(reportedLoop);
    CHECK(start == 200000);
}

TEST_CASE("selftest.host.flush calls do not move the host's time", "[fakehost-self]")
{
    Fixture f;
    const auto transport = Transport(48000.0).tempo(120.0).play();
    auto plan = BlockPlan::fixed(2048, 256);
    plan.insert(2, {CallKind::Flush, 0}).insert(4, {CallKind::EmptyWithBuses, 0}).insert(6, {CallKind::NoBuses, 128});
    // A0 A1 Flush A2 Empty A3 NoBuses A4 A5 A6 A7
    const auto run = f.host.run({.transport = &transport, .blocks = plan, .input = InputSource::sine(440.0)});
    CHECK(run.ok());
    CHECK(run.samples == 2048);
    REQUIRE(run.output.size() == 2);
    CHECK(run.output[0].size() == 2048);

    const auto calls = f.log->processCalls();
    REQUIRE(calls.size() == 11);
    CHECK(calls[2].numSamples == 0);
    CHECK(calls[2].numInputs == 0);
    CHECK(calls[2].numOutputs == 0);
    CHECK(calls[4].numSamples == 0);
    CHECK(calls[4].numInputs == 1);
    CHECK(calls[4].numOutputs == 1);
    CHECK(calls[6].numSamples == 128);
    CHECK(calls[6].numInputs == 0);
    CHECK(calls[6].numOutputs == 0);
    CHECK(calls[6].context.projectTimeMusic == transport.ppqAt(1024));
    CHECK(calls[7].context.projectTimeMusic == transport.ppqAt(1024));
    CHECK(calls[10].context.continousTimeSamples == 1792);
}

TEST_CASE("selftest.host.automation and notes land at their offsets", "[fakehost-self]")
{
    Fixture f;
    auto plan = BlockPlan::fixed(1024, 256);
    plan.insert(2, {CallKind::Flush, 0});  // A0 A1 Flush A2 A3
    const auto run = f.host.run({.blocks = plan,
                                 .automation = {{0, kGainId, 0.1}, {300, kGainId, 0.2}, {512, kGainId, 0.3}, {700, kGainId, 0.4}},
                                 .notes = {{10, true, 0, 60, 1.0f, 7}, {600, false, 0, 60, 0.0f, 7}}});
    CHECK(run.ok());
    const auto calls = f.log->processCalls();
    REQUIRE(calls.size() == 5);
    using Point = std::tuple<Steinberg::Vst::ParamID, std::int32_t, double>;
    CHECK(calls[0].params == std::vector<Point>{{kGainId, 0, 0.1}});
    CHECK(calls[1].params == std::vector<Point>{{kGainId, 44, 0.2}});
    CHECK(calls[2].params == std::vector<Point>{{kGainId, 0, 0.3}});  // the flush at sample 512 takes the point at 512
    CHECK(calls[3].params == std::vector<Point>{{kGainId, 188, 0.4}});
    CHECK(calls[4].params.empty());

    REQUIRE(calls[0].events.size() == 1);
    CHECK(calls[0].events[0].type == Steinberg::Vst::Event::kNoteOnEvent);
    CHECK(calls[0].events[0].sampleOffset == 10);
    CHECK(calls[0].events[0].noteOn.pitch == 60);
    CHECK(calls[0].events[0].noteOn.noteId == 7);
    REQUIRE(calls[3].events.size() == 1);
    CHECK(calls[3].events[0].type == Steinberg::Vst::Event::kNoteOffEvent);
    CHECK(calls[3].events[0].sampleOffset == 88);
    CHECK(calls[1].events.empty());
}

TEST_CASE("selftest.host.a worker's getState overlaps process", "[fakehost-self]")
{
    Fixture f;
    f.log->getStateStarted = false;  // attach's own getState set it
    f.log->holdProcessAt = 20;       // process call 20 waits until the worker's getState has begun...
    f.log->getStateSleepMs = 20;     // ...which lasts 20 ms while later calls run
    const auto run = f.host.run({.blocks = BlockPlan::fixed(48000, 64),
                                 .threads = ThreadPlan().getState(20, CallThread::worker(0))});
    INFO(f.host.report());
    CHECK(run.ok());
    CHECK(f.log->heldUntilGetState);
    REQUIRE(run.scheduled.size() == 1);
    CHECK(run.scheduled[0].ok);
    CHECK(run.scheduled[0].thread == "worker 0");
    CHECK(run.scheduled[0].overlappedProcess);

    const auto gets = f.log->callsNamed("getState");
    REQUIRE(gets.size() == 2);  // attach's, then the worker's
    CHECK(gets[1].thread != std::this_thread::get_id());
    CHECK(gets[1].thread != f.log->processCalls().front().thread);

    const auto hostCalls = f.host.calls();
    const auto it = std::find_if(hostCalls.rbegin(), hostCalls.rend(),
                                 [](const CallRecord& c) { return c.call == "component.getState"; });
    REQUIRE(it != hostCalls.rend());
    CHECK(it->thread == "worker 0");
    CHECK_FALSE(it->onMessageThread);
    CHECK(it->overlappedProcess);
}

TEST_CASE("selftest.host.waited and repeated calls", "[fakehost-self]")
{
    Fixture f;
    const auto threads = ThreadPlan()
                             .setProcessing(10, false, CallThread::worker(1)).waited()
                             .setProcessing(11, true, CallThread::message()).waited()
                             .getState(20, CallThread::worker(0)).repeatedUntil(80);
    const auto run = f.host.run({.blocks = BlockPlan::fixed(24000, 240), .threads = threads, .pace = Pace::realTime(8.0)});
    INFO(f.host.report());
    CHECK(run.ok());

    const auto off = f.log->callsNamed("setProcessing(false)");
    const auto on = f.log->callsNamed("setProcessing(true)");
    REQUIRE(off.size() == 1);
    REQUIRE(on.size() == 2);  // prepare's, then the plan's
    CHECK(off[0].processCallsBefore == 10);
    CHECK(on[1].processCallsBefore == 11);
    CHECK(on[1].thread == std::this_thread::get_id());

    REQUIRE(run.scheduled.size() == 3);
    CHECK(run.scheduled[0].thread == "worker 1");
    CHECK(run.scheduled[1].thread == "message");
    CHECK(run.scheduled[2].repetitions > 1);
    CHECK(run.scheduled[2].overlappedProcess);
}

TEST_CASE("selftest.host.process on rotating threads or on the message thread", "[fakehost-self]")
{
    {
        Fixture f;
        const auto run = f.host.run({.blocks = BlockPlan::fixed(9600, 96), .threads = ThreadPlan().processOnRotatingThreads(3)});
        CHECK(run.ok());
        std::set<std::thread::id> threads;
        for (const ProcessLog& call : f.log->processCalls())
            threads.insert(call.thread);
        CHECK(threads.size() == 3);
        CHECK(threads.count(std::this_thread::get_id()) == 0);
        CHECK(f.log->mostAtOnce.load() == 1);
        REQUIRE(run.blocks.size() == 100);
        CHECK(run.blocks[0].thread == "audio");
        CHECK(run.blocks[1].thread == "audio 2");
        CHECK(run.blocks[2].thread == "audio 3");
        CHECK(run.blocks[3].thread == "audio");
    }
    {
        Fixture f;
        const auto run = f.host.run({.blocks = BlockPlan::fixed(9600, 96), .threads = ThreadPlan().processOnMessageThread()});
        CHECK(run.ok());
        for (const ProcessLog& call : f.log->processCalls())
            REQUIRE(call.thread == std::this_thread::get_id());
        CHECK(run.blocks.front().thread == "message");
    }
}

TEST_CASE("selftest.host.offline mode reaches process", "[fakehost-self]")
{
    Setup setup;
    setup.offline = true;
    setup.maxBlock = 1024;
    Fixture f({}, setup);
    const auto run = f.host.run({.blocks = BlockPlan::fixed(4096, 1024)});
    CHECK(run.ok());
    CHECK(f.log->processCalls().front().processMode == Steinberg::Vst::kOffline);
    CHECK(f.host.setup().offline);
}

// The run's own error detectors. Every scenario's "no errors" check relies on them, so each is shown to catch
// exactly the one bad call the mock makes on request.

TEST_CASE("selftest.host.a failed process call is an error", "[fakehost-self]")
{
    Fixture f;
    f.log->failProcessAt = 3;
    auto plan = BlockPlan::fixed(4096, 512);
    plan.insert(6, {CallKind::Flush, 0});
    const auto run = f.host.run({.blocks = plan, .input = InputSource::sine(440.0)});
    INFO(f.host.report());
    CHECK_FALSE(run.ok());
    REQUIRE(run.errors.size() == 1);
    CHECK(run.errors[0] == "process (call 3, audio, 512 samples) returned kResultFalse on the audio thread");
    CHECK(f.host.errors() == run.errors);
    REQUIRE(run.blocks.size() == 9);  // the run carries on, as a host does
    CHECK(run.blocks[3].result == Steinberg::kResultFalse);
    CHECK(run.nonFiniteSamples == 0);

    // A flush call that fails is caught the same way.
    Fixture g;
    g.log->failProcessAt = 6;
    const auto flushRun = g.host.run({.blocks = plan});
    REQUIRE(flushRun.errors.size() == 1);
    CHECK(flushRun.errors[0].find("process (call 6, flush, 0 samples) returned kResultFalse") == 0);
}

TEST_CASE("selftest.host.a non-finite output sample is an error", "[fakehost-self]")
{
    for (const float bad : {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(),
                            -std::numeric_limits<float>::infinity()})
    {
        INFO("the mock writes " << bad);
        Fixture f;
        f.log->nonFiniteAt = 5;
        f.log->nonFiniteValue = bad;
        const auto run = f.host.run({.blocks = BlockPlan::fixed(4096, 512), .input = InputSource::sine(440.0)});
        INFO(f.host.report());
        CHECK(run.nonFiniteSamples == 1);
        REQUIRE(run.errors.size() == 1);
        CHECK(run.errors[0] == "process (call 5) wrote 1 non-finite samples");
        REQUIRE(run.output.size() == 2);
        CHECK(std::isfinite(run.output[0][5 * 512 - 1]));
        CHECK_FALSE(std::isfinite(run.output[0][5 * 512]));
        CHECK(std::isfinite(run.output[0][5 * 512 + 1]));
    }
}

TEST_CASE("selftest.host.a block above maxSamplesPerBlock is an error", "[fakehost-self]")
{
    Setup setup;
    setup.maxBlock = 256;
    Fixture f({}, setup);
    const std::vector<std::size_t> sizes{256, 512, 256};
    const auto run = f.host.run({.blocks = BlockPlan::fromSizes(sizes), .input = InputSource::sine(440.0)});
    INFO(f.host.report());
    REQUIRE(run.errors.size() == 1);
    CHECK(run.errors[0] == "call 1: 512 samples, more than the maxSamplesPerBlock set up (256)");
    CHECK(run.samples == 1024);  // the call is made all the same, as a careless host would make it
    const auto calls = f.log->processCalls();
    REQUIRE(calls.size() == 3);
    CHECK(calls[1].numSamples == 512);

    // A block of exactly maxSamplesPerBlock is fine.
    const auto exact = f.host.run({.blocks = BlockPlan::fixed(1024, 256), .startSample = 1024});
    CHECK(exact.ok());
}

TEST_CASE("selftest.host.parameter recorder and Live's read-back", "[fakehost-self]")
{
    Fixture f({.readBackAfterValuesChanged = true});
    f.host.params().clear();

    // A gesture on the message thread before call 5; the edit reaches the processor in call 5.
    MockController* controller = f.plugin.controllerObject;
    const auto threads = ThreadPlan().call(5, "an edit", [controller](FakeHost&) { controller->edit(0.75); },
                                           CallThread::message()).waited();
    const auto run = f.host.run({.blocks = BlockPlan::fixed(4800, 480), .threads = threads});
    CHECK(run.ok());

    const auto events = f.host.params().events();
    REQUIRE(events.size() == 3);
    CHECK(events[0].kind == ParamEvent::Kind::BeginEdit);
    CHECK(events[1].kind == ParamEvent::Kind::PerformEdit);
    CHECK(events[1].id == kGainId);
    CHECK(events[1].value == 0.75);
    CHECK(events[1].onMessageThread);
    CHECK(events[1].thread == "message");
    CHECK(events[2].kind == ParamEvent::Kind::EndEdit);
    CHECK(f.host.params().offMessageThread() == 0);

    const auto calls = f.log->processCalls();
    REQUIRE(calls.size() == 10);
    using Point = std::tuple<Steinberg::Vst::ParamID, std::int32_t, double>;
    CHECK(calls[4].params.empty());
    CHECK(calls[5].params == std::vector<Point>{{kGainId, 0, 0.75}});

    // A restored state: the controller says its values changed, and the host reads them all back.
    const auto state = f.host.getState();
    REQUIRE(state);
    REQUIRE(f.host.setState(*state));
    CHECK(f.host.params().restarts(Steinberg::Vst::kParamValuesChanged) == 1);
    const auto readBacks = f.host.params().readBacks();
    REQUIRE(readBacks.size() == 1);
    REQUIRE(readBacks[0].values.size() == 1);
    CHECK(readBacks[0].values[0].first == kGainId);
    CHECK(readBacks[0].values[0].second == 0.75);

    const auto gain = f.host.findParameter("Gain");
    REQUIRE(gain);
    CHECK(gain->id == kGainId);
    CHECK(f.host.paramNormalized(kGainId) == 0.75);
}

TEST_CASE("selftest.host.state round trip with a controller state", "[fakehost-self]")
{
    Fixture f;
    const auto state = f.host.getState();
    REQUIRE(state);
    CHECK(state->hasController);
    REQUIRE(state->component.size() == 12);
    CHECK(std::string(state->component.begin(), state->component.begin() + 4) == "MOCK");
    CHECK(std::string(state->controller.begin(), state->controller.begin() + 4) == "CTRL");
    CHECK(f.host.lastState() == state);
    CHECK(f.host.setState(*state));
    CHECK(f.log->callsNamed("setState").size() == 1);
    CHECK(f.log->callsNamed("controller.setState").size() == 1);
    CHECK(f.host.errors().empty());

    PluginState bad;
    bad.component = {1, 2, 3};
    CHECK_FALSE(f.host.setState(bad));
    CHECK(f.host.errorCount() == 1);
    f.host.clearErrors();
}

TEST_CASE("selftest.host.memory streams", "[fakehost-self]")
{
    using namespace Steinberg;
    auto stream = owned(new MemoryStream({}, true));
    const char text[] = "0123456789";
    int32 done = 0;
    CHECK(stream->write(const_cast<char*>(text), 10, &done) == kResultOk);
    CHECK(done == 10);
    int64 position = -1;
    CHECK(stream->tell(&position) == kResultOk);
    CHECK(position == 10);
    CHECK(stream->seek(2, IBStream::kIBSeekSet, &position) == kResultOk);
    char read[8] = {};
    CHECK(stream->read(read, 4, &done) == kResultOk);
    CHECK(std::string(read, 4) == "2345");
    CHECK(stream->seek(-2, IBStream::kIBSeekEnd, &position) == kResultOk);
    CHECK(position == 8);
    CHECK(stream->read(read, 8, &done) == kResultOk);
    CHECK(done == 2);
    CHECK(stream->read(read, 8, &done) == kResultOk);
    CHECK(done == 0);
    CHECK(stream->seek(-1, IBStream::kIBSeekSet, nullptr) == kInvalidArgument);
    int64 size = 0;
    CHECK(stream->getStreamSize(size) == kResultOk);
    CHECK(size == 10);

    FUnknownPtr<ISizeableStream> sizeable(static_cast<IBStream*>(stream.get()));
    CHECK(sizeable.getInterface() != nullptr);
    auto plain = owned(new MemoryStream({}, false));
    FUnknownPtr<ISizeableStream> notSizeable(static_cast<IBStream*>(plain.get()));
    CHECK(notSizeable.getInterface() == nullptr);
}

TEST_CASE("selftest.host.debug output is captured in-process", "[fakehost-self]")
{
    FakeHost host;
#if defined(_WIN32)
    OutputDebugStringW(L"spool fake host self-test line\n");
    OutputDebugStringA("JUCE Assertion failure in juce_Example.cpp:42\n");
#else
    // macOS: what JUCE's Logger::outputDebugString and Spool's logs write there, stderr.
    std::fputs("spool fake host self-test line\n", stderr);
    std::fputs("JUCE Assertion failure in juce_Example.cpp:42\n", stderr);
    std::fflush(stderr);
#endif
    const auto lines = host.debugOutput();
    REQUIRE(lines.size() == 2);
    CHECK(lines[0].text == "spool fake host self-test line");
#if defined(_WIN32)
    CHECK(lines[0].thread == "message");  // the writing thread is known only on Windows, where the capture is a call
#endif
    CHECK(host.juceAssertions() == 1);
}

TEST_CASE("selftest.host.bundles by name", "[fakehost-self]")
{
    auto& options = scenario::options();
    const auto saved = options;
    options.bundles["deck"] = "C:/one/Deck.vst3";
    options.plugin = "C:/two/Other.vst3";
    CHECK(scenario::bundle("deck") == std::filesystem::path("C:/one/Deck.vst3"));
    CHECK(scenario::bundle("host") == std::filesystem::path("C:/two/Other.vst3"));
    options = saved;
    std::string program = scenario::programName();  // spool_fakehost, spool_fakehost_tests or FLFakeHost
    std::transform(program.begin(), program.end(), program.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    CHECK(program.find("fakehost") != std::string::npos);
}

// The watchdog: this program runs itself on the hidden case below, whose plugin never returns from
// setActive, and must end with exit code 3 and say what hung.
TEST_CASE("selftest.host.the watchdog ends a hung process", "[fakehost-self]")
{
#if !defined(_WIN32)
    const auto log = scenario::outputDir("selftest.watchdog") / "child-output.txt";
    setenv("SPOOL_WATCHDOG_CHILD", "1", 1);  // the child inherits it
    const selftest::ChildRun run = selftest::runThisProgram({"selftest.host.watchdog child"}, log);
    unsetenv("SPOOL_WATCHDOG_CHILD");
    INFO(run.output);
    CHECK(run.finished);
    CHECK(run.exitCode == 3);
    CHECK(run.output.find("has not returned") != std::string::npos);
    CHECK(run.output.find("setActive(true) on the message thread") != std::string::npos);
#else
    std::wstring exe(32768, L'\0');
    exe.resize(GetModuleFileNameW(nullptr, exe.data(), static_cast<DWORD>(exe.size())));
    std::wstring command = L"\"" + exe + L"\" \"selftest.host.watchdog child\"";

    const auto log = scenario::outputDir("selftest.watchdog") / "child-output.txt";
    SECURITY_ATTRIBUTES inherit{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    HANDLE file = CreateFileW(log.c_str(), GENERIC_WRITE, FILE_SHARE_READ, &inherit, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    REQUIRE(file != INVALID_HANDLE_VALUE);
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdOutput = file;
    startup.hStdError = file;
    PROCESS_INFORMATION process{};
    SetEnvironmentVariableW(L"SPOOL_WATCHDOG_CHILD", L"1");  // the child inherits it
    const BOOL started = CreateProcessW(nullptr, command.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr,
                                        nullptr, &startup, &process);
    SetEnvironmentVariableW(L"SPOOL_WATCHDOG_CHILD", nullptr);
    CloseHandle(file);
    REQUIRE(started);
    const DWORD waited = WaitForSingleObject(process.hProcess, 60000);
    DWORD exitCode = 0;
    GetExitCodeProcess(process.hProcess, &exitCode);
    if (waited != WAIT_OBJECT_0)
        TerminateProcess(process.hProcess, 99);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);

    std::ifstream in(log, std::ios::binary);
    const std::string output((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    INFO(output);
    CHECK(waited == WAIT_OBJECT_0);
    CHECK(exitCode == 3);
    CHECK(output.find("has not returned") != std::string::npos);
    CHECK(output.find("setActive(true) on the message thread") != std::string::npos);
#endif
}

// The child of the test above. A wildcard such as "selftest.*" selects hidden test cases too, so it hangs only when
// its parent runs it.
TEST_CASE("selftest.host.watchdog child", "[.fakehost-watchdog-child]")
{
#if defined(_WIN32)
    if (GetEnvironmentVariableW(L"SPOOL_WATCHDOG_CHILD", nullptr, 0) == 0)
        SKIP("only the watchdog test runs this");
#else
    if (std::getenv("SPOOL_WATCHDOG_CHILD") == nullptr)
        SKIP("only the watchdog test runs this");
#endif
    auto log = std::make_shared<MockLog>();
    auto plugin = makeMockPlugin(log);
    FakeHost host({.hangTimeout = std::chrono::milliseconds(500)});
    REQUIRE(host.attach(plugin.component, plugin.controller));
    log->setActiveSleepMs = 20000;
    host.setActive(true);  // the watchdog ends the process before this returns
    FAIL("the watchdog did not end the process");
}
