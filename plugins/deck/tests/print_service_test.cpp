// The Deck's Print service (T1.08; DESIGN 6.8.1, 6.8.2, 6.8.5, 13.4 #13 at the service level), driven
// in-process. The fake-host scenario of 13.4 #13 drives the same service through the Deck once the processor
// owns it (T1.09).
//   - WAV, AIFF, FLAC and MP3 are decoded with JUCE's readers on the print thread; the panel gets the length,
//     rate and peaks;
//   - the format question comes first and is remembered in settings.json;
//   - a list of speeds, speed 0 refused with "nothing to print at 1.00x";
//   - every print is spool_core's resample of the decoded file, bit for bit, named as in 6.8.5, in
//     <folder>\<project>, with the exact length, never overwriting;
//   - the 24-bit rule applied and named; peaks reported;
//   - a cancel deletes the partial; destroying the service mid-print finishes the print being written (both passes of
//     a 24-bit print), never starts the next speed, joins its thread and leaves no partial (13.4 #12, T3.05).
// Every test points the service at its own settings file and mutex name.

#include "deck_test_support.h"

#include "PrintService.h"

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
#include <map>
#include <thread>

using spool::deck::PrintService;
using namespace spool;
using namespace spool::test::deck;

namespace
{
    using Status = PrintService::PrintResult::Status;

    const double kUp = units::centsFromRatio(15.0 / 14.0);    // 140 -> 150 BPM, +119.44 c
    const double kDown = units::centsFromRatio(14.0 / 15.0);  // 150 -> 140 BPM, -119.44 c

    PrintService::Config configIn(const juce::File& dir)
    {
        PrintService::Config config;
        config.settingsFile = dir.getChildFile("settings").getChildFile("settings.json");
        config.settingsMutexName = "Local\\Spool.Settings.test-" + juce::String((int) GetCurrentProcessId()) + "-"
                                 + dir.getFileName();
        return config;
    }

    void loadAndWait(PrintService& service, const juce::File& file)
    {
        service.loadSource(file);
        REQUIRE(service.waitUntilIdle(60000));
    }

    std::vector<PrintService::PrintResult> printAndWait(PrintService& service, const PrintService::PrintRequest& request)
    {
        const auto start = service.print(request);
        INFO(start.message);
        REQUIRE(start.status == PrintService::StartStatus::Started);
        REQUIRE(service.waitUntilIdle(120000));
        return service.results();
    }

    PrintService::PrintRequest request(const juce::File& folder, std::vector<double> speeds)
    {
        PrintService::PrintRequest r;
        r.speedsCents = std::move(speeds);
        r.project = "deck test";
        r.folder = folder;
        r.sourceBpm = 140.0;
        r.sourceKey = keys::Key{9, keys::Mode::Minor};
        return r;
    }

    // Checks that a print file holds the resample of the source, sample for sample (int24: the writer's codes).
    void checkPrint(const juce::File& printed, const Channels& source, double cents, std::uint32_t rate,
                    spool::print::SampleFormat format, double gain = 1.0)
    {
        INFO(printed.getFullPathName());
        REQUIRE(printed.existsAsFile());
        const auto wav = readWav(printed);
        CHECK(wav.headerComplete);
        CHECK(wav.audio.sampleRate == rate);
        CHECK(wav.format == (format == spool::print::SampleFormat::Int24 ? testaudio::SampleFormat::Int24
                                                                         : testaudio::SampleFormat::Float32));
        const Channels expected = resample(source, units::ratioFromCents(cents));
        REQUIRE(wav.audio.channelCount() == expected.size());
        REQUIRE(wav.audio.frames() == expected[0].size());
        REQUIRE(static_cast<std::int64_t>(wav.audio.frames())
                == spool::print::outputFrames(static_cast<std::int64_t>(source[0].size()), units::ratioFromCents(cents)));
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

    double filePeak(const juce::File& file)
    {
        const auto wav = readWav(file);
        double peak = 0.0;
        for (const auto& c : wav.audio.channels)
            for (const double v : c)
                peak = std::max(peak, std::abs(v));
        return peak;
    }

    // "<project> <yyyy-mm-dd hhmm> [<bracket>]...": the stem with the time tag taken out, for comparisons.
    juce::String withoutTime(const juce::File& file)
    {
        const juce::String name = file.getFileName();
        const int bracket = name.indexOf(" [");
        // "deck test 2026-12-10 1412 [..." -> "deck test [..."
        return name.substring(0, bracket - 16) + name.substring(bracket);
    }
}

TEST_CASE("Print service: constructing, reading settings and destroying write nothing", "[print-service]")
{
    const juce::File dir = freshDirectory("service-nothing");
    {
        PrintService service(configIn(dir));
        CHECK(service.source().state == PrintService::SourceInfo::State::None);
        CHECK_FALSE(service.formatChoice().has_value());
        CHECK(service.results().empty());
        CHECK_FALSE(service.busy());
    }
    CHECK(filesIn(dir).empty());
    CHECK_FALSE(dir.getChildFile("settings").exists());
}

TEST_CASE("Print service: a WAV file loads with its length, rate and peaks", "[print-service]")
{
    const juce::File dir = freshDirectory("service-load");
    const juce::File source = dir.getChildFile("source.wav");
    // A quarter-rate tone: its samples are 0.7071 of its crests, which fall between them.
    Channels channels(2, std::vector<float>(96000));
    for (std::size_t n = 0; n < channels[0].size(); ++n)
    {
        const double fade = std::min(1.0, static_cast<double>(std::min(n, channels[0].size() - 1 - n)) / 4800.0);
        channels[0][n] = static_cast<float>(0.8 * fade * std::sin(3.141592653589793 * (static_cast<double>(n) / 2.0 + 0.25)));
        channels[1][n] = channels[0][n] * 0.5f;
    }
    writeWav(source, channels, 48000.0, testaudio::SampleFormat::Float32);

    PrintService service(configIn(dir));
    loadAndWait(service, source);
    const auto info = service.source();
    CHECK(info.state == PrintService::SourceInfo::State::Ready);
    CHECK(info.file == source);
    CHECK(info.formatName == "WAV file");
    CHECK(info.frames == 96000);
    CHECK(info.sampleRate == 48000);
    CHECK(info.channels == 2);
    CHECK(info.bitsPerSample == 32);
    CHECK(info.seconds() == 2.0);
    CHECK(std::abs(info.samplePeak - 0.8 * std::sqrt(0.5)) < 1e-6);
    CHECK(std::abs(20.0 * std::log10(info.truePeak / 0.8)) < 0.02);
}

TEST_CASE("Print service: missing, unreadable and multichannel files fail with a reason", "[print-service]")
{
    const juce::File dir = freshDirectory("service-bad");
    PrintService service(configIn(dir));

    loadAndWait(service, dir.getChildFile("missing.wav"));
    CHECK(service.source().state == PrintService::SourceInfo::State::Failed);
    CHECK(service.source().message == "the file does not exist");
    CHECK(service.print(request(dir, {kUp})).status == PrintService::StartStatus::SourceFailed);

    const juce::File text = dir.getChildFile("not audio.wav");
    REQUIRE(text.replaceWithText("not a WAV file"));
    loadAndWait(service, text);
    CHECK(service.source().state == PrintService::SourceInfo::State::Failed);
    CHECK(service.source().message == "not a WAV, AIFF, FLAC or MP3 file that can be read");

    const juce::File three = dir.getChildFile("three.wav");
    writeWav(three, Channels(3, noise(1000, 0.5, 1)), 48000.0, testaudio::SampleFormat::Int24);
    loadAndWait(service, three);
    CHECK(service.source().state == PrintService::SourceInfo::State::Failed);
    CHECK(service.source().message == "prints are mono or stereo: this file has 3 channels");

    PrintService fresh(configIn(dir));
    CHECK(fresh.print(request(dir, {kUp})).status == PrintService::StartStatus::NoSource);
}

TEST_CASE("Print service: the format question comes first and is remembered", "[print-service]")
{
    const juce::File dir = freshDirectory("service-question");
    const juce::File source = dir.getChildFile("source.wav");
    writeWav(source, {noise(20000, 0.5, 2), noise(20000, 0.5, 3)}, 48000.0, testaudio::SampleFormat::Float32);

    PrintService service(configIn(dir));
    loadAndWait(service, source);
    const auto first = service.print(request(dir.getChildFile("prints"), {kUp}));
    CHECK(first.status == PrintService::StartStatus::NeedsFormatChoice);
    CHECK(first.message == "Prints are for:");
    CHECK_FALSE(dir.getChildFile("prints").exists());

    // 24-bit asks the overs rule too: half an answer is no answer.
    REQUIRE(service.settings().set(PrintService::kFormatKey, "int24"));
    CHECK_FALSE(service.formatChoice().has_value());

    REQUIRE(service.setFormatChoice({spool::print::SampleFormat::Int24, spool::print::OversRule::Float}));
    const juce::var stored = juce::JSON::parse(configIn(dir).settingsFile.loadFileAsString());
    CHECK(stored.getProperty("printFormat", {}).toString() == "int24");
    CHECK(stored.getProperty("printOvers", {}).toString() == "float");

    // Another instance (another project, another FL) reads the same answer.
    PrintService other(configIn(dir));
    const auto choice = other.formatChoice();
    REQUIRE(choice.has_value());
    CHECK(choice->format == spool::print::SampleFormat::Int24);
    CHECK(choice->overs == spool::print::OversRule::Float);

    REQUIRE(service.setFormatChoice({spool::print::SampleFormat::Float32, spool::print::OversRule::Trim}));
    CHECK(other.formatChoice()->format == spool::print::SampleFormat::Float32);
    const auto results = printAndWait(service, request(dir.getChildFile("prints"), {kUp}));
    CHECK(results.at(0).status == Status::Done);
}

TEST_CASE("Print service: a list of speeds, speed 0 refused, exact files named as in 6.8.5", "[print-service]")
{
    const juce::File dir = freshDirectory("service-speeds");
    const juce::File source = dir.getChildFile("export.wav");
    const Channels channels = {noise(48000 * 3, 0.5, 4), noise(48000 * 3, 0.5, 5)};
    writeWav(source, channels, 48000.0, testaudio::SampleFormat::Float32);

    PrintService service(configIn(dir));
    REQUIRE(service.setFormatChoice({spool::print::SampleFormat::Float32, spool::print::OversRule::Trim}));
    loadAndWait(service, source);
    const juce::File prints = dir.getChildFile("Prints");
    const auto results = printAndWait(service, request(prints, {kUp, 0.0, kDown, -2401.0}));

    REQUIRE(results.size() == 4);
    CHECK(results[1].status == Status::Refused);
    CHECK(results[1].message == "nothing to print at 1.00x");
    CHECK(results[3].status == Status::Refused);
    CHECK(results[3].message == "out of range: prints take -2400 to +2400 c");

    const juce::File folder = prints.getChildFile("deck test");
    REQUIRE(results[0].status == Status::Done);
    REQUIRE(results[2].status == Status::Done);
    CHECK(results[0].file.getParentDirectory() == folder);
    CHECK(withoutTime(results[0].file) == "deck test [140-150bpm +119c Bbm 3A].wav");
    CHECK(withoutTime(results[2].file) == "deck test [140-130.667bpm -119c Abm 1A].wav");
    CHECK(results[0].frames == spool::print::outputFrames(48000 * 3, 15.0 / 14.0));
    CHECK(results[2].frames == spool::print::outputFrames(48000 * 3, 14.0 / 15.0));
    checkPrint(results[0].file, channels, kUp, 48000, spool::print::SampleFormat::Float32);
    checkPrint(results[2].file, channels, kDown, 48000, spool::print::SampleFormat::Float32);
    CHECK(filesIn(folder).size() == 2);

    // Peaks: the print's as written, beside the source's true peak.
    for (const int i : {0, 2})
    {
        CHECK(results[static_cast<std::size_t>(i)].peak == filePeak(results[static_cast<std::size_t>(i)].file));
        CHECK(results[static_cast<std::size_t>(i)].sourceTruePeak == service.source().truePeak);
        CHECK(results[static_cast<std::size_t>(i)].sourceSamplePeak == service.source().samplePeak);
        CHECK(results[static_cast<std::size_t>(i)].format == spool::print::SampleFormat::Float32);
        CHECK(results[static_cast<std::size_t>(i)].note.isEmpty());
    }

    // Nothing but refusals: nothing starts.
    const auto none = service.print(request(prints, {0.0}));
    CHECK(none.status == PrintService::StartStatus::NothingToPrint);
    CHECK(none.message == "nothing to print at 1.00x");
}

TEST_CASE("Print service: names never overwrite", "[print-service]")
{
    const juce::File dir = freshDirectory("service-overwrite");
    const juce::File source = dir.getChildFile("export.wav");
    writeWav(source, {noise(30000, 0.5, 6), noise(30000, 0.5, 7)}, 44100.0, testaudio::SampleFormat::Int24);

    PrintService service(configIn(dir));
    REQUIRE(service.setFormatChoice({spool::print::SampleFormat::Float32, spool::print::OversRule::Trim}));
    loadAndWait(service, source);
    const auto first = printAndWait(service, request(dir, {kUp}));
    const auto firstBytes = first.at(0).file.getSize();
    juce::MemoryBlock firstBytesBefore;
    REQUIRE(first.at(0).file.loadFileAsData(firstBytesBefore));
    const auto second = printAndWait(service, request(dir, {kUp}));
    REQUIRE(first.at(0).status == Status::Done);
    REQUIRE(second.at(0).status == Status::Done);
    CHECK(second.at(0).file != first.at(0).file);
    CHECK(first.at(0).file.getSize() == firstBytes);
    juce::MemoryBlock firstBytesAfter;
    REQUIRE(first.at(0).file.loadFileAsData(firstBytesAfter));
    CHECK(firstBytesAfter == firstBytesBefore);
    // Within the same minute the stem is the same ("deck test yyyy-mm-dd hhmm" is 25 characters), so the second
    // print takes the counter; across a minute it has a stem of its own.
    const juce::String a = first.at(0).file.getFileName();
    const juce::String b = second.at(0).file.getFileName();
    if (a.substring(0, 25) == b.substring(0, 25))
        CHECK(b == a.replace(".wav", " (2).wav"));
    CHECK(filesIn(dir.getChildFile("deck test")).size() == 2);
}

TEST_CASE("Print service: AIFF, FLAC and MP3 sources print their decoded audio", "[print-service]")
{
    const juce::File dir = freshDirectory("service-formats");
    PrintService service(configIn(dir));
    REQUIRE(service.setFormatChoice({spool::print::SampleFormat::Float32, spool::print::OversRule::Trim}));

    const Channels stereo = {tone(44100, 44100.0, 997.0, 0.5), noise(44100, 0.3, 8)};
    juce::AiffAudioFormat aiff;
    juce::FlacAudioFormat flac;
    struct Case
    {
        juce::File file;
        const char* format;
        int channels;
    };
    const juce::File aiffFile = dir.getChildFile("source.aiff");
    const juce::File flacFile = dir.getChildFile("source.flac");
    const juce::File mp3File = dir.getChildFile("source.mp3");
    writeWithJuce(aiff, aiffFile, stereo, 44100.0, 24);
    writeWithJuce(flac, flacFile, stereo, 44100.0, 24);
    writeMp3(mp3File, 100, 230);

    for (const Case& c : {Case{aiffFile, "AIFF file", 2}, Case{flacFile, "FLAC file", 2}, Case{mp3File, "MP3 file", 1}})
    {
        INFO(c.format);
        loadAndWait(service, c.file);
        const auto info = service.source();
        REQUIRE(info.state == PrintService::SourceInfo::State::Ready);
        CHECK(info.formatName == c.format);
        CHECK(info.channels == c.channels);
        double rate = 0.0;
        const Channels decoded = decode(c.file, &rate);
        CHECK(info.frames == static_cast<std::int64_t>(decoded[0].size()));
        CHECK(info.sampleRate == static_cast<std::uint32_t>(rate));
        CHECK(info.samplePeak > 0.01);

        const auto results = printAndWait(service, request(dir.getChildFile("prints"), {kDown}));
        REQUIRE(results.at(0).status == Status::Done);
        checkPrint(results[0].file, decoded, kDown, info.sampleRate, spool::print::SampleFormat::Float32);
        if (c.channels == 1)
        {
            CHECK(results[0].note.contains("MP3 decoded as it is"));
            CHECK(info.frames == 100 * 1152);
            CHECK(info.sampleRate == 48000);
        }
    }

    // The 24-bit sources decoded exactly: the AIFF reads back the codes JUCE wrote.
    const Channels aiffDecoded = decode(aiffFile);
    double maxError = 0.0;
    for (std::size_t n = 0; n < stereo[0].size(); ++n)
        maxError = std::max(maxError, std::abs(static_cast<double>(aiffDecoded[0][n]) - stereo[0][n]));
    CHECK(maxError <= 1.0 / 8388608.0);
}

TEST_CASE("Print service: the 24-bit rule is applied and named", "[print-service]")
{
    const juce::File dir = freshDirectory("service-24bit");
    const juce::File hot = dir.getChildFile("hot.wav");
    const juce::File quiet = dir.getChildFile("quiet.wav");
    // A master that ends in a clipper: float samples at +1.8 dBFS.
    Channels hotChannels = {noise(48000, 1.0, 9), noise(48000, 1.0, 10)};
    hotChannels[0][1000] = 1.23f;
    hotChannels[1][2000] = -1.18f;
    writeWav(hot, hotChannels, 48000.0, testaudio::SampleFormat::Float32);
    writeWav(quiet, {noise(48000, 0.25, 11), noise(48000, 0.25, 12)}, 48000.0, testaudio::SampleFormat::Float32);

    PrintService service(configIn(dir));
    const juce::File prints = dir.getChildFile("prints");

    // Trim: the overshoot in tenths of a dB, in the name; no sample clips.
    REQUIRE(service.setFormatChoice({spool::print::SampleFormat::Int24, spool::print::OversRule::Trim}));
    loadAndWait(service, hot);
    {
        const auto r = printAndWait(service, request(prints, {kUp})).at(0);
        REQUIRE(r.status == Status::Done);
        CHECK(r.format == spool::print::SampleFormat::Int24);
        REQUIRE(r.trimTenthsDb > 0);
        CHECK(r.clipDb > 0.0);
        const juce::String tag = "[24b -" + juce::String(r.trimTenthsDb / 10) + "." + juce::String(r.trimTenthsDb % 10) + "dB]";
        CHECK(r.file.getFileName().contains(tag));
        CHECK(r.note == "24-bit would clip by " + juce::String(r.trimTenthsDb / 10) + "." + juce::String(r.trimTenthsDb % 10)
                            + " dB: trimmed by " + juce::String(r.trimTenthsDb / 10) + "." + juce::String(r.trimTenthsDb % 10)
                            + " dB, stated in the file name");
        const double gain = std::pow(10.0, -r.trimTenthsDb / 200.0);
        checkPrint(r.file, decode(hot), kUp, 48000, spool::print::SampleFormat::Int24, gain);
        CHECK(filePeak(r.file) <= 8388607.0 / 8388608.0);
        CHECK(std::abs(r.peak - filePeak(r.file)) <= 1.0 / 8388608.0);
        CHECK(r.untrimmedPeak > 1.0);
        CHECK(r.sourceTruePeak >= r.sourceSamplePeak);
    }

    // Float: written as 32-bit float, at unity, with the note and no trim in the name.
    REQUIRE(service.setFormatChoice({spool::print::SampleFormat::Int24, spool::print::OversRule::Float}));
    {
        const auto r = printAndWait(service, request(prints, {kUp})).at(0);
        REQUIRE(r.status == Status::Done);
        CHECK(r.format == spool::print::SampleFormat::Float32);
        CHECK(r.trimTenthsDb == 0);
        CHECK_FALSE(r.file.getFileName().contains("[24b"));
        CHECK(r.note.startsWith("24-bit would clip by "));
        CHECK(r.note.endsWith(" dB: written as 32-bit float"));
        checkPrint(r.file, decode(hot), kUp, 48000, spool::print::SampleFormat::Float32);
        CHECK(r.peak == filePeak(r.file));
        CHECK(r.peak > 1.0);
    }

    // A print that fits 24 bits is written as it is.
    loadAndWait(service, quiet);
    {
        const auto r = printAndWait(service, request(prints, {kDown})).at(0);
        REQUIRE(r.status == Status::Done);
        CHECK(r.format == spool::print::SampleFormat::Int24);
        CHECK(r.trimTenthsDb == 0);
        CHECK(r.clipDb == 0.0);
        CHECK(r.note.isEmpty());
        checkPrint(r.file, decode(quiet), kDown, 48000, spool::print::SampleFormat::Int24, 1.0);
    }

    // Float prints keep overs as they are, and say so.
    REQUIRE(service.setFormatChoice({spool::print::SampleFormat::Float32, spool::print::OversRule::Trim}));
    loadAndWait(service, hot);
    {
        const auto r = printAndWait(service, request(prints, {kUp})).at(0);
        CHECK(r.format == spool::print::SampleFormat::Float32);
        CHECK(r.note.startsWith("peak +"));
        CHECK(r.note.endsWith("dBFS: 32-bit float keeps the overs"));
    }
}

TEST_CASE("Print service: mono prints mono, and beside the source when asked", "[print-service]")
{
    const juce::File dir = freshDirectory("service-mono");
    const juce::File library = dir.getChildFile("library");
    library.createDirectory();
    const juce::File source = library.getChildFile("mono.wav");
    const Channels mono = {noise(20000, 0.5, 13)};
    writeWav(source, mono, 96000.0, testaudio::SampleFormat::Int24);

    PrintService service(configIn(dir));
    REQUIRE(service.setFormatChoice({spool::print::SampleFormat::Int24, spool::print::OversRule::Trim}));
    loadAndWait(service, source);
    auto r = request(dir.getChildFile("prints"), {500.0});
    r.besideSource = true;
    r.sourceBpm = 0.0;
    r.sourceKey.reset();
    const auto results = printAndWait(service, r);
    REQUIRE(results.at(0).status == Status::Done);
    CHECK(results[0].file.getParentDirectory() == library);
    CHECK(withoutTime(results[0].file) == "deck test [+500c].wav");
    checkPrint(results[0].file, decode(source), 500.0, 96000, spool::print::SampleFormat::Int24, 1.0);
    CHECK_FALSE(dir.getChildFile("prints").exists());
}

TEST_CASE("Print service: the default print folder", "[print-service]")
{
    const juce::File dir = freshDirectory("service-folder");
    PrintService service(configIn(dir));
    CHECK(service.defaultPrintFolder()
          == juce::File::getSpecialLocation(juce::File::userDocumentsDirectory).getChildFile("Spool").getChildFile("Prints"));
    PrintService::PrintRequest r;
    r.project = "my:beat";
    CHECK(service.folderFor(r) == service.defaultPrintFolder().getChildFile("my_beat"));
    r.project = "";
    CHECK(service.folderFor(r).getFileName() == "untitled");

    REQUIRE(service.settings().set(PrintService::kPrintFolderKey, dir.getChildFile("elsewhere").getFullPathName()));
    CHECK(service.defaultPrintFolder() == dir.getChildFile("elsewhere"));
    CHECK_FALSE(dir.getChildFile("elsewhere").exists());
}

TEST_CASE("Print service: a cancel deletes the partial; destruction finishes the print being written, then joins", "[print-service]")
{
    const juce::File dir = freshDirectory("service-stop");
    const juce::File source = dir.getChildFile("long.wav");
    // Three minutes: over a second of printing, so it is surely running when stopped.
    const std::size_t frames = 48000 * 180;
    writeWav(source, {noise(frames, 0.5, 14), noise(frames, 0.5, 15)}, 48000.0, testaudio::SampleFormat::Int24);
    const juce::File prints = dir.getChildFile("prints");
    const juce::File folder = prints.getChildFile("deck test");

    auto waitForWriting = [&](PrintService& service) {
        for (int i = 0; i < 2000; ++i)
        {
            const auto p = service.progress();
            if (p.job == 0 && !p.dryRun && p.done > 48000 * 20)
                return true;
            Sleep(5);
        }
        return false;
    };

    {
        PrintService service(configIn(dir));
        REQUIRE(service.setFormatChoice({spool::print::SampleFormat::Float32, spool::print::OversRule::Trim}));
        loadAndWait(service, source);
        REQUIRE(service.print(request(prints, {kUp, kDown})).status == PrintService::StartStatus::Started);
        REQUIRE(waitForWriting(service));
        CHECK(filesIn(folder).size() == 1);
        service.cancel();
        REQUIRE(service.waitUntilIdle(10000));
        const auto results = service.results();
        CHECK(results.at(0).status == Status::Cancelled);
        CHECK(results.at(1).status == Status::Cancelled);
        CHECK(filesIn(folder).empty());
    }

    // 13.4 #12 (decided 2026-12-11): destroying the service mid-print finishes the print being written, then joins,
    // bounded by the print's own length; the next speed never starts, and no partial is left.
    auto service = std::make_unique<PrintService>(configIn(dir));
    loadAndWait(*service, source);
    REQUIRE(service->print(request(prints, {kUp, kDown})).status == PrintService::StartStatus::Started);
    REQUIRE(waitForWriting(*service));
    const auto start = std::chrono::steady_clock::now();
    service.reset();
    const auto destruction = std::chrono::steady_clock::now() - start;
    CAPTURE(std::chrono::duration<double>(destruction).count());
    CHECK(destruction < std::chrono::seconds(30));
    const auto left = filesIn(folder);
    REQUIRE(left.size() == 1);
    CHECK(left[0].getFileName().endsWith(" [140-150bpm +119c Bbm 3A].wav"));
    CHECK(PrintService::partialPrints(folder).empty());
    const auto wav = readWav(left[0]);
    CHECK(wav.headerComplete);
    CHECK(static_cast<std::int64_t>(wav.audio.frames()) == spool::print::outputFrames(static_cast<std::int64_t>(frames), 15.0 / 14.0));
    CHECK(PrintService::folderBytes(prints) == static_cast<std::uint64_t>(left[0].getSize()));
}

TEST_CASE("Print service: destruction during a 24-bit print's dry run finishes both passes", "[print-service]")
{
    const juce::File dir = freshDirectory("service-stop-24");
    const juce::File source = dir.getChildFile("long.wav");
    const std::size_t frames = 48000 * 120;
    const Channels channels = {noise(frames, 0.2, 18), noise(frames, 0.2, 19)};  // quiet enough to fit 24 bits
    writeWav(source, channels, 48000.0, testaudio::SampleFormat::Float32);
    const juce::File prints = dir.getChildFile("prints");
    auto service = std::make_unique<PrintService>(configIn(dir));
    REQUIRE(service->setFormatChoice({spool::print::SampleFormat::Int24, spool::print::OversRule::Trim}));
    loadAndWait(*service, source);
    REQUIRE(service->print(request(prints, {kDown})).status == PrintService::StartStatus::Started);
    bool inDryRun = false;
    for (int i = 0; i < 2000 && !inDryRun; ++i)
    {
        const auto p = service->progress();
        inDryRun = p.job == 0 && p.dryRun && p.done > 48000 * 10;
        Sleep(2);
    }
    REQUIRE(inDryRun);
    service.reset();
    const auto left = filesIn(prints.getChildFile("deck test"));
    REQUIRE(left.size() == 1);
    CHECK(left[0].hasFileExtension("wav"));
    CHECK_FALSE(left[0].getFileName().endsWith(".partial.wav"));
    checkPrint(left[0], channels, kDown, 48000, spool::print::SampleFormat::Int24, 1.0);
}

#if SPOOL_TEST_FEATURES
TEST_CASE("Print service: the fake host's request file and result file", "[print-service]")
{
    const juce::File dir = freshDirectory("service-request");
    const juce::File source = dir.getChildFile("export.wav");
    const Channels channels = {noise(48000, 0.5, 16), noise(48000, 0.5, 17)};
    writeWav(source, channels, 48000.0, testaudio::SampleFormat::Float32);
    const juce::File requestFile = dir.getChildFile("request.txt");
    const juce::File resultFile = dir.getChildFile("result.txt");
    REQUIRE(requestFile.replaceWithText("source=" + source.getFullPathName() + "\nfolder=" + dir.getChildFile("prints").getFullPathName()
                                        + "\nproject=scenario 13\nsourceBpm=140\nkey=A min\nformat=float32\novers=trim\nspeeds="
                                        + juce::String(kUp, 12) + ",0," + juce::String(kDown, 12) + "\nresult="
                                        + resultFile.getFullPathName() + "\n"));

    PrintService service(configIn(dir));
    REQUIRE(service.startTestRequest(requestFile));
    REQUIRE(service.waitUntilIdle(60000));
    CHECK_FALSE(dir.getChildFile("settings").exists());  // the hook neither reads nor writes the settings

    const auto lines = juce::StringArray::fromLines(resultFile.loadFileAsString().trimEnd());
    REQUIRE(lines.size() == 6);
    CHECK(lines[0] == "spool-print-result 1");
    CHECK(lines[1].startsWith("source\tstate=ready\tframes=48000\trate=48000\tchannels=2\t"));
    std::vector<std::map<juce::String, juce::String>> jobs;
    for (int i = 2; i < 5; ++i)
    {
        std::map<juce::String, juce::String> fields;
        const auto tokens = juce::StringArray::fromTokens(lines[i], "\t", {});
        CHECK(tokens[0] == "job");
        for (int t = 1; t < tokens.size(); ++t)
            fields[tokens[t].upToFirstOccurrenceOf("=", false, false)] = tokens[t].fromFirstOccurrenceOf("=", false, false);
        jobs.push_back(fields);
    }
    CHECK(lines[5] == "end\tjobs=3");
    CHECK(jobs[0]["status"] == "done");
    CHECK(jobs[0]["frames"] == juce::String(spool::print::outputFrames(48000, 15.0 / 14.0)));
    CHECK(jobs[0]["format"] == "float32");
    CHECK(jobs[1]["status"] == "refused");
    CHECK(jobs[1]["message"] == "nothing to print at 1.00x");
    CHECK(jobs[2]["status"] == "done");
    const juce::File printed(jobs[2]["file"]);
    CHECK(printed.getFileName().contains("[140-130.667bpm -119c Abm 1A]"));
    // The request carries the speed as text, so the print is at the speed as read back from it.
    const double downAsSent = juce::String(kDown, 12).getDoubleValue();
    checkPrint(printed, channels, downAsSent, 48000, spool::print::SampleFormat::Float32);
    CHECK(std::abs(jobs[2]["peak"].getDoubleValue() - filePeak(printed)) < 1e-8);

    // Once per instance.
    CHECK_FALSE(service.startTestRequest(dir.getChildFile("missing.txt")));
}
#endif
