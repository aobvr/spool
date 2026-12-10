// DESIGN 13.4 #13, File print, through the Deck in the fake host (PLAN T1.08, switched on by T1.09).
//
// Pass criterion: 3:00 at 48 kHz gives 8,064,000 frames at 15/14 and 9,257,143 at 14/15; the prints match the
// source's band-limited signal (see below); gain unchanged; names never overwrite; the peak reported; speed 0
// refused; the chosen 24-bit rule applied and named.
//
// How the scenario drives a print. A file print starts from the Deck's window, which a fake host does not have, so
// development builds carry a hook (PrintService::startTestRequestFromEnvironment, SPOOL_TEST_FEATURES only):
//   1. the scenario writes a request file and sets SPOOL_TEST_PRINT to its path;
//   2. it loads and prepares the Deck: the processor calls the hook once, from prepareToPlay, and the Deck's own
//      print thread decodes the source and prints each speed;
//   3. it waits for the result file, which ends with an "end" line, and checks the prints on disk.
// The request names the format, so the Deck neither reads nor writes the user's settings.json.
//
// Status. T1.08 built and tested the service in-process (plugins/deck/tests, label "deck") and proved the same
// lengths and comparisons at core level (tests/core/print_*_test.cpp). Since T1.09 the Deck's processor owns a
// spool::deck::PrintService and, under SPOOL_TEST_FEATURES, calls printService.startTestRequestFromEnvironment() from
// prepareToPlay (once per instance; the work is on the service's own thread), so the scenario runs.
//
// The reference. The fake host links no JUCE, no spool_core and no libsamplerate, so instead of a second converter
// the source is a sum of partials up to 16 kHz under 50 ms raised-cosine gates, written as 32-bit float, and the
// ideal print is that continuous signal evaluated at each output frame's source position m * rate. That is a
// stricter reference than libsamplerate (tests/core/print_quality_test.cpp measures the print against both: rms
// -134 to -137 dB against the exact signal, within about 2 dB of that against libsamplerate).

#include "Scenario.h"

#include "spool_testaudio/Levels.h"
#include "spool_testaudio/Signals.h"
#include "spool_testaudio/Wav.h"

#include <catch2/catch_test_macros.hpp>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

using namespace spool::fakehost;
namespace testaudio = spool::testaudio;

namespace
{
    // The Deck's processor drives prints through SPOOL_TEST_PRINT (T1.09).
    constexpr bool kDeckDrivesPrints = true;

    constexpr double kFs = 48000.0;
    constexpr std::size_t kThreeMinutes = 180 * 48000;  // 8,640,000 frames
    constexpr double kLead = 4800.0;                     // 100 ms of silence before the gate opens
    constexpr auto kWaitForPrints = std::chrono::seconds(300);

    // Measured here on 2026-12-10 with the print kernel's 4000-point table, under both fake hosts alike: rms
    // -135.3 / -135.8 dB and peak -131.1 / -131.6 dB over the middle 20 s, and the tail's peak -134.2 / -136.4 dB,
    // at 15/14 / 14/15 (the 512-point table it had before gave -132.7 / -134.9, -127.8 / -131.6 and -131.6 /
    // -136.6 dB). Each limit is the worst measured value plus 1 dB, to the tenth above.
    constexpr double kMaxRmsDb = -134.3;
    constexpr double kMaxPeakDb = -130.1;

    // The Deck's speed for a BPM pair: 1200 log2(to / from) cents.
    double centsFor(double from, double to)
    {
        return 1200.0 * std::log2(to / from);
    }

    struct Source
    {
        std::vector<testaudio::Partial> parts[2];
        testaudio::Gate gate;
    };

    // Partials from 100 Hz to 16 kHz on each channel, gated over the whole file but 200 ms.
    Source makeSource(std::size_t frames, double level, std::uint64_t seed)
    {
        Source s;
        s.parts[0] = testaudio::randomPartials(12, 100.0, 16000.0, level, seed);
        s.parts[1] = testaudio::randomPartials(12, 100.0, 16000.0, level, seed + 1);
        s.gate = {static_cast<double>(frames) - 2.0 * kLead, 2400.0, 2400.0};
        return s;
    }

    // The continuous signal of a channel at a source position (in frames).
    double signalAt(const Source& s, int channel, double position)
    {
        return testaudio::partials(1, kFs, s.parts[channel], kLead - position, s.gate)[0];
    }

    void writeSource(const std::filesystem::path& file, const Source& s, std::size_t frames)
    {
        testaudio::Audio audio;
        audio.sampleRate = kFs;
        for (int c = 0; c < 2; ++c)
            audio.channels.push_back(testaudio::partials(frames, kFs, s.parts[c], kLead, s.gate));
        testaudio::writeWav(file, audio, testaudio::SampleFormat::Float32);
    }

    std::string utf8(const std::filesystem::path& path)
    {
        const auto text = path.u8string();
        return std::string(reinterpret_cast<const char*>(text.data()), text.size());
    }

    std::filesystem::path fromUtf8(const std::string& text)
    {
        return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(text.data()), text.size()));
    }

    using Fields = std::map<std::string, std::string>;

    struct Result
    {
        bool complete = false;
        Fields source;
        std::vector<Fields> jobs;
    };

    Fields parseFields(const std::string& line)
    {
        Fields fields;
        std::stringstream in(line);
        std::string token;
        std::getline(in, token, '\t');  // the record's kind
        while (std::getline(in, token, '\t'))
        {
            const auto equals = token.find('=');
            if (equals != std::string::npos)
                fields[token.substr(0, equals)] = token.substr(equals + 1);
        }
        return fields;
    }

    Result readResult(const std::filesystem::path& file)
    {
        Result result;
        std::ifstream in(file, std::ios::binary);
        std::string line;
        if (!std::getline(in, line) || line != "spool-print-result 1")
            return result;
        while (std::getline(in, line))
        {
            if (line.rfind("source\t", 0) == 0)
                result.source = parseFields(line);
            else if (line.rfind("job\t", 0) == 0)
                result.jobs.push_back(parseFields(line));
            else if (line.rfind("end\t", 0) == 0)
                result.complete = true;
        }
        return result;
    }

    // Loads the Deck with SPOOL_TEST_PRINT naming the request, prepares it, and waits for the result file.
    Result runRequest(const std::filesystem::path& dir, const std::string& name, const std::vector<std::string>& lines,
                      std::vector<std::string>& hostErrors, std::size_t& assertions)
    {
        const auto request = dir / (name + ".request.txt");
        const auto resultFile = dir / (name + ".result.txt");
        std::filesystem::remove(resultFile);
        {
            std::ofstream out(request, std::ios::binary);
            for (const auto& line : lines)
                out << line << "\n";
            out << "result=" << utf8(resultFile) << "\n";
        }

        REQUIRE(SetEnvironmentVariableW(L"SPOOL_TEST_PRINT", request.c_str()));
        FakeHost host;
        const bool loaded = host.load(scenario::requireBundle("deck"));
        const bool prepared = loaded && host.prepare({});
        Result result;
        const auto deadline = std::chrono::steady_clock::now() + kWaitForPrints;
        while (prepared && std::chrono::steady_clock::now() < deadline)
        {
            host.idle(std::chrono::milliseconds(100));
            if (std::filesystem::exists(resultFile))
            {
                result = readResult(resultFile);
                if (result.complete)
                    break;
            }
        }
        SetEnvironmentVariableW(L"SPOOL_TEST_PRINT", nullptr);
        INFO(host.report());
        CHECK(loaded);
        CHECK(prepared);
        if (prepared)
            CHECK(host.release());
        host.unload();
        for (const auto& e : host.errors())
            hostErrors.push_back(e);
        assertions += host.juceAssertions();
        return result;
    }

    struct Comparison
    {
        testaudio::Residual residual;  // both channels together
        double gainDb = 0.0;           // the print's rms over the exact signal's
    };

    // The print against the exact signal over [begin, end) of its frames.
    Comparison againstExact(const testaudio::Audio& print, const Source& s, double rate, std::size_t begin, std::size_t end)
    {
        std::vector<testaudio::Residual> channels;
        double testEnergy = 0.0;
        double idealEnergy = 0.0;
        for (int c = 0; c < 2; ++c)
        {
            std::vector<double> ideal(end - begin);
            std::vector<double> test(end - begin);
            for (std::size_t m = begin; m < end; ++m)
            {
                ideal[m - begin] = signalAt(s, c, static_cast<double>(m) * rate);
                test[m - begin] = print.channels[static_cast<std::size_t>(c)][m];
                testEnergy += test[m - begin] * test[m - begin];
                idealEnergy += ideal[m - begin] * ideal[m - begin];
            }
            channels.push_back(testaudio::residual(ideal, test));
        }
        Comparison result;
        result.residual = testaudio::combineResiduals(channels);
        result.gainDb = idealEnergy > 0.0 ? 10.0 * std::log10(testEnergy / idealEnergy) : 0.0;
        return result;
    }

    double peakOf(const testaudio::Audio& audio)
    {
        double peak = 0.0;
        for (const auto& c : audio.channels)
            for (const double v : c)
                peak = std::max(peak, std::abs(v));
        return peak;
    }
}

TEST_CASE("deck.13", "[fakehost-deck]")
{
    if (!kDeckDrivesPrints)
        SKIP("deferred to T1.09: the Deck's processor does not drive prints yet (see the top of deck_13_file_print.cpp)");

    const auto dir = scenario::outputDir("deck.13");
    const auto prints = dir / "prints";
    std::error_code ec;
    std::filesystem::remove_all(prints, ec);

    // 3:00 of band-limited stereo at 48 kHz, below full scale like an export (the hot file below covers overs).
    const Source source = makeSource(kThreeMinutes, 0.18, 1313);
    const auto sourceFile = dir / "export 3m00.wav";
    writeSource(sourceFile, source, kThreeMinutes);

    const double up = centsFor(140.0, 150.0);    // 15/14
    const double down = centsFor(150.0, 140.0);  // 14/15
    const std::vector<std::string> request = {
        "source=" + utf8(sourceFile),
        "folder=" + utf8(prints),
        "project=deck13",
        "sourceBpm=140",
        "key=A min",
        "format=float32",
        "overs=trim",
        std::format("speeds={},0,{}", up, down),
    };

    std::vector<std::string> hostErrors;
    std::size_t assertions = 0;
    Result first = runRequest(dir, "first", request, hostErrors, assertions);
    REQUIRE(first.complete);
    REQUIRE(first.jobs.size() == 3);
    CHECK(first.source["state"] == "ready");
    CHECK(first.source["frames"] == std::to_string(kThreeMinutes));

    // Speed 0 refused.
    CHECK(first.jobs[1]["status"] == "refused");
    CHECK(first.jobs[1]["message"] == "nothing to print at 1.00x");

    // The two prints: exact lengths, complete files, named as in 6.8.5, against the exact signal, gain unchanged,
    // the peak reported.
    struct Expect
    {
        int job;
        std::size_t frames;
        double rate;
        const char* bracket;
    };
    for (const Expect& e : {Expect{0, 8064000, 15.0 / 14.0, "[140-150bpm +119c Bbm 3A]"},
                            Expect{2, 9257143, 14.0 / 15.0, "[140-130.667bpm -119c Abm 1A]"}})
    {
        Fields job = first.jobs[static_cast<std::size_t>(e.job)];
        INFO(job["file"] << " " << job["message"]);
        REQUIRE(job["status"] == "done");
        CHECK(job["frames"] == std::to_string(e.frames));
        CHECK(job["format"] == "float32");
        const auto file = fromUtf8(job["file"]);
        CHECK(file.parent_path() == prints / "deck13");
        CHECK(utf8(file.filename()).find(e.bracket) != std::string::npos);
        CHECK(utf8(file.filename()).rfind("deck13 ", 0) == 0);

        const testaudio::WavFile wav = testaudio::readWav(file);
        CHECK(wav.headerComplete);
        CHECK(wav.format == testaudio::SampleFormat::Float32);
        REQUIRE(wav.audio.frames() == e.frames);

        // 20 s from the middle, and the last second, where the source's fade-out ends.
        const std::size_t middle = e.frames / 2;
        const Comparison mid = againstExact(wav.audio, source, e.rate, middle, middle + 20 * 48000);
        const Comparison tail = againstExact(wav.audio, source, e.rate, e.frames - 48000, e.frames);
        CAPTURE(mid.residual.rmsDbRelative(), mid.residual.peakDbRelative(), mid.gainDb, tail.residual.peakDb());
        CHECK(mid.residual.rmsDbRelative() <= kMaxRmsDb);
        CHECK(mid.residual.peakDbRelative() <= kMaxPeakDb);
        CHECK(tail.residual.peakDb() <= kMaxPeakDb);
        // Gain unchanged: the print's level is the exact signal's within 0.001 dB.
        CHECK(std::abs(mid.gainDb) < 0.001);
        CHECK(std::abs(std::stod(job["peak"]) - peakOf(wav.audio)) < 1e-8);
        CHECK(std::stod(job["sourceTruePeak"]) >= std::stod(job["sourceSamplePeak"]));
    }

    // Names never overwrite: the same request again keeps the first prints and adds new ones.
    const auto firstUp = fromUtf8(first.jobs[0].at("file"));
    const auto firstUpBytes = std::filesystem::file_size(firstUp);
    Result second = runRequest(dir, "second", request, hostErrors, assertions);
    REQUIRE(second.complete);
    REQUIRE(second.jobs.size() == 3);
    CHECK(second.jobs[0].at("status") == "done");
    CHECK(second.jobs[0].at("file") != first.jobs[0].at("file"));
    CHECK(second.jobs[2].at("file") != first.jobs[2].at("file"));
    CHECK(std::filesystem::file_size(firstUp) == firstUpBytes);
    std::size_t wavs = 0;
    for (const auto& entry : std::filesystem::directory_iterator(prints / "deck13"))
        wavs += entry.path().extension() == ".wav" ? 1u : 0u;
    CHECK(wavs == 4);

    // The 24-bit rule, chosen as "trim": a hot master (float samples beyond full scale) is trimmed by the
    // overshoot, the trim stated in the name, and nothing clips.
    const Source hot = makeSource(10 * 48000, 0.5, 77);  // peaks well past full scale
    const auto hotFile = dir / "hot.wav";
    writeSource(hotFile, hot, 10 * 48000);
    std::vector<std::string> hotRequest = request;
    hotRequest[0] = "source=" + utf8(hotFile);
    hotRequest[5] = "format=int24";
    hotRequest[7] = std::format("speeds={}", up);
    Result third = runRequest(dir, "third", hotRequest, hostErrors, assertions);
    REQUIRE(third.complete);
    REQUIRE(third.jobs.size() == 1);
    {
        Fields job = third.jobs[0];
        REQUIRE(job["status"] == "done");
        CHECK(job["format"] == "int24");
        const int trim = std::stoi(job["trimTenthsDb"]);
        CHECK(trim > 0);
        const auto file = fromUtf8(job["file"]);
        CHECK(utf8(file.filename()).find(std::format("[24b -{}.{}dB]", trim / 10, trim % 10)) != std::string::npos);
        CHECK(job["note"].rfind("24-bit would clip by ", 0) == 0);
        const testaudio::WavFile wav = testaudio::readWav(file);
        CHECK(wav.headerComplete);
        CHECK(wav.format == testaudio::SampleFormat::Int24);
        CHECK(peakOf(wav.audio) <= 8388607.0 / 8388608.0);
        CHECK(std::abs(std::stod(job["peak"]) - peakOf(wav.audio)) <= 1.0 / 8388608.0);
    }

    for (const auto& e : hostErrors)
        UNSCOPED_INFO(e);
    CHECK(hostErrors.empty());
    CHECK(assertions == 0);
}
