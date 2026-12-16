// In-process tests of the Deck's processor and its parts (PLAN T1.09), label "deck": the render detectors (6.8.4),
// the settings and state formats (11.2, 11.4), the speed parameter (6.14), and the processor's parameters, latency and
// state without a host; in development builds also the event FIFO's one reader (6.11), a failed ring build asked
// for again (6.6.1) and the track name and colour taken in and logged only when they change (6.6.6). The fake host's
// scenarios (tests/fakehost/scenarios/deck_*.cpp) cover the processor in a real VST3 host; log_test.cpp covers its log
// off the message thread.

#include "DeckSettings.h"
#include "DeckState.h"
#include "DeckViewModel.h"
#include "Parameters.h"
#include "Processor.h"
#include "RenderDetection.h"
#include "deck_test_support.h"

#include "common/Log.h"

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <memory>
#include <optional>
#include <thread>

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter();

using namespace spool::deck;

namespace
{
    constexpr double kRate = 48000.0;

    RenderDetection::Call call(int samples, double wall, bool playing = true, bool flag = false, bool messageThread = false)
    {
        RenderDetection::Call c;
        c.samples = samples;
        c.sampleRate = kRate;
        c.offlineFlag = flag;
        c.onMessageThread = messageThread;
        c.playing = playing;
        c.wallSeconds = wall;
        return c;
    }

    juce::MemoryBlock block(const char* text)
    {
        return juce::MemoryBlock(text, std::strlen(text));
    }

    // The processor's log goes to the build tree when ctest did not say where.
    void logToTestFolder()
    {
        if (juce::SystemStats::getEnvironmentVariable("SPOOL_LOG_DIR", {}).isEmpty())
            spool::test::deck::setTestEnvironment("SPOOL_LOG_DIR", juce::File(SPOOL_DECK_TEST_DIR).getChildFile("logs").getFullPathName());
    }
}

//==================================================================================================
// Render detection (6.8.4)

TEST_CASE("render detection: the offline flag at once and while it lasts", "[deck][render]")
{
    RenderDetection d;
    auto r = d.update(call(512, 0.0, true, true));
    CHECK(r.started);
    CHECK(r.detector == RenderDetector::OfflineFlag);
    r = d.update(call(512, 0.01, true, true));
    CHECK(!r.started);
    CHECK(r.rendering);
    r = d.update(call(512, 0.02, true, false));
    CHECK(r.ended);
    CHECK(r.endedDetector == RenderDetector::OfflineFlag);
    CHECK(!r.rendering);
}

TEST_CASE("render detection: the message thread at once while playing and until the stop", "[deck][render]")
{
    RenderDetection d;
    auto r = d.update(call(512, 0.0, false, false, true));
    CHECK(!r.rendering);  // stopped: whatever the thread, not a render
    r = d.update(call(512, 0.01, true, false, true));
    CHECK(r.started);
    CHECK(r.detector == RenderDetector::MessageThread);
    r = d.update(call(512, 0.02, true, false, false));
    CHECK(r.rendering);   // a call from another thread does not end it
    r = d.update(call(512, 0.03, false, false, false));
    CHECK(r.ended);
    CHECK(!r.rendering);
}

TEST_CASE("render detection: calls faster than real time after 2 s of audio", "[deck][render]")
{
    // 10 times real time: 512 samples every 1.07 ms.
    RenderDetection d;
    double wall = 0.0;
    std::int64_t audio = 0;
    std::int64_t foundAt = -1;
    for (int i = 0; i < 400 && foundAt < 0; ++i)
    {
        if (d.update(call(512, wall)).started)
            foundAt = audio;
        audio += 512;
        wall += 512.0 / kRate / 10.0;
    }
    CHECK(d.detector() == RenderDetector::FastCalls);
    CHECK(foundAt >= 96000);
    CHECK(foundAt < 96000 + 512);

    // Just under 1.5x, never.
    RenderDetection slower;
    wall = 0.0;
    for (int i = 0; i < 10000; ++i)
    {
        CHECK_FALSE(slower.update(call(512, wall)).rendering);
        wall += 512.0 / kRate / 1.45;
    }
}

TEST_CASE("render detection: real-time playback in bursts is never a render", "[deck][render]")
{
    // FL's way: each 512-sample buffer as three blocks back to back, the buffers in real time, for 60 s.
    RenderDetection d;
    double wall = 0.0;
    bool rendering = false;
    for (int buffer = 0; buffer < 60 * 48000 / 512; ++buffer)
    {
        for (const int part : {214, 214, 84})
            rendering = d.update(call(part, wall)).rendering || rendering;
        wall += 512.0 / kRate;
    }
    CHECK_FALSE(rendering);
}

TEST_CASE("render detection: a pause inside a fast render does not end it; reset does", "[deck][render]")
{
    RenderDetection d;
    double wall = 0.0;
    for (int i = 0; i < 300; ++i)
    {
        d.update(call(512, wall));
        wall += 0.0005;
    }
    REQUIRE(d.rendering());
    wall += 3.0; // a slow plugin elsewhere
    CHECK(d.update(call(512, wall)).rendering);
    CHECK(d.update(call(512, wall + 0.0005)).rendering);
    CHECK(d.reset() == RenderDetector::FastCalls);
    CHECK_FALSE(d.rendering());
}

//==================================================================================================
// Settings and state (11.2, 11.4)

TEST_CASE("settings: the JSON round trip gives the same bytes and keeps unknown keys", "[deck][state]")
{
    DeckSettings s;
    s.mode = DeckMode::Tape;
    s.speedCents = 1200.0 * std::log2(150.0 / 140.0);
    s.key = "A min";
    s.projectName = "beat \"one\" \\ two\n";
    s.printSpeeds = {-119.44280, 196.2};
    s.sourceBpm = 128.25;
    s.loopBars = 4;
    s.bend = -0.25;
    s.unknown.set("futureKey", juce::var(42));
    const juce::String json = s.toJson();

    const auto back = DeckSettings::fromJson(json);
    REQUIRE(back.has_value());
    CHECK(back->toJson() == json);
    CHECK(back->speedCents == s.speedCents); // the exact double
    CHECK(back->projectName == s.projectName);
    CHECK(back->unknown["futureKey"] == juce::var(42));
    CHECK(back->sourceBpm == s.sourceBpm);

    // A newer build's settings: unknown keys, nested values included, survive in their order.
    const juce::String newer = R"({"mode":"THRU","zeta":{"a":[1,2.5,"x",true]},"glideMs":20,"alpha":null})";
    const auto n = DeckSettings::fromJson(newer);
    REQUIRE(n.has_value());
    const juce::String written = n->toJson();
    CHECK(written.contains(R"("zeta":{"a":[1,2.5,"x",true]})"));
    CHECK(written.indexOf("\"zeta\"") < written.indexOf("\"alpha\""));
    CHECK(DeckSettings::fromJson(written)->toJson() == written);
}

TEST_CASE("settings: wrong values take the nearest valid one and are reported", "[deck][state]")
{
    juce::StringArray problems;
    const auto s = DeckSettings::fromJson(
        R"({"glideMs":1,"ringSec":1000,"mode":"FAST","monitorTrimDb":-2,"key":"H# major","speedCents":"lots","sourceBpm":"host"})",
        &problems);
    REQUIRE(s.has_value());
    CHECK(s->glideMs == 5.0);
    CHECK(s->ringSec == 300.0);
    CHECK(s->mode == DeckMode::Thru);
    CHECK(s->monitorTrimDb == -1.0);
    CHECK(s->key.isEmpty());
    CHECK(s->speedCents == 0.0);
    CHECK(!s->sourceBpm.has_value());
    CHECK(problems.size() == 6);
    CHECK_FALSE(DeckSettings::fromJson("not json").has_value());
}

TEST_CASE("state container: SETT, LINK and unknown chunks, in order", "[deck][state]")
{
    DeckStateData d;
    d.settings = block("{\"mode\":\"THRU\"}");
    d.link = defaultLinkChunk();
    d.others.push_back({{'A', 'N', 'L', 'Y'}, block("analysis")});
    d.others.push_back({{'Z', 'Z', 'Z', 'Z'}, block("")});
    const juce::MemoryBlock bytes = writeDeckState(d);
    CHECK(std::memcmp(bytes.getData(), "SPLD", 4) == 0);

    juce::String problem;
    const auto back = readDeckState(bytes.getData(), bytes.getSize(), problem);
    REQUIRE(back.has_value());
    REQUIRE(back->others.size() == 2);
    CHECK(back->others[0].bytes == block("analysis"));
    CHECK(writeDeckState(*back) == bytes);

    CHECK_FALSE(readDeckState(bytes.getData(), bytes.getSize() - 1, problem).has_value());
    CHECK_FALSE(readDeckState("JUNKJUNK", 8, problem).has_value());
}

//==================================================================================================
// The speed parameter (6.14)

TEST_CASE("speed parameter: the taper and the typed double", "[deck][parameters]")
{
    SpeedParameter p;
    CHECK(p.getDefaultValue() == 0.5f);
    CHECK(p.cents() == 0.0);
    CHECK(SpeedParameter::centsFor(1.0f) == 2400.0);
    CHECK(SpeedParameter::centsFor(0.0f) == -2400.0);

    const double typed = 1200.0 * std::log2(150.0 / 140.0);
    p.setCents(typed);
    CHECK(p.cents() == typed);
    CHECK(p.holdsTypedValue());
    p.setValue(p.getValue()); // a host sends the same value back: still the typed double
    CHECK(p.cents() == typed);
    p.setValue(std::nextafter(p.getValue(), 1.0f)); // a host moved it, however little
    CHECK_FALSE(p.holdsTypedValue());
    CHECK(p.cents() != typed);
    CHECK(std::abs(p.cents() - typed) < 0.001);

    CHECK(p.getText(SpeedParameter::normalisedFor(typed), 0) == "+119.44");
    CHECK(std::abs(SpeedParameter::centsFor(p.getValueForText("+119.44 c")) - 119.44) < 1e-3);
    CHECK(std::abs(SpeedParameter::centsFor(p.getValueForText("7.143 %")) - 119.4472) < 1e-2);
    CHECK(std::abs(SpeedParameter::centsFor(p.getValueForText("1 st")) - 100.0) < 1e-3);
}

TEST_CASE("linear parameter: the plain value round-trips through the state exactly", "[deck][parameters]")
{
    LinearParameter p(juce::ParameterID{"bend", 1}, "Bend", -1.0, 1.0, 0.0, 2);
    CHECK(p.getDefaultValue() == 0.5f);
    CHECK(p.plain() == 0.0);
    for (const float x : {0.1f, 0.55f, 0.123456f, 1.0f, 0.0f})
    {
        p.setValue(x);
        const double plain = p.plain();
        LinearParameter q(juce::ParameterID{"bend", 1}, "Bend", -1.0, 1.0, 0.0, 2);
        q.setPlain(plain);
        CHECK(q.getValue() == x);
    }
}

//==================================================================================================
// The processor without a host

TEST_CASE("processor: parameters, latency and the state", "[deck][processor]")
{
    const juce::ScopedJuceInitialiser_GUI juceRuntime;
    logToTestFolder();
    std::unique_ptr<juce::AudioProcessor> created(createPluginFilter());
    auto* p = dynamic_cast<Processor*>(created.get());
    REQUIRE(p != nullptr);

    // The six parameters of 6.14, in their fixed order; two-state ones are two-step choices.
    const auto& parameters = p->getParameters();
    REQUIRE(parameters.size() == 6);
    const char* ids[] = {"amount", "stop", "dip", "bend", "return", "bypass"};
    for (int i = 0; i < 6; ++i)
    {
        auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(parameters[i]);
        REQUIRE(withId != nullptr);
        CHECK(withId->getParameterID() == ids[i]);
    }
    for (const int i : {1, 2, 4, 5})
    {
        CHECK(parameters[i]->getNumSteps() == 2);
        CHECK(parameters[i]->isDiscrete());
    }
    CHECK(p->getBypassParameter() == parameters[5]);
    CHECK(p->getLatencySamples() == 66);

    // A fresh instance's state, and the same bytes after a round trip (11.4 rules 1 and 5).
    juce::MemoryBlock fresh;
    p->getStateInformation(fresh);
    p->setStateInformation(fresh.getData(), static_cast<int>(fresh.getSize()));
    juce::MemoryBlock again;
    p->getStateInformation(again);
    CHECK(again == fresh);

    // Saved in TAPE with a typed speed: another instance reopens it in THRU with the resume, and saves the same bytes.
    const double typed = 1200.0 * std::log2(150.0 / 140.0);
    p->setMode(DeckMode::Tape);
    p->setSpeedCents(typed);
    juce::MemoryBlock tape;
    p->getStateInformation(tape);

    std::unique_ptr<juce::AudioProcessor> createdOther(createPluginFilter());
    auto* q = dynamic_cast<Processor*>(createdOther.get());
    REQUIRE(q != nullptr);
    q->setStateInformation(tape.getData(), static_cast<int>(tape.getSize()));
    DeckStatus s = q->status();
    CHECK(s.mode == static_cast<int>(DeckMode::Tape));
    CHECK(s.resumePending == 1);
    CHECK(s.tapeEffective == 0);
    CHECK(s.speedCents == typed);
    juce::MemoryBlock reopened;
    q->getStateInformation(reopened);
    CHECK(reopened == tape);
    q->resumeTape();
    s = q->status();
    CHECK(s.tapeEffective == 1);
    CHECK(s.resumePending == 0);

    // A chunk from a newer build survives the round trip.
    juce::MemoryOutputStream withChunk;
    withChunk.write(tape.getData(), tape.getSize());
    withChunk.write("ANLY", 4);
    withChunk.writeInt64(3);
    withChunk.write("abc", 3);
    q->setStateInformation(withChunk.getData(), static_cast<int>(withChunk.getDataSize()));
    juce::MemoryBlock kept;
    q->getStateInformation(kept);
    CHECK(kept == withChunk.getMemoryBlock());

    // Garbage is ignored: the settings stay.
    q->setStateInformation("garbage", 7);
    CHECK(q->status().speedCents == typed);
}

#if SPOOL_TEST_FEATURES
//==================================================================================================
// The processor's threads and its ring (development builds: the test hooks and the file log)

namespace
{
    bool waitFor(const std::function<bool()>& condition, int timeoutMs)
    {
        const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
        while (std::chrono::steady_clock::now() < until)
        {
            if (condition())
                return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        return condition();
    }

    // One stopped block of silence on the calling thread, as a host's audio thread would make it.
    void processOneBlock(Processor& p)
    {
        juce::AudioBuffer<float> buffer(2, 512);
        buffer.clear();
        juce::MidiBuffer midi;
        const juce::ScopedLock lock(p.getCallbackLock());
        p.processBlock(buffer, midi);
    }

    int occurrences(const juce::String& text, const juce::String& part)
    {
        int count = 0;
        for (int at = text.indexOf(part); at >= 0; at = text.indexOf(at + part.length(), part))
            ++count;
        return count;
    }
}

TEST_CASE("processor: the event FIFO has one reader at a time, with releaseResources on a worker while the timer drains",
          "[deck][processor]")
{
    // juce::AbstractFifo allows one reader. The 30 Hz timer drains the audio thread's events on the message thread, and
    // releaseResources() drains them on the thread the host deactivates from, which can be another (FL's, or the fake
    // host's thread plan). Here the two overlap for certain: the timer's drain stops at its first line, because another
    // thread holds the log's file mutex for 400 ms, and a worker deactivates the plugin 150 ms in.
    const juce::ScopedJuceInitialiser_GUI juceRuntime;
    const spool::test::deck::LogFolder logs("event-drain-logs");
    {
        std::unique_ptr<juce::AudioProcessor> created(createPluginFilter());
        auto* p = dynamic_cast<Processor*>(created.get());
        REQUIRE(p != nullptr);
        p->prepareToPlay(kRate, 512);
        const juce::File file = spool::common::Log::currentFile();
        REQUIRE(file.getParentDirectory() == logs.folder);

        // 40 host resets, each an event of its own: "host reset, treated as a seek at w=<its block's start>".
        constexpr int kResets = 40;
        for (int i = 0; i < kResets; ++i)
        {
            p->reset();
            processOneBlock(*p);
        }

        std::atomic<bool> holding{false};
        std::thread holder([&] {
            const auto held = spool::common::Log::holdLockForTest();
            holding.store(true);
            std::this_thread::sleep_for(std::chrono::milliseconds(400));
        });
        while (!holding.load())
            std::this_thread::yield();
        std::thread worker([&] {
            std::this_thread::sleep_for(std::chrono::milliseconds(150));
            p->releaseResources();
        });
        p->runTimerForTest(); // the timer's round: back once the holder lets go
        worker.join();
        holder.join();
        p->runTimerForTest(); // the worker's lines into the file, and anything left in the FIFO

        // Every reset logged once, and nothing else made up from the FIFO's slots.
        const juce::String text = file.loadFileAsString();
        for (int i = 0; i < kResets; ++i)
        {
            const juce::String line = "host reset, treated as a seek at w=" + juce::String(i * 512) + "\n";
            INFO(line.trimEnd().toStdString());
            CHECK(occurrences(text, line) == 1);
        }
        CHECK(occurrences(text, "host reset, treated as a seek") == kResets);
        CHECK(occurrences(text, "deck #") == occurrences(text, "host reset") + 2); // prepared, released
    }
}

TEST_CASE("processor: a ring build that failed is asked for again when TAPE is chosen again or at the next prepare",
          "[deck][processor]")
{
    // 6.6.1: the ring is built on a worker when TAPE is chosen. When that build fails (out of memory), TAPE plays as
    // THRU and the window says RING FAILED; choosing TAPE again, or the next prepare, must try again.
    const juce::ScopedJuceInitialiser_GUI juceRuntime;
    logToTestFolder();
    std::unique_ptr<juce::AudioProcessor> created(createPluginFilter());
    auto* p = dynamic_cast<Processor*>(created.get());
    REQUIRE(p != nullptr);
    p->prepareToPlay(kRate, 512);
    const auto window = [p] {
        processOneBlock(*p); // the audio thread's side of the state line
        view::Inputs in;
        in.settings = p->settings();
        in.status = p->status();
        return view::makeView(in);
    };

    // The first build fails.
    p->failRingBuildsForTest(1);
    p->setMode(DeckMode::Tape);
    REQUIRE(waitFor([p] { return p->status().ringFailed == 1; }, 10000));
    CHECK(p->status().ringsBuilt == 0);
    view::View v = window();
    CHECK(v.state == "RING FAILED: not enough memory for a 60 s ring");
    CHECK(v.badge == "RING FAILED");
    CHECK(p->status().block.ringReady == 0);
    CHECK(p->status().block.engineState == static_cast<int>(EngineState::Idle));

    // Nothing asks again by itself: it stays failed, and says so.
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    CHECK(p->status().ringsBuilt == 0);
    CHECK(window().state == "RING FAILED: not enough memory for a 60 s ring");

    // TAPE chosen again: asked again, built, and TAPE has its ring.
    p->setMode(DeckMode::Tape);
    REQUIRE(waitFor([p] { return p->status().ringsBuilt == 1; }, 10000));
    CHECK(p->status().ringFailed == 0);
    v = window();
    CHECK(p->status().block.ringReady == 1);
    CHECK(v.state == "STOPPED: 1.00x");
    CHECK(v.badge != "RING FAILED");
    const std::uint64_t requestsAfterRetry = p->status().ringRequests;

    // A new ring length whose build fails; the next prepare asks again.
    p->failRingBuildsForTest(1);
    juce::DynamicObject::Ptr shorter = new juce::DynamicObject();
    shorter->setProperty("ringSec", 30.0);
    REQUIRE(p->applySettings(juce::var(shorter.get())));
    REQUIRE(waitFor([p] { return p->status().ringFailed == 1; }, 10000));
    CHECK(p->status().ringsBuilt == 1);
    p->releaseResources();
    p->prepareToPlay(kRate, 512);
    REQUIRE(waitFor([p] { return p->status().ringsBuilt == 2; }, 10000));
    CHECK(p->status().ringFailed == 0);
    CHECK(p->status().ringRequests == requestsAfterRetry + 2);
    v = window();
    CHECK(p->status().block.ringReady == 1);
    CHECK(p->status().block.corridor == static_cast<std::int64_t>(30.0 * kRate));

    // Built: the same setup asks for nothing more.
    p->releaseResources();
    p->prepareToPlay(kRate, 512);
    p->setMode(DeckMode::Tape);
    CHECK(p->status().ringRequests == requestsAfterRetry + 2);
}

TEST_CASE("processor: the track name and colour are taken in and logged only when they change", "[deck][processor]")
{
    // 6.6.6, measure M28: FL 26.2 sends the track's name and colour at construction and again at every change, on the
    // message thread, and repeats unchanged calls in bursts of up to 28 (at load, editor open and close, export start
    // and end, latency changes). One line per change, and the placement follows every change.
    const juce::ScopedJuceInitialiser_GUI juceRuntime;
    const spool::test::deck::LogFolder logs("track-name-logs");
    std::unique_ptr<juce::AudioProcessor> created(createPluginFilter());
    auto* p = dynamic_cast<Processor*>(created.get());
    REQUIRE(p != nullptr);

    const auto send = [p](std::optional<juce::String> name, std::optional<juce::uint32> colour, int times) {
        juce::AudioProcessor::TrackProperties properties;
        properties.name = std::move(name);
        properties.colourARGB = colour;
        for (int i = 0; i < times; ++i)
            p->updateTrackProperties(properties);
    };
    constexpr juce::uint32 kFlDefault = 0xFF716C63u; // FL 26.2's default track colour, RGB(113, 108, 99)
    constexpr juce::uint32 kRed = 0xFFC83C28u;       // the colour set in the session's step 2m, RGB(200, 60, 40)

    // A burst of 28 identical calls, as FL sends them: one line, and the Deck knows it is on the Master.
    send("Master", kFlDefault, 28);
    const juce::File file = spool::common::Log::currentFile();
    REQUIRE(file.getParentDirectory() == logs.folder);
    CHECK(occurrences(file.loadFileAsString(), "track name") == 1);
    CHECK(occurrences(file.loadFileAsString(), "track name 'Master', colour 0xFF716C63") == 1);
    CHECK(p->status().placement == static_cast<int>(Placement::Master));

    // A rename reaches the placement and the log once, however often FL repeats it.
    send("Probe gen", kFlDefault, 10);
    CHECK(p->status().placement == static_cast<int>(Placement::Track));
    CHECK(p->trackName() == "Probe gen");
    // A new colour alone is a change too; then the Master's name again; then no name or colour at all.
    send("Probe gen", kRed, 10);
    send("Master", kRed, 2);
    CHECK(p->status().placement == static_cast<int>(Placement::Master));
    send(std::nullopt, std::nullopt, 3);
    CHECK(p->status().placement == static_cast<int>(Placement::Unknown));
    CHECK(p->status().trackNameKnown == 0);

    const juce::String text = file.loadFileAsString();
    CHECK(occurrences(text, "track name") == 5);
    CHECK(occurrences(text, "track name 'Probe gen', colour 0xFF716C63") == 1);
    CHECK(occurrences(text, "track name 'Probe gen', colour 0xFFC83C28") == 1);
    CHECK(occurrences(text, "track name 'Master', colour 0xFFC83C28") == 1);
    CHECK(occurrences(text, "track name not given, colour not given") == 1);
}
#endif
