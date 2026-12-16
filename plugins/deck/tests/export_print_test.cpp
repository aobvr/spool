// The Deck's export print, the sidecar of an armed MASTER-role render (T3.05; DESIGN 6.8.3, 6.8.5, 13.4 #10 and #12 at
// the service level), driven in-process: this thread plays the audio thread, calling PrintService's capture as the
// processor does (beginCapture, pushCapture per block with its transport, endCapture), and the capture writer is the
// service's own thread.
//   - the print is spool_core's resample of the captured frames after the head, bit for bit, with the exact length;
//   - the head (step 5): the input presentation latency first, else the first playing block whose PPQ reaches the
//     render's start within a small tolerance (FL's L - 429 stopped blocks, then its early playing flag at a negative
//     PPQ), else none, with the note;
//   - back-pressure (step 3): a writer slower than the render makes the render wait, and no frame is lost;
//   - the end (step 6): a 3 s pause gives a provisional print that is written again, longer, when frames come again;
//     a jump in the PPQ makes PRINT INCOMPLETE; a render under 10 s is skipped and writes nothing;
//   - the 24-bit rule from the whole print, the speed's move, the detected key in the name, the reasons for no print;
//   - shutdown (13.4 #12) finishes the print being written, and the project name from FL's window title (6.8.5, M28).
// Every test points the service at its own settings file and mutex name, so the user's settings are never read.

#include "deck_test_support.h"

#include "AnalysisService.h"
#include "PrintService.h"

#include "../../../tests/core/analysis_test_signals.h"

#include "spool_core/KeyMath.h"
#include "spool_core/PrintNames.h"
#include "spool_core/Units.h"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include <chrono>
#include <cmath>
#include <memory>
#include <thread>

using spool::deck::AnalysisService;
using spool::deck::PrintService;
using namespace spool;
using namespace spool::test::deck;

namespace
{
    using Export = PrintService::ExportResult;
    constexpr double kFs = 48000.0;
    constexpr double kBpm = 140.0;
    const double kUp = units::centsFromRatio(15.0 / 14.0);   // +119.44 c
    const double kDown = units::centsFromRatio(14.0 / 15.0); // -119.44 c

    PrintService::Config configIn(const juce::File& dir, AnalysisService* analysis = nullptr)
    {
        PrintService::Config config;
        config.settingsFile = dir.getChildFile("settings").getChildFile("settings.json");
        config.settingsMutexName = "Local\\Spool.Settings.export-" + juce::String((int) GetCurrentProcessId()) + "-" + dir.getFileName();
        config.analysis = analysis;
        return config;
    }

    // How a render arrives, as FL sends it (M7, M20): `stopped` frames of stopped blocks at the start's PPQ (L - 429
    // behind a latent plugin), `early` frames playing before the start at a negative PPQ (429: FL's playing flag two
    // ticks early), then the song, in blocks of `block` frames cut at those edges. `startPpq` is the render's start.
    struct Render
    {
        std::int64_t stopped = 0;
        std::int64_t early = 0;
        int block = 512;
        double startPpq = 0.0;
        bool hasPpq = true;
        double speedCents = 0.0;
        std::int64_t presentationLatency = -1;
        // A jump: from capture frame `jumpAt` on the PPQ runs `jumpBeats` ahead.
        std::int64_t jumpAt = -1;
        double jumpBeats = 0.0;
        // The PPQ the start block reports (FL read -8.6e-15 and -9.3e-13 at the true start, M7).
        double startError = 0.0;
        // Whether a block starts at the musical start (FL's blocks do: one tick each); false puts it inside a block.
        bool cutAtStart = true;
    };

    constexpr double beatsPerSample() { return kBpm / 60.0 / kFs; }

    // The block edges of a render of `total` frames.
    std::vector<std::int64_t> edges(const Render& r, std::int64_t total)
    {
        std::vector<std::int64_t> e{0};
        for (std::int64_t at = 0; at < total;)
        {
            std::int64_t next = at + r.block;
            for (const std::int64_t cut : {r.stopped, r.cutAtStart ? r.stopped + r.early : -1, r.jumpAt})
                if (cut > at && cut < next)
                    next = cut;
            at = std::min(next, total);
            e.push_back(at);
        }
        return e;
    }

    PrintService::CaptureBlock blockAt(const Render& r, std::int64_t first, int frames)
    {
        PrintService::CaptureBlock b;
        b.frames = frames;
        b.playing = first >= r.stopped;
        b.hasPpq = r.hasPpq;
        b.bpm = kBpm;
        const std::int64_t musical = first - r.stopped - r.early;
        b.ppq = b.playing ? r.startPpq + static_cast<double>(musical) * beatsPerSample() : r.startPpq;
        if (b.playing && musical == 0)
            b.ppq = r.startPpq + r.startError;
        if (r.jumpAt >= 0 && first >= r.jumpAt)
            b.ppq += r.jumpBeats;
        return b;
    }

    // Plays the audio thread for frames [from, to) of `input`.
    void push(PrintService& service, const Render& r, const Channels& input, std::int64_t from, std::int64_t to)
    {
        const auto e = edges(r, static_cast<std::int64_t>(input[0].size()));
        for (std::size_t i = 1; i < e.size(); ++i)
        {
            const std::int64_t first = e[i - 1];
            if (first < from || first >= to)
                continue;
            const int frames = static_cast<int>(e[i] - first);
            const float* channels[2] = {input[0].data() + first, input[input.size() - 1].data() + first};
            service.pushCapture(channels, blockAt(r, first, frames));
        }
    }

    PrintService::CaptureStart startOf(const Render& r, int channels = 2)
    {
        PrintService::CaptureStart s;
        s.sampleRate = kFs;
        s.channels = channels;
        s.speedCents = r.speedCents;
        s.hostBpm = kBpm;
        s.presentationLatency = r.presentationLatency;
        s.render = 1;
        return s;
    }

    PrintService::ExportSetup setupIn(const juce::File& prints, const char* project = "export test")
    {
        PrintService::ExportSetup s;
        s.project = project;
        s.folder = prints;
        return s;
    }

    // A whole render: prepare, begin, every block, end, and the writer's print.
    Export render(PrintService& service, const Render& r, const Channels& input)
    {
        service.prepareCapture(kFs, true);
        REQUIRE(service.beginCapture(startOf(r, static_cast<int>(input.size()))));
        push(service, r, input, 0, static_cast<std::int64_t>(input[0].size()));
        service.endCapture();
        REQUIRE(service.waitForCaptureIdle(120000));
        return service.exportResult();
    }

    // The frames from `from` on.
    Channels from(const Channels& input, std::int64_t first)
    {
        Channels out;
        for (const auto& c : input)
            out.emplace_back(c.begin() + first, c.end());
        return out;
    }

    // The print holds exactly the resample of `source` (float32), or its 24-bit codes at `gain`.
    void checkPrint(const juce::File& file, const Channels& source, double cents, spool::print::SampleFormat format, double gain = 1.0)
    {
        INFO(file.getFullPathName());
        REQUIRE(file.existsAsFile());
        const auto wav = readWav(file);
        CHECK(wav.headerComplete);
        CHECK(wav.audio.sampleRate == kFs);
        const Channels expected = resample(source, units::ratioFromCents(cents));
        REQUIRE(wav.audio.channelCount() == expected.size());
        REQUIRE(static_cast<std::int64_t>(wav.audio.frames())
                == spool::print::outputFrames(static_cast<std::int64_t>(source[0].size()), units::ratioFromCents(cents)));
        REQUIRE(wav.audio.frames() == expected[0].size());
        std::size_t mismatches = 0;
        for (std::size_t c = 0; c < expected.size(); ++c)
            for (std::size_t n = 0; n < expected[c].size(); ++n)
            {
                const double want = format == spool::print::SampleFormat::Int24 ? int24Value(expected[c][n], gain)
                                                                                : static_cast<double>(expected[c][n]);
                if (wav.audio.channels[c][n] != want)
                    ++mismatches;
            }
        CHECK(mismatches == 0);
    }

    std::vector<juce::File> wavsIn(const juce::File& folder)
    {
        std::vector<juce::File> found;
        for (const auto& f : filesIn(folder))
            if (f.hasFileExtension("wav"))
                found.push_back(f);
        return found;
    }

    Channels stereoNoise(std::size_t frames, double amplitude, std::uint64_t seed)
    {
        return {noise(frames, amplitude, seed), noise(frames, amplitude, seed + 1)};
    }

#if defined(_WIN32)
    // A window of FL's main window class, with a title, owned by this thread, for the title tests (M28).
    class FlMainWindow
    {
    public:
        explicit FlMainWindow(const wchar_t* title)
        {
            WNDCLASSW c{};
            c.lpfnWndProc = DefWindowProcW;
            c.hInstance = GetModuleHandleW(nullptr);
            c.lpszClassName = L"TFruityLoopsMainForm";
            RegisterClassW(&c);  // fails harmlessly when a test made it already
            window = CreateWindowExW(0, L"TFruityLoopsMainForm", title, WS_OVERLAPPEDWINDOW, 0, 0, 100, 100, nullptr, nullptr,
                                     GetModuleHandleW(nullptr), nullptr);
        }

        ~FlMainWindow()
        {
            if (window != nullptr)
                DestroyWindow(window);
        }

        FlMainWindow(const FlMainWindow&) = delete;
        FlMainWindow& operator=(const FlMainWindow&) = delete;

        void setTitle(const wchar_t* title) { SetWindowTextW(window, title); }

        HWND window = nullptr;
    };
#endif
}

TEST_CASE("Export print: the head by the presentation latency; the exact resample at its exact length", "[print-service][export]")
{
    const juce::File dir = freshDirectory("export-latency");
    const juce::File prints = dir.getChildFile("prints");
    PrintService service(configIn(dir));
    REQUIRE(service.setFormatChoice({spool::print::SampleFormat::Float32, spool::print::OversRule::Trim}));
    service.setExportSetup(setupIn(prints));

    // Behind a latent plugin of 1 s: FL's input presentation latency is L = 48,000, the frames before the song (M7).
    Render r;
    r.stopped = 48000 - 429;
    r.early = 429;
    r.presentationLatency = 48000;
    r.speedCents = kUp;
    const Channels input = stereoNoise(48000 * 12, 0.5, 501);
    const Export e = render(service, r, input);
    INFO(e.message);
    REQUIRE(e.status == Export::Status::Done);
    CHECK(e.head == PrintService::HeadSource::PresentationLatency);
    CHECK(e.headFrames == 48000);
    CHECK(e.sourceFrames == 48000 * 11);
    CHECK(e.frames == spool::print::outputFrames(48000 * 11, 15.0 / 14.0));
    CHECK(e.format == spool::print::SampleFormat::Float32);
    CHECK(e.missingFrames == 0);
    CHECK(e.droppedFrames == 0);
    CHECK_FALSE(e.provisional);
    CHECK(e.notes.isEmpty());
    checkPrint(e.file, from(input, 48000), kUp, spool::print::SampleFormat::Float32);
    // Named as in 6.8.5, in <folder>\<project>, and nothing else left there: no partial.
    CHECK(e.file.getParentDirectory() == prints.getChildFile("export test"));
    CHECK(e.file.getFileName().startsWith("export test "));
    CHECK(e.file.getFileName().endsWith(" [140-150bpm +119c].wav"));
    CHECK(filesIn(prints.getChildFile("export test")).size() == 1);
    CHECK(PrintService::partialPrints(prints.getChildFile("export test")).empty());
}

TEST_CASE("Export print: the head by the PPQ when no presentation latency came", "[print-service][export]")
{
    const juce::File dir = freshDirectory("export-ppq");
    const juce::File prints = dir.getChildFile("prints");
    PrintService service(configIn(dir));
    REQUIRE(service.setFormatChoice({spool::print::SampleFormat::Float32, spool::print::OversRule::Trim}));
    service.setExportSetup(setupIn(prints));
    const Channels input = stereoNoise(48000 * 11, 0.5, 502);

    SECTION("FL's way: stopped blocks at the start, the playing flag 429 samples early, the start a hair below 0")
    {
        // FL's blocks are 214 or 215 samples (one tick); at the true start its PPQ read -8.6e-15 (M7), so a strict
        // PPQ >= 0 would take the next block, 214 samples late.
        Render r;
        r.block = 214;
        r.stopped = 12000 - 429;
        r.early = 429;
        r.speedCents = kDown;
        r.startError = -8.6e-15;
        const Export e = render(service, r, input);
        REQUIRE(e.status == Export::Status::Done);
        CHECK(e.head == PrintService::HeadSource::Ppq);
        CHECK(e.headFrames == 12000);
        checkPrint(e.file, from(input, 12000), kDown, spool::print::SampleFormat::Float32);
    }

    SECTION("no stopped blocks: a first block playing at a negative PPQ is before the song's start at 0")
    {
        // A latency of exactly two ticks: FL's first block already plays, at PPQ -0.0209 (M20).
        Render r;
        r.block = 214;
        r.early = 429;
        r.speedCents = kUp;
        const Export e = render(service, r, input);
        REQUIRE(e.status == Export::Status::Done);
        CHECK(e.head == PrintService::HeadSource::Ppq);
        CHECK(e.headFrames == 429);
        checkPrint(e.file, from(input, 429), kUp, spool::print::SampleFormat::Float32);
    }

    SECTION("a start inside a block: the first sample whose PPQ reaches it")
    {
        Render r;
        r.block = 512;
        r.startPpq = 16.0;  // a render from bar 5
        // Stopped for 1000 frames, then playing from 777 samples before the start: the start is inside a block.
        r.stopped = 1000;
        r.early = 777;
        r.cutAtStart = false;
        r.speedCents = kUp;
        const Export e = render(service, r, input);
        REQUIRE(e.status == Export::Status::Done);
        CHECK(e.head == PrintService::HeadSource::Ppq);
        CHECK(e.headFrames == 1777);
        checkPrint(e.file, from(input, 1777), kUp, spool::print::SampleFormat::Float32);
    }

    SECTION("no PPQ at all: no trim, with the note")
    {
        Render r;
        r.hasPpq = false;
        r.stopped = 3000;
        r.speedCents = kUp;
        const Export e = render(service, r, input);
        REQUIRE(e.status == Export::Status::Done);
        CHECK(e.head == PrintService::HeadSource::None);
        CHECK(e.headFrames == 0);
        CHECK(e.notes.contains("head not trimmed: 3000 samples before the transport played"));
        checkPrint(e.file, input, kUp, spool::print::SampleFormat::Float32);
    }
}

TEST_CASE("Export print: a render shorter than 10 s is skipped and writes nothing", "[print-service][export]")
{
    const juce::File dir = freshDirectory("export-short");
    const juce::File prints = dir.getChildFile("prints");
    PrintService service(configIn(dir));
    REQUIRE(service.setFormatChoice({spool::print::SampleFormat::Float32, spool::print::OversRule::Trim}));
    service.setExportSetup(setupIn(prints));
    Render r;
    r.speedCents = kUp;
    r.presentationLatency = 4800;
    // 10 s of frames, 0.1 s of them before the start: 9.9 s of render.
    const Export e = render(service, r, stereoNoise(480000, 0.5, 503));
    CHECK(e.status == Export::Status::Skipped);
    CHECK(e.message == "short render skipped");
    CHECK_FALSE(prints.exists());

    // 10 s after the head is printed.
    const Export ten = render(service, r, stereoNoise(484800, 0.5, 504));
    CHECK(ten.status == Export::Status::Done);
    CHECK(ten.sourceFrames == 480000);
}

#if SPOOL_TEST_FEATURES
// The writer is slowed by a development builds' hook.
TEST_CASE("Export print: a writer slower than the render makes the render wait, and no frame is lost", "[print-service][export]")
{
    const juce::File dir = freshDirectory("export-backpressure");
    const juce::File prints = dir.getChildFile("prints");
    PrintService service(configIn(dir));
    REQUIRE(service.setFormatChoice({spool::print::SampleFormat::Float32, spool::print::OversRule::Trim}));
    service.setExportSetup(setupIn(prints));
    // The writer sleeps 20 ms after each piece it takes: far slower than this thread pushes 30 s.
    service.slowCaptureWriterForTest(20);
    Render r;
    r.speedCents = kDown;
    r.presentationLatency = 0;
    const Channels input = stereoNoise(48000 * 30, 0.5, 505);
    const Export e = render(service, r, input);
    REQUIRE(e.status == Export::Status::Done);
    CHECK(service.captureWaitsForTest() > 0);
    CHECK(e.droppedFrames == 0);
    CHECK(e.sourceFrames == 48000 * 30);
    checkPrint(e.file, input, kDown, spool::print::SampleFormat::Float32);
}

// The writer is held by a development builds' hook.
TEST_CASE("Export print: shutdown right after the render's end still drains what the FIFO holds", "[print-service][export]")
{
    // 13.4 #12: the Deck destroyed just after a render finishes the print with every frame pushed. The writer is held
    // between two rounds while the render's last 4,800 frames go into the FIFO; the end and shutdown() follow back to
    // back, so the round that frees the writer sees both at once, and must still take those frames before it finishes.
    const juce::File dir = freshDirectory("export-shutdown-drain");
    const juce::File prints = dir.getChildFile("prints");
    PrintService service(configIn(dir));
    REQUIRE(service.setFormatChoice({spool::print::SampleFormat::Float32, spool::print::OversRule::Trim}));
    service.setExportSetup(setupIn(prints));
    Render r;
    r.speedCents = kDown;
    r.presentationLatency = 0;
    const Channels input = stereoNoise(48000 * 12, 0.5, 508);
    const auto total = static_cast<std::int64_t>(input[0].size());
    constexpr std::int64_t kTail = 4800;
    service.prepareCapture(kFs, true);
    REQUIRE(service.beginCapture(startOf(r)));
    push(service, r, input, 0, total - kTail);
    service.holdCaptureWriterForTest(true);
    REQUIRE(service.waitForCaptureWriterHeldForTest(10000));
    push(service, r, input, total - kTail, total);
    service.endCapture();
    service.shutdown();
    const Export e = service.exportResult();
    REQUIRE(e.status == Export::Status::Done);
    CHECK_FALSE(e.provisional);
    CHECK(e.droppedFrames == 0);
    CHECK(e.sourceFrames == total);
    checkPrint(e.file, input, kDown, spool::print::SampleFormat::Float32);
}
#endif

TEST_CASE("Export print: a jump in the PPQ makes PRINT INCOMPLETE", "[print-service][export]")
{
    const juce::File dir = freshDirectory("export-jump");
    const juce::File prints = dir.getChildFile("prints");
    PrintService service(configIn(dir));
    REQUIRE(service.setFormatChoice({spool::print::SampleFormat::Float32, spool::print::OversRule::Trim}));
    service.setExportSetup(setupIn(prints));
    Render r;
    r.speedCents = kUp;
    r.presentationLatency = 0;
    // At 8 bars (32 beats: 658,286 samples at 140) the host's PPQ runs one bar (4 beats, 82,286 samples) ahead.
    r.jumpAt = 658286;
    r.jumpBeats = 4.0;
    const Export e = render(service, r, stereoNoise(48000 * 20, 0.5, 506));
    CHECK(e.status == Export::Status::Incomplete);
    CHECK(e.missingFrames == 82286);
    CHECK(e.message == "PRINT INCOMPLETE: 1.71 s missing at bar 9 (a jump in the PPQ)");
    // The print is still written, complete as a file.
    CHECK(e.file.existsAsFile());
    CHECK(readWav(e.file).headerComplete);
}

TEST_CASE("Export print: a pause gives a provisional print, written again when the render goes on", "[print-service][export]")
{
    const juce::File dir = freshDirectory("export-pause");
    const juce::File prints = dir.getChildFile("prints");
    const juce::File folder = prints.getChildFile("export test");
    PrintService service(configIn(dir));
    REQUIRE(service.setFormatChoice({spool::print::SampleFormat::Float32, spool::print::OversRule::Trim}));
    service.setExportSetup(setupIn(prints));
    Render r;
    r.speedCents = kUp;
    r.presentationLatency = 0;
    const Channels input = stereoNoise(48000 * 15, 0.5, 507);
    service.prepareCapture(kFs, true);
    REQUIRE(service.beginCapture(startOf(r)));
    push(service, r, input, 0, 48000 * 12);

    // 3 s without calls: the capture goes on, and after 2 s the print so far is there, complete as a file.
    std::this_thread::sleep_for(std::chrono::milliseconds(3000));
    const Export paused = service.exportResult();
    CHECK(paused.status == Export::Status::Capturing);
    REQUIRE(paused.provisional);
    CHECK(paused.frames == spool::print::outputFrames(48000 * 12, 15.0 / 14.0));
    checkPrint(paused.file, from(Channels{std::vector<float>(input[0].begin(), input[0].begin() + 48000 * 12),
                                          std::vector<float>(input[1].begin(), input[1].begin() + 48000 * 12)},
                                 0),
               kUp, spool::print::SampleFormat::Float32);

    // The render goes on: the provisional print gives way, and the print is written again, whole.
    push(service, r, input, 48000 * 12, 48000 * 15);
    service.endCapture();
    REQUIRE(service.waitForCaptureIdle(60000));
    const Export e = service.exportResult();
    REQUIRE(e.status == Export::Status::Done);
    CHECK_FALSE(e.provisional);
    CHECK(e.frames == spool::print::outputFrames(48000 * 15, 15.0 / 14.0));
    checkPrint(e.file, input, kUp, spool::print::SampleFormat::Float32);
    CHECK(wavsIn(folder).size() == 1);
    CHECK(PrintService::partialPrints(folder).empty());
}

TEST_CASE("Export print: a pause at the very end keeps the provisional print as the print", "[print-service][export]")
{
    const juce::File dir = freshDirectory("export-pause-end");
    const juce::File prints = dir.getChildFile("prints");
    PrintService service(configIn(dir));
    REQUIRE(service.setFormatChoice({spool::print::SampleFormat::Float32, spool::print::OversRule::Trim}));
    service.setExportSetup(setupIn(prints));
    Render r;
    r.speedCents = kUp;
    r.presentationLatency = 0;
    const Channels input = stereoNoise(48000 * 11, 0.5, 508);
    service.prepareCapture(kFs, true);
    REQUIRE(service.beginCapture(startOf(r)));
    push(service, r, input, 0, 48000 * 11);
    std::this_thread::sleep_for(std::chrono::milliseconds(3000));
    REQUIRE(service.exportResult().provisional);
    const juce::File provisional = service.exportResult().file;
    service.endCapture();
    REQUIRE(service.waitForCaptureIdle(60000));
    const Export e = service.exportResult();
    REQUIRE(e.status == Export::Status::Done);
    CHECK_FALSE(e.provisional);
    CHECK(e.file == provisional);
    checkPrint(e.file, input, kUp, spool::print::SampleFormat::Float32);
    CHECK(wavsIn(prints.getChildFile("export test")).size() == 1);
}

TEST_CASE("Export print: 24-bit by the user's rule, decided from the whole print", "[print-service][export]")
{
    const juce::File dir = freshDirectory("export-24bit");
    const juce::File prints = dir.getChildFile("prints");
    PrintService service(configIn(dir));
    service.setExportSetup(setupIn(prints));
    Render r;
    r.speedCents = kUp;
    r.presentationLatency = 0;
    // A master that ends in a clipper, with one over late in the render: the rule needs the whole print.
    Channels hot = stereoNoise(48000 * 11, 0.9, 509);
    hot[0][48000 * 10] = 1.25f;

    SECTION("trim by the overshoot, stated in the name")
    {
        REQUIRE(service.setFormatChoice({spool::print::SampleFormat::Int24, spool::print::OversRule::Trim}));
        const Export e = render(service, r, hot);
        REQUIRE(e.status == Export::Status::Done);
        CHECK(e.format == spool::print::SampleFormat::Int24);
        REQUIRE(e.trimTenthsDb > 0);
        CHECK(e.file.getFileName().contains("[24b -" + juce::String(e.trimTenthsDb / 10) + "." + juce::String(e.trimTenthsDb % 10) + "dB]"));
        CHECK(e.notes.joinIntoString("; ").contains("24-bit would clip by"));
        checkPrint(e.file, hot, kUp, spool::print::SampleFormat::Int24, std::pow(10.0, -e.trimTenthsDb / 200.0));
    }

    SECTION("write 32-bit float instead")
    {
        REQUIRE(service.setFormatChoice({spool::print::SampleFormat::Int24, spool::print::OversRule::Float}));
        const Export e = render(service, r, hot);
        REQUIRE(e.status == Export::Status::Done);
        CHECK(e.format == spool::print::SampleFormat::Float32);
        CHECK(e.trimTenthsDb == 0);
        checkPrint(e.file, hot, kUp, spool::print::SampleFormat::Float32);
    }

    SECTION("not chosen yet: 32-bit float, and the tile says so")
    {
        const Export e = render(service, r, stereoNoise(48000 * 11, 0.25, 510));
        REQUIRE(e.status == Export::Status::Done);
        CHECK(e.format == spool::print::SampleFormat::Float32);
        CHECK(e.notes.contains("the print format was not chosen yet: written as 32-bit float"));
    }
}

TEST_CASE("Export print: the speed's move is on the tile, the print at the start's speed", "[print-service][export]")
{
    const juce::File dir = freshDirectory("export-moved");
    PrintService service(configIn(dir));
    REQUIRE(service.setFormatChoice({spool::print::SampleFormat::Float32, spool::print::OversRule::Trim}));
    service.setExportSetup(setupIn(dir.getChildFile("prints")));
    Render r;
    r.speedCents = kUp;
    r.presentationLatency = 0;
    const Channels input = stereoNoise(48000 * 11, 0.5, 511);
    service.prepareCapture(kFs, true);
    REQUIRE(service.beginCapture(startOf(r)));
    push(service, r, input, 0, 48000 * 5);
    service.noteSpeedMoved(33.5, 4.0);  // the speed moved at PPQ 33.5: bar 9
    service.noteSpeedMoved(50.0, 4.0);  // only the first move counts
    push(service, r, input, 48000 * 5, 48000 * 11);
    service.endCapture();
    REQUIRE(service.waitForCaptureIdle(60000));
    const Export e = service.exportResult();
    REQUIRE(e.status == Export::Status::Done);
    CHECK(e.notes.contains("speed moved during the export at bar 9; this print is at +119.44 c"));
    checkPrint(e.file, input, kUp, spool::print::SampleFormat::Float32);
}

TEST_CASE("Export print: without a typed key the capture's own key names the print", "[print-service][export]")
{
    namespace sig = spool::test::analysis;
    const juce::File dir = freshDirectory("export-key");
    AnalysisService analysis;
    PrintService service(configIn(dir, &analysis));
    REQUIRE(service.setFormatChoice({spool::print::SampleFormat::Float32, spool::print::OversRule::Trim}));
    sig::ProgressionOptions o;
    o.bars = 8;
    const auto tonal = sig::progression(kFs, keys::Key{9, keys::Mode::Minor}, o);  // A minor, 17 s
    const Channels input = {tonal, tonal};
    Render r;
    r.speedCents = kUp;
    r.presentationLatency = 0;

    SECTION("detected: A minor, at +119 c it reads Bbm 3A")
    {
        auto setup = setupIn(dir.getChildFile("prints"));
        setup.sourceBpm = 140.0;
        service.setExportSetup(setup);
        const Export e = render(service, r, input);
        REQUIRE(e.status == Export::Status::Done);
        CHECK(e.keyInName);
        CHECK(e.analysisId != 0);
        CHECK(e.file.getFileName().endsWith(" [140-150bpm +119c Bbm 3A].wav"));
    }

    SECTION("a typed key wins")
    {
        auto setup = setupIn(dir.getChildFile("prints"));
        setup.sourceBpm = 140.0;
        setup.sourceKey = keys::Key{0, keys::Mode::Major};
        service.setExportSetup(setup);
        const Export e = render(service, r, input);
        REQUIRE(e.status == Export::Status::Done);
        CHECK_FALSE(e.keyInName);
        CHECK(e.file.getFileName().endsWith(" [140-150bpm +119c Db 3B].wav"));
    }
}

TEST_CASE("Export print: armed renders that make no print say why", "[print-service][export]")
{
    const juce::File dir = freshDirectory("export-skip");
    PrintService service(configIn(dir));
    service.prepareCapture(kFs, true);
    service.skipCapture(PrintService::SkipReason::FoundLate, 7);
    const auto waitForSkip = [&service](std::uint64_t render) {
        for (int i = 0; i < 400; ++i)
        {
            if (service.exportResult().render == render)
                return true;
            Sleep(5);
        }
        return false;
    };
    REQUIRE(waitForSkip(7));
    CHECK(service.exportResult().status == Export::Status::Skipped);
    CHECK(service.exportResult().message.contains("recognised only from its speed"));
    service.skipCapture(PrintService::SkipReason::SpeedZero, 8);
    REQUIRE(waitForSkip(8));
    CHECK(service.exportResult().message.contains("nothing to print at 1.00x"));

    // Without a FIFO (never armed at a prepare), a render cannot be captured.
    PrintService unprepared(configIn(dir));
    CHECK_FALSE(unprepared.beginCapture(startOf(Render{})));
    CHECK_FALSE(unprepared.capturing());
}

TEST_CASE("Export print: shutdown during a capture or 10 ms after one leaves a complete print", "[print-service][export]")
{
    const juce::File dir = freshDirectory("export-shutdown");
    const juce::File prints = dir.getChildFile("prints");
    const juce::File folder = prints.getChildFile("export test");
    Render r;
    r.speedCents = kDown;
    r.presentationLatency = 0;
    const Channels input = stereoNoise(48000 * 60, 0.5, 512);

    SECTION("10 ms after the render")
    {
        auto service = std::make_unique<PrintService>(configIn(dir));
        REQUIRE(service->setFormatChoice({spool::print::SampleFormat::Float32, spool::print::OversRule::Trim}));
        service->setExportSetup(setupIn(prints));
        service->prepareCapture(kFs, true);
        REQUIRE(service->beginCapture(startOf(r)));
        push(*service, r, input, 0, static_cast<std::int64_t>(input[0].size()));
        service->endCapture();
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        service.reset();
        const auto wavs = wavsIn(folder);
        REQUIRE(wavs.size() == 1);
        CHECK(PrintService::partialPrints(folder).empty());
        checkPrint(wavs[0], input, kDown, spool::print::SampleFormat::Float32);
    }

    SECTION("during the render: the print of what came, with the note")
    {
        PrintService service(configIn(dir));
        REQUIRE(service.setFormatChoice({spool::print::SampleFormat::Float32, spool::print::OversRule::Trim}));
        service.setExportSetup(setupIn(prints));
        service.prepareCapture(kFs, true);
        REQUIRE(service.beginCapture(startOf(r)));
        push(service, r, input, 0, 48000 * 20);
        service.shutdown();
        const Export e = service.exportResult();
        REQUIRE(e.status == Export::Status::Done);
        CHECK(e.notes.contains("the Deck was closed during the export: the print ends there"));
        checkPrint(e.file, from(Channels{std::vector<float>(input[0].begin(), input[0].begin() + 48000 * 20),
                                         std::vector<float>(input[1].begin(), input[1].begin() + 48000 * 20)},
                                0),
                   kDown, spool::print::SampleFormat::Float32);
        CHECK(PrintService::partialPrints(folder).empty());
    }
}

TEST_CASE("Export print: a mono render prints mono", "[print-service][export]")
{
    const juce::File dir = freshDirectory("export-mono");
    PrintService service(configIn(dir));
    REQUIRE(service.setFormatChoice({spool::print::SampleFormat::Float32, spool::print::OversRule::Trim}));
    service.setExportSetup(setupIn(dir.getChildFile("prints")));
    Render r;
    r.speedCents = kUp;
    r.presentationLatency = 0;
    const Channels input = {noise(48000 * 11, 0.5, 513)};
    const Export e = render(service, r, input);
    REQUIRE(e.status == Export::Status::Done);
    CHECK(e.channels == 1);
    checkPrint(e.file, input, kUp, spool::print::SampleFormat::Float32);
}

TEST_CASE("Project name: from FL's main window title (6.8.5, M28)", "[print-service][title]")
{
    using P = PrintService;
    CHECK(P::projectNameFromTitle("probe_gen.flp - FL Studio 2026") == juce::String("probe_gen"));
    CHECK(P::projectNameFromTitle("my beat.FLP - FL Studio 2026") == juce::String("my beat"));
    CHECK(P::projectNameFromTitle("found you v3 - FL Studio 2026") == juce::String("found you v3"));
    CHECK(P::projectNameFromTitle("a - b.flp - FL Studio 2025") == juce::String("a - b"));
    CHECK_FALSE(P::projectNameFromTitle("FL Studio 2026").has_value());
    CHECK_FALSE(P::projectNameFromTitle("Rendering: 1/4").has_value());
    CHECK_FALSE(P::projectNameFromTitle("Rendering to beat.wav - FL Studio 2026").has_value());
    CHECK_FALSE(P::projectNameFromTitle(".flp - FL Studio 2026").has_value());
    CHECK_FALSE(P::projectNameFromTitle("").has_value());

    // The window is found by its class in this process, and its title read without a message.
    CHECK(P::flMainWindowTitle().isEmpty());
#if defined(_WIN32)
    {
        FlMainWindow window(L"set 2026-12.flp - FL Studio 2026");
        REQUIRE(window.window != nullptr);
        CHECK(P::flMainWindowTitle() == "set 2026-12.flp - FL Studio 2026");
        window.setTitle(L"FL Studio 2026");
        CHECK(P::flMainWindowTitle() == "FL Studio 2026");
    }
    CHECK(P::flMainWindowTitle().isEmpty());
#else
    WARN("FL's main window title is read on Windows only so far: on macOS flMainWindowTitle() is always empty");
#endif
}
