// The Deck's key analysis on its worker (PLAN T3.06; DESIGN 9.2, 9.3, 9.6, 9.7), label "deck": a dropped file's key,
// tuning and tempo helpers; a later file replacing the one under way; follow() on the Print panel's file; failures;
// an export capture fed from another thread, equal to the analysis of the same audio, never waiting for the worker
// and dropping what runs past the backlog; the destructor joining within a piece; the processor naming prints with
// the detected key unless a key is typed, and analysing a re-exported file again; and the window's lines for it.

#include "AnalysisService.h"
#include "DeckViewModel.h"
#include "Editor.h"
#include "PrintService.h"
#include "Processor.h"
#include "deck_test_support.h"

#include "../../../tests/core/analysis_test_signals.h"

#include "spool_core/Analysis.h"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <cmath>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter();

using namespace spool::deck;
namespace an = spool::analysis;
namespace keys = spool::keys;
namespace sig = spool::test::analysis;
namespace td = spool::test::deck;

namespace
{
    constexpr double kRate = 48000.0;
    const keys::Key kAMinor{9, keys::Mode::Minor};
    const keys::Key kEMajor{4, keys::Mode::Major};

    bool waitFor(const std::function<bool()>& condition, int timeoutMs)
    {
        const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
        while (std::chrono::steady_clock::now() < until)
        {
            if (condition())
                return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        return condition();
    }

    // A progression in `key`, `cents` off A4 = 440, `bars` bars at `bpm` (2 s bars at 120), as stereo.
    td::Channels progression(keys::Key key, double cents, int bars = 4, double bpm = 120.0, std::size_t frames = 0)
    {
        sig::ProgressionOptions o;
        o.cents = cents;
        o.bars = bars;
        o.bpm = bpm;
        o.harmonics = 4;
        auto x = sig::progression(kRate, key, o);
        if (frames > 0)
            x.resize(frames);
        return {x, x};
    }

    std::string name(const keys::Key& key)
    {
        return keys::keyName(key);
    }
}

TEST_CASE("analysis service: a dropped file's key and tuning and tempo helpers (9.3 and 9.6)", "[deck][analysis]")
{
    const juce::File dir = td::freshDirectory("analysis-file");
    // 4 bars of A minor at 140 BPM, 19 c sharp, cut to a whole-sample loop: 329,143 frames.
    const td::Channels loop = progression(kAMinor, 19.0, 4, 140.0, 329143);
    const juce::File wav = dir.getChildFile("loop 140bpm.wav");
    td::writeWav(wav, loop, kRate, spool::testaudio::SampleFormat::Float32);

    AnalysisService service;
    CHECK(service.fileResult().state == AnalysisService::FileResult::State::None);
    service.analyseFile(wav);
    CHECK(service.fileResult().state == AnalysisService::FileResult::State::Running);
    REQUIRE(service.waitUntilIdle(20000));
    const AnalysisService::FileResult r = service.fileResult();
    REQUIRE(r.state == AnalysisService::FileResult::State::Done);
    CHECK(r.file == wav);
    CHECK(r.sampleRate == 48000);
    CHECK(r.frames == 329143);
    REQUIRE(r.key.valid);
    CHECK(name(r.key.best.key) == "A min");
    CHECK(r.key.margin > 0.0);
    CHECK(r.key.tuning.applied);
    CHECK(std::abs(r.key.tuning.cents - 19.0) < 1.5);
    CHECK(std::abs(r.key.seconds - 329143.0 / kRate) < 1e-9);
    // 9.6: the name's token and the exact-loop rule; a plain WAV carries no tempo metadata.
    REQUIRE(r.fileNameBpm.has_value());
    CHECK(*r.fileNameBpm == 140.0);
    CHECK_FALSE(r.metadataBpm.has_value());
    REQUIRE_FALSE(r.loopTempos.empty());
    CHECK(r.loopTempos[0].bars == 4);
    CHECK(std::abs(r.loopTempos[0].bpm - 140.0) < 0.0005);

    // The same audio as FLAC gives the same key; the worker decodes every format the Print panel takes.
    const juce::File flac = dir.getChildFile("loop.flac");
    juce::FlacAudioFormat flacFormat;
    td::writeWithJuce(flacFormat, flac, loop, kRate, 24);
    service.analyseFile(flac);
    REQUIRE(service.waitUntilIdle(20000));
    const AnalysisService::FileResult f = service.fileResult();
    REQUIRE(f.state == AnalysisService::FileResult::State::Done);
    CHECK(name(f.key.best.key) == "A min");
    CHECK_FALSE(f.fileNameBpm.has_value());

    CHECK(service.keyFor(flac).has_value());
    CHECK_FALSE(service.keyFor(wav).has_value());  // the result is the latest file's
    CHECK(service.resultFor(wav).state == AnalysisService::FileResult::State::None);
}

TEST_CASE("analysis service: failures say why; silence has no key", "[deck][analysis]")
{
    const juce::File dir = td::freshDirectory("analysis-failures");
    AnalysisService service;

    service.analyseFile(dir.getChildFile("missing.wav"));
    REQUIRE(service.waitUntilIdle(10000));
    CHECK(service.fileResult().state == AnalysisService::FileResult::State::Failed);
    CHECK(service.fileResult().message == "the file does not exist");

    const juce::File text = dir.getChildFile("text.wav");
    REQUIRE(text.replaceWithText("this is not audio"));
    service.analyseFile(text);
    REQUIRE(service.waitUntilIdle(10000));
    CHECK(service.fileResult().state == AnalysisService::FileResult::State::Failed);
    CHECK(service.fileResult().message.contains("not a WAV"));
    CHECK_FALSE(service.keyFor(text).has_value());

    const juce::File silent = dir.getChildFile("silence.wav");
    td::writeWav(silent, {std::vector<float>(96000, 0.0f)}, kRate, spool::testaudio::SampleFormat::Int24);
    service.analyseFile(silent);
    REQUIRE(service.waitUntilIdle(10000));
    const AnalysisService::FileResult s = service.fileResult();
    CHECK(s.state == AnalysisService::FileResult::State::Done);
    CHECK_FALSE(s.key.valid);
    CHECK_FALSE(service.keyFor(silent).has_value());
}

#if SPOOL_TEST_FEATURES
TEST_CASE("analysis service: a later file replaces the one under way; follow() starts only on a new or changed file",
          "[deck][analysis]")
{
    const juce::File dir = td::freshDirectory("analysis-follow");
    const juce::File a = dir.getChildFile("a.wav");
    const juce::File b = dir.getChildFile("b.wav");
    td::writeWav(a, progression(kAMinor, 0.0), kRate, spool::testaudio::SampleFormat::Float32);
    td::writeWav(b, progression(kEMajor, 0.0), kRate, spool::testaudio::SampleFormat::Float32);

    AnalysisService service;
    // The worker held: both requests wait, and only the later one is analysed.
    service.holdWorkerForTest(true);
    service.analyseFile(a);
    const std::uint64_t first = service.fileResult().id;
    service.analyseFile(b);
    CHECK(service.fileResult().id > first);
    CHECK(service.fileResult().file == b);
    CHECK_FALSE(service.waitUntilIdle(50));
    service.holdWorkerForTest(false);
    REQUIRE(service.waitUntilIdle(20000));
    AnalysisService::FileResult r = service.fileResult();
    CHECK(r.file == b);
    REQUIRE(r.state == AnalysisService::FileResult::State::Done);
    CHECK(name(r.key.best.key) == "E maj");

    // follow(): the same unchanged file starts nothing; an empty file nothing; another file starts.
    CHECK_FALSE(service.follow(b));
    CHECK_FALSE(service.follow(juce::File()));
    const std::uint64_t changes = service.changeCount();
    CHECK(service.follow(a));
    REQUIRE(service.waitUntilIdle(20000));
    CHECK(service.changeCount() > changes);
    CHECK(name(service.fileResult().key.best.key) == "A min");
    CHECK_FALSE(service.follow(a));

    // The same file exported again (here: E major written over it, with a new time) is analysed again.
    td::writeWav(a, progression(kEMajor, 0.0), kRate, spool::testaudio::SampleFormat::Float32);
    REQUIRE(a.setLastModificationTime(juce::Time::getCurrentTime() + juce::RelativeTime::seconds(10.0)));
    CHECK(service.follow(a));
    REQUIRE(service.waitUntilIdle(20000));
    r = service.fileResult();
    CHECK(r.file == a);
    CHECK(name(r.key.best.key) == "E maj");
}

#if SPOOL_TEST_FEATURES
TEST_CASE("analysis service: a file's result that arrives after a later file was asked for is dropped", "[deck][analysis]")
{
    // The worker has analysed file a and is about to publish its key when the panel's file becomes b. a's result must
    // not take b's place: until b's own analysis is done, the state is b's and "analysing" (the window says so), and
    // resultFor(b) never reads a's key.
    const juce::File dir = td::freshDirectory("analysis-stale");
    const juce::File a = dir.getChildFile("a.wav");
    const juce::File b = dir.getChildFile("b.wav");
    td::writeWav(a, progression(kAMinor, 0.0), kRate, spool::testaudio::SampleFormat::Float32);
    td::writeWav(b, progression(kEMajor, 0.0), kRate, spool::testaudio::SampleFormat::Float32);

    AnalysisService service;
    service.pauseBeforeFilePublishForTest(true);
    service.analyseFile(a);
    REQUIRE(service.waitForFilePublishPauseForTest(20000));
    CHECK(service.fileResult().file == a);
    CHECK(service.filePublishesForTest() == 0);

    // b is asked for; the worker is held after it passes a's result on, so b's analysis waits.
    service.analyseFile(b);
    CHECK(service.fileResult().file == b);
    service.holdWorkerForTest(true);
    service.pauseBeforeFilePublishForTest(false);
    REQUIRE(waitFor([&] { return service.filePublishesForTest() == 1; }, 20000));
    AnalysisService::FileResult r = service.fileResult();
    CHECK(r.file == b);
    CHECK(r.state == AnalysisService::FileResult::State::Running);
    CHECK(service.resultFor(b).state == AnalysisService::FileResult::State::Running);
    CHECK(service.resultFor(a).state == AnalysisService::FileResult::State::None);
    CHECK_FALSE(service.keyFor(b).has_value());

    // Then b's own analysis.
    service.holdWorkerForTest(false);
    REQUIRE(service.waitUntilIdle(20000));
    r = service.fileResult();
    CHECK(r.file == b);
    REQUIRE(r.state == AnalysisService::FileResult::State::Done);
    CHECK(name(r.key.best.key) == "E maj");
    CHECK(service.filePublishesForTest() == 2);
}
#endif

TEST_CASE("analysis service: an export capture never waits for the worker and drops past the backlog (9.7)",
          "[deck][analysis]")
{
    AnalysisService service;
    // 70 s of A minor pushed in pieces of 4096 frames while the worker is held: every push returns (the writer's
    // thread is joined below while the worker still holds), the first 60 s are kept and the rest are dropped.
    const td::Channels piece2s = progression(kAMinor, 0.0, 1);  // one 2 s bar and its tail: 3 s
    service.holdWorkerForTest(true);
    const std::uint64_t id = service.beginCapture(kRate);
    REQUIRE(id != 0);
    const std::int64_t total = 70 * 48000;
    std::int64_t pushed = 0;
    std::thread writer([&] {
        std::int64_t at = 0;
        while (at < total)
        {
            const int n = static_cast<int>(std::min<std::int64_t>(4096, total - at));
            const std::size_t offset = static_cast<std::size_t>(at % (48000 * 2));
            const float* lr[2] = {piece2s[0].data() + offset, piece2s[1].data() + offset};
            service.pushCapture(lr, 2, n);
            at += n;
        }
        pushed = at;
    });
    writer.join();
    CHECK(pushed == total);
    AnalysisService::CaptureResult c = service.captureResult();
    CHECK(c.state == AnalysisService::CaptureResult::State::Running);
    CHECK(c.framesQueued + c.framesDropped == total);
    CHECK(c.framesQueued <= static_cast<std::int64_t>(AnalysisService::kCaptureBacklogSeconds * kRate));
    CHECK(c.framesQueued > static_cast<std::int64_t>(AnalysisService::kCaptureBacklogSeconds * kRate) - 4096);
    CHECK(c.framesDropped >= 10 * 48000);
    service.endCapture();
    CHECK_FALSE(service.waitForCapture(id, 50));  // still held
    service.holdWorkerForTest(false);
    REQUIRE(service.waitForCapture(id, 20000));
    c = service.captureResult();
    CHECK(c.state == AnalysisService::CaptureResult::State::Done);
    REQUIRE(c.key.valid);
    CHECK(name(c.key.best.key) == "A min");
    CHECK(std::abs(c.key.seconds - static_cast<double>(c.framesQueued) / kRate) < 1e-9);
}
#endif

TEST_CASE("analysis service: an export capture from the print writer's thread gives the key of that audio (9.7)",
          "[deck][analysis]")
{
    const td::Channels audio = progression(kAMinor, -19.0, 8);
    AnalysisService service;
    std::uint64_t id = 0;
    std::thread writer([&] {
        id = service.beginCapture(kRate);
        for (std::size_t at = 0; at < audio[0].size(); at += 512)
        {
            const int n = static_cast<int>(std::min<std::size_t>(512, audio[0].size() - at));
            const float* lr[2] = {audio[0].data() + at, audio[1].data() + at};
            service.pushCapture(lr, 2, n);
        }
        service.endCapture();
    });
    writer.join();
    REQUIRE(service.waitForCapture(id, 20000));
    const AnalysisService::CaptureResult c = service.captureResult();
    CHECK(c.id == id);
    CHECK(c.framesQueued == static_cast<std::int64_t>(audio[0].size()));
    CHECK(c.framesDropped == 0);
    REQUIRE(c.key.valid);
    CHECK(name(c.key.best.key) == "A min");
    CHECK(std::abs(c.key.tuning.cents + 19.0) < 1.5);

    // Exactly what the analysis of the same audio in one piece gives: the capture changes nothing but the pieces.
    an::KeyAnalyzer direct(kRate);
    const float* lr[2] = {audio[0].data(), audio[1].data()};
    direct.push(lr, 2, audio[0].size());
    const an::KeyResult d = direct.result();
    CHECK(c.key.chroma == d.chroma);
    CHECK(c.key.tuning.cents == d.tuning.cents);
    CHECK(c.key.margin == d.margin);

    // Pushes outside a capture are ignored; a cancelled capture gives no result; a new one replaces an open one.
    service.pushCapture(lr, 2, 512);
    CHECK(service.captureResult().framesQueued == c.framesQueued);
    const std::uint64_t cancelled = service.beginCapture(kRate);
    service.pushCapture(lr, 2, 48000);
    service.cancelCapture();
    CHECK(service.captureResult().state == AnalysisService::CaptureResult::State::None);
    CHECK_FALSE(service.waitForCapture(cancelled, 200));
    const std::uint64_t replaced = service.beginCapture(kRate);
    const std::uint64_t newer = service.beginCapture(kRate);
    CHECK(newer != replaced);
    service.pushCapture(lr, 2, static_cast<int>(audio[0].size()));
    service.endCapture();
    REQUIRE(service.waitForCapture(newer, 20000));
    CHECK(service.captureResult().id == newer);
    CHECK_FALSE(service.waitForCapture(replaced, 10));
}

TEST_CASE("analysis service: a capture and a file analysed side by side both come out right", "[deck][analysis]")
{
    const juce::File dir = td::freshDirectory("analysis-both");
    const juce::File file = dir.getChildFile("e major.wav");
    td::writeWav(file, progression(kEMajor, 0.0, 16), kRate, spool::testaudio::SampleFormat::Float32);
    const td::Channels audio = progression(kAMinor, 0.0, 4);

    AnalysisService service;
    service.analyseFile(file);
    const std::uint64_t id = service.beginCapture(kRate);
    for (std::size_t at = 0; at < audio[0].size(); at += 4096)
    {
        const int n = static_cast<int>(std::min<std::size_t>(4096, audio[0].size() - at));
        const float* lr[2] = {audio[0].data() + at, audio[1].data() + at};
        service.pushCapture(lr, 2, n);
    }
    service.endCapture();
    REQUIRE(service.waitForCapture(id, 20000));
    REQUIRE(service.waitUntilIdle(20000));
    CHECK(name(service.captureResult().key.best.key) == "A min");
    CHECK(name(service.fileResult().key.best.key) == "E maj");
}

TEST_CASE("analysis service: the destructor stops a file analysis within a piece and joins", "[deck][analysis]")
{
    const juce::File dir = td::freshDirectory("analysis-destroy");
    const juce::File file = dir.getChildFile("long.wav");
    td::writeWav(file, progression(kAMinor, 0.0, 60), kRate, spool::testaudio::SampleFormat::Int24);  // 121 s
    auto service = std::make_unique<AnalysisService>();
    service->analyseFile(file);
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    const auto start = std::chrono::steady_clock::now();
    service.reset();
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
    INFO(ms << " ms");
    CHECK(ms < 1000);
}

//==================================================================================================
// The processor (development builds: the timer by hand) and the window's lines

#if SPOOL_TEST_FEATURES
TEST_CASE("processor: the Print panel's file is analysed and names prints unless a key is typed (9.2 and 9.7)",
          "[deck][analysis][processor]")
{
    const juce::ScopedJuceInitialiser_GUI juceRuntime;
    const td::LogFolder logs("analysis-processor-logs");
    const juce::File dir = td::freshDirectory("analysis-processor");
    const juce::File source = dir.getChildFile("beat.wav");
    td::writeWav(source, progression(kAMinor, 19.0, 8), kRate, spool::testaudio::SampleFormat::Float32);

    std::unique_ptr<juce::AudioProcessor> created(createPluginFilter());
    auto* p = dynamic_cast<Processor*>(created.get());
    REQUIRE(p != nullptr);
    CHECK(p->printAnalysis().state == AnalysisService::FileResult::State::None);

    // Loading the file into the Print panel: the timer sees it and the worker analyses it.
    p->printService().loadSource(source);
    REQUIRE(waitFor([&] {
        p->runTimerForTest();
        return p->printAnalysis().state == AnalysisService::FileResult::State::Done;
    }, 20000));
    const AnalysisService::FileResult r = p->printAnalysis();
    REQUIRE(r.key.valid);
    CHECK(name(r.key.best.key) == "A min");

    // The window's view carries it (in either notation: the editor reads the user's choice from settings.json).
    {
        std::unique_ptr<juce::AudioProcessorEditor> owned(p->createEditor());
        auto* editor = dynamic_cast<Editor*>(owned.get());
        REQUIRE(editor != nullptr);
        editor->refresh();
        const std::string& line = editor->currentView().printKey;
        INFO(line);
        CHECK((line.rfind("key A min (8A) +", 0) == 0 || line.rfind("key 8A (A min) +", 0) == 0));
        CHECK(editor->currentView().printKeyNote == "it names the prints while no key is typed");
        p->editorBeingDeleted(owned.get());
        owned.reset();
    }

    // No key typed: the detected key and its tuning go into the request, so into the print's name.
    p->setSpeedCents(100.0);
    PrintService::PrintRequest request = p->makePrintRequest();
    REQUIRE(request.sourceKey.has_value());
    CHECK(name(*request.sourceKey) == "A min");
    CHECK(std::abs(request.tuningCents - 19.0) < 1.5);
    CHECK(request.tuningCents == r.key.tuning.appliedCents());

    // The print itself, through a Print service of its own (settings in the build tree): A min 19 c sharp at
    // +100 c sounds Bb min +19 c, and the name says Bbm 3A.
    PrintService::Config config;
    config.settingsFile = dir.getChildFile("settings.json");
    config.settingsMutexName = "Local\\Spool.Settings.analysis-test";
    PrintService printer(config);
    REQUIRE(printer.setFormatChoice({spool::print::SampleFormat::Float32, spool::print::OversRule::Float}));
    printer.loadSource(source);
    REQUIRE(printer.waitUntilIdle(20000));
    request.folder = dir.getChildFile("prints");
    request.project = "beat";
    REQUIRE(printer.print(request).status == PrintService::StartStatus::Started);
    REQUIRE(printer.waitUntilIdle(60000));
    const auto results = printer.results();
    REQUIRE(results.size() == 1);
    REQUIRE(results[0].status == PrintService::PrintResult::Status::Done);
    INFO(results[0].file.getFileName());
    CHECK(results[0].file.getFileName().contains("+100c Bbm 3A]"));

    // A typed key wins, with its own tuning.
    juce::var patch(new juce::DynamicObject());
    patch.getDynamicObject()->setProperty("key", "E min");
    patch.getDynamicObject()->setProperty("tuningCents", 0.0);
    REQUIRE(p->applySettings(patch));
    request = p->makePrintRequest();
    REQUIRE(request.sourceKey.has_value());
    CHECK(name(*request.sourceKey) == "E min");
    CHECK(request.tuningCents == 0.0);

    // With the typed key cleared, the detected one names prints again.
    juce::var clear(new juce::DynamicObject());
    clear.getDynamicObject()->setProperty("key", "");
    REQUIRE(p->applySettings(clear));
    CHECK(name(*p->makePrintRequest().sourceKey) == "A min");

    // The same file exported again with another key and dropped again: analysed again.
    td::writeWav(source, progression(kEMajor, 0.0, 8), kRate, spool::testaudio::SampleFormat::Float32);
    REQUIRE(source.setLastModificationTime(juce::Time::getCurrentTime() + juce::RelativeTime::seconds(10.0)));
    p->printService().loadSource(source);
    REQUIRE(waitFor([&] {
        p->runTimerForTest();
        const auto now = p->printAnalysis();
        return now.state == AnalysisService::FileResult::State::Done && now.id != r.id;
    }, 20000));
    CHECK(name(*p->makePrintRequest().sourceKey) == "E maj");
    REQUIRE(p->printService().waitUntilIdle(20000));

    // Exported over again and not dropped again (FL writes the same path): the old key never names a print of the new
    // audio, and the timer's look at the panel's file about once a second (30 calls) has it analysed again.
    const AnalysisService::FileResult eMajor = p->printAnalysis();
    p->runTimerForTest();  // the timer has seen the Print service's last change (the load just finished)
    REQUIRE(p->printAnalysis().id == eMajor.id);
    td::writeWav(source, progression(kAMinor, 0.0, 8), kRate, spool::testaudio::SampleFormat::Float32);
    REQUIRE(source.setLastModificationTime(juce::Time::getCurrentTime() + juce::RelativeTime::seconds(20.0)));
    CHECK(p->printAnalysis().id == eMajor.id);
    CHECK_FALSE(p->makePrintRequest().sourceKey.has_value());
    REQUIRE(waitFor([&] {
        p->runTimerForTest();
        const auto now = p->printAnalysis();
        return now.state == AnalysisService::FileResult::State::Done && now.id != eMajor.id;
    }, 20000));
    CHECK(name(*p->makePrintRequest().sourceKey) == "A min");
    REQUIRE(p->printService().waitUntilIdle(20000));
}
#endif

TEST_CASE("view: the Print panel's lines for the analysis of its file", "[deck][analysis][view]")
{
    view::Inputs in;
    in.settings.sourceBpm = 140.0;
    CHECK(view::makeView(in).printKey.empty());
    CHECK(view::makeView(in).printTempos.empty());

    in.printAnalysis.state = AnalysisService::FileResult::State::Running;
    CHECK(view::makeView(in).printKey == "key: analysing ...");

    in.printAnalysis.state = AnalysisService::FileResult::State::Failed;
    in.printAnalysis.message = "the file could not be decoded at frame 65536";
    view::View v = view::makeView(in);
    CHECK(v.printKey == "key: the file could not be decoded at frame 65536");
    CHECK(v.printKeyTone == view::Tone::Warning);

    // Done: the key with its tuning, margin and runner-up; the tempo suggestions in 9.6's order.
    in.printAnalysis.state = AnalysisService::FileResult::State::Done;
    in.printAnalysis.key.valid = true;
    in.printAnalysis.key.best = {kAMinor, 0.86};
    in.printAnalysis.key.second = {keys::Key{0, keys::Mode::Major}, 0.796};
    in.printAnalysis.key.margin = 0.064;
    in.printAnalysis.key.tuning = {19.44, 0.97, true};
    in.printAnalysis.fileNameBpm = 140.0;
    in.printAnalysis.loopTempos = {{4, 16, 140.0004}, {3, 12, 105.0003}, {5, 20, 175.0004}};
    v = view::makeView(in);
    CHECK(v.printKey == "key A min (8A) +19.4 c, margin 0.064 over C maj (8B), A4 = 445.0");
    CHECK(v.printKeyTone == view::Tone::Normal);
    CHECK(v.printKeyNote == "it names the prints while no key is typed");
    CHECK(v.printTempos == "BPM 140.000 (Deck, file name, 4 bars), 105.000 (3 bars), 175.000 (5 bars)");

    // Camelot first, as the window's notation says; an assumed tuning reads 440.
    in.window.notation = keys::Notation::CamelotFirst;
    in.printAnalysis.key.tuning = {4.0, 0.9, false};
    v = view::makeView(in);
    CHECK(v.printKey == "key 8A (A min), margin 0.064 over 8B (C maj), A4 = 440 (assumed)");

    // A typed key names the prints.
    in.window.notation = keys::Notation::NoteNames;
    in.settings.key = "E min";
    CHECK(view::makeView(in).printKeyNote == "the typed key E min (9A) names the prints");

    // The Deck's BPM from the host when SOURCE is not typed; metadata after it.
    in.settings.sourceBpm.reset();
    in.status.block.hostTempoValid = 1;
    in.status.block.hostBpm = 125.0;
    in.printAnalysis.metadataBpm = 128.0;
    in.printAnalysis.fileNameBpm.reset();
    in.printAnalysis.loopTempos.clear();
    CHECK(view::makeView(in).printTempos == "BPM 125.000 (Deck), 128.000 (tag)");

    // Nothing found.
    in.printAnalysis.key.valid = false;
    v = view::makeView(in);
    CHECK(v.printKey == "key: not found (too little pitched material)");
    CHECK(v.printKeyNote.empty());
}

TEST_CASE("view: LOCK puts the detected key and its tuning into the state (9.2)", "[deck][analysis][view]")
{
    view::Inputs in;
    view::Edit e = view::lockDetectedKey(in);
    CHECK_FALSE(e.problem.empty());
    CHECK_FALSE(e.hasSetting("key"));

    in.printAnalysis.state = AnalysisService::FileResult::State::Done;
    in.printAnalysis.key.valid = true;
    in.printAnalysis.key.best = {keys::Key{10, keys::Mode::Minor}, 0.9};
    in.printAnalysis.key.tuning = {19.4449, 0.95, true};
    e = view::lockDetectedKey(in);
    CHECK(e.problem.empty());
    CHECK(e.setting("key").toString() == "Bb min");
    CHECK(static_cast<double>(e.setting("tuningCents")) == 19.44);
    CHECK(e.hint == "key locked: Bb min (3A) +19.44 c");

    // A tuning that is not applied locks as 0.
    in.printAnalysis.key.tuning = {6.0, 0.95, false};
    e = view::lockDetectedKey(in);
    CHECK(static_cast<double>(e.setting("tuningCents")) == 0.0);
    CHECK(e.hint == "key locked: Bb min (3A)");

    // The edit is one the processor takes: the key is then typed.
    DeckSettings applied = in.settings;
    juce::StringArray problems;
    REQUIRE(applied.apply(e.settings, &problems));
    CHECK(problems.isEmpty());
    CHECK(applied.key == "Bb min");
}
