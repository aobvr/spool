// The print file (T1.08; DESIGN 6.8.1, 6.8.5, 13.3 "Print", 13.4 #13):
//   - a .partial.wav with placeholder sizes while the stream runs; a complete header and the rename at the end;
//   - names never overwrite: a counter for the partial and for the final name, also when two prints of the
//     same name finish together;
//   - a killed writer (a real process, terminated) leaves only its .partial.wav, which is listed with its length;
//   - float32 as it is, int24 rounded to nearest with ties to even, the gain applied to int24 only;
//   - the 24-bit rule: trim by the overshoot in tenths of a dB, rounded up, so no sample clips, or float.

#include "print_test_support.h"

#include "spool_core/PrintWriter.h"
#include "spool_testaudio/Wav.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <string>
#include <vector>

#if !defined(_WIN32)
#include <chrono>
#include <cstdlib>
#include <thread>

#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;
#endif

using namespace spool;
using namespace spool::print;
using namespace spool::test::print;

namespace
{
    const WavSpec kFloatStereo{48000, 2, SampleFormat::Float32, 1.0};
    const WavSpec kInt24Stereo{48000, 2, SampleFormat::Int24, 1.0};

    bool writeNoise(PrintFile& file, std::size_t frames, std::uint64_t seed)
    {
        const auto left = floatNoise(frames, 0.5, seed);
        const auto right = floatNoise(frames, 0.5, seed + 1);
        const float* ch[2] = {left.data(), right.data()};
        return file.write(ch, static_cast<int>(frames));
    }

#if defined(_WIN32)
    constexpr const wchar_t* kChildDirVariable = L"SPOOL_PRINT_CHILD_DIR";
#else
    constexpr const char* kChildDirVariable = "SPOOL_PRINT_CHILD_DIR";
#endif
}

TEST_CASE("Print file: a partial while it is written, a complete header and the rename at the end", "[print]")
{
    const auto dir = freshScratch("rename");
    const auto left = floatNoise(10000, 0.5, 1);
    const auto right = floatNoise(10000, 0.5, 2);
    const float* ch[2] = {left.data(), right.data()};

    PrintFile file;
    REQUIRE(file.open(dir, "beat 2026-12-10 1412 [140-150bpm +119c]", kFloatStereo));
    CHECK(file.partialPath() == dir / "beat 2026-12-10 1412 [140-150bpm +119c].partial.wav");
    REQUIRE(file.write(ch, 4000));
    REQUIRE(file.write(ch, 0));
    const float* rest[2] = {left.data() + 4000, right.data() + 4000};
    REQUIRE(file.write(rest, 6000));

    // Until finish there is only the partial, and its sizes are placeholders.
    CHECK(filesIn(dir) == std::vector<std::string>{"beat 2026-12-10 1412 [140-150bpm +119c].partial.wav"});
    {
        const Header h = readHeader(file.partialPath());
        CHECK(h.ok);
        CHECK(h.riffSize == 0);
        CHECK(h.dataSize == 0);
        CHECK_FALSE(h.complete());
    }

    REQUIRE(file.finish());
    CHECK(file.finalPath() == dir / "beat 2026-12-10 1412 [140-150bpm +119c].wav");
    CHECK(filesIn(dir) == std::vector<std::string>{"beat 2026-12-10 1412 [140-150bpm +119c].wav"});
    CHECK(file.framesWritten() == 10000);

    const Header h = readHeader(file.finalPath());
    CHECK(h.complete());
    CHECK(h.formatTag == 3);  // WAVE_FORMAT_IEEE_FLOAT
    CHECK(h.bitsPerSample == 32);
    CHECK(h.hasFact);
    CHECK(h.factFrames == 10000);
    CHECK(h.chunks == std::vector<std::string>{"fmt ", "fact", "data"});  // no tempo metadata (6.8.5)
    CHECK(h.dataOffset == headerBytes(SampleFormat::Float32));

    const testaudio::WavFile wav = testaudio::readWav(file.finalPath());
    CHECK(wav.headerComplete);
    CHECK(wav.format == testaudio::SampleFormat::Float32);
    REQUIRE(wav.audio.frames() == 10000);
    bool same = true;
    for (std::size_t n = 0; n < 10000; ++n)
        same = same && wav.audio.channels[0][n] == left[n] && wav.audio.channels[1][n] == right[n];
    CHECK(same);
}

TEST_CASE("Print file: 24-bit samples are rounded to nearest, ties to even, with the gain", "[print]")
{
    const auto dir = freshScratch("int24");
    constexpr double lsb = 1.0 / 8388608.0;
    const std::vector<float> left = {0.0f, static_cast<float>(0.5 * lsb), static_cast<float>(1.5 * lsb),
                                     static_cast<float>(2.5 * lsb), static_cast<float>(-0.5 * lsb),
                                     static_cast<float>(-1.5 * lsb), 0.25f, -1.0f, 0.999f};
    const std::vector<float> right(left.size(), 0.5f);
    const float* ch[2] = {left.data(), right.data()};

    PrintFile file;
    REQUIRE(file.open(dir, "codes", kInt24Stereo));
    REQUIRE(file.write(ch, static_cast<int>(left.size())));
    REQUIRE(file.finish());
    CHECK(file.clippedSamples() == 0);
    const testaudio::WavFile wav = testaudio::readWav(file.finalPath());
    CHECK(wav.headerComplete);
    CHECK(wav.format == testaudio::SampleFormat::Int24);
    const std::vector<double> codes = {0, 0, 2, 2, 0, -2, 2097152, -8388608, std::nearbyint(0.999f * 8388608.0)};
    REQUIRE(wav.audio.frames() == left.size());
    for (std::size_t n = 0; n < left.size(); ++n)
    {
        CAPTURE(n);
        CHECK(wav.audio.channels[0][n] * 8388608.0 == codes[n]);
        CHECK(wav.audio.channels[1][n] == 0.5);
    }

    // With a gain (the 24-bit trim), and the clamp counted for what still does not fit.
    const std::vector<float> hot = {1.0f, -1.2f, 0.5f, std::numeric_limits<float>::quiet_NaN()};
    const float* hotCh[2] = {hot.data(), hot.data()};
    PrintFile trimmed;
    REQUIRE(trimmed.open(dir, "trimmed", {48000, 2, SampleFormat::Int24, 0.5}));
    REQUIRE(trimmed.write(hotCh, 4));
    REQUIRE(trimmed.finish());
    CHECK(trimmed.clippedSamples() == 2);  // the NaN on both channels, written as 0
    const testaudio::WavFile t = testaudio::readWav(trimmed.finalPath());
    CHECK(t.audio.channels[0][0] * 8388608.0 == 4194304.0);
    CHECK(t.audio.channels[0][1] * 8388608.0 == std::nearbyint(-1.2f * 0.5 * 8388608.0));
    CHECK(t.audio.channels[0][2] * 8388608.0 == 2097152.0);
    CHECK(t.audio.channels[0][3] == 0.0);

    PrintFile clamped;
    REQUIRE(clamped.open(dir, "clamped", kInt24Stereo));
    const std::vector<float> over = {1.0f, -1.5f};
    const float* overCh[2] = {over.data(), over.data()};
    REQUIRE(clamped.write(overCh, 2));
    REQUIRE(clamped.finish());
    CHECK(clamped.clippedSamples() == 4);
    const testaudio::WavFile c = testaudio::readWav(clamped.finalPath());
    CHECK(c.audio.channels[0][0] * 8388608.0 == 8388607.0);
    CHECK(c.audio.channels[0][1] * 8388608.0 == -8388608.0);

    // Float prints are written as they are: overs kept, the gain not applied.
    PrintFile floats;
    REQUIRE(floats.open(dir, "floats", {48000, 2, SampleFormat::Float32, 0.5}));
    const std::vector<float> f = {1.75f, -2.5f};
    const float* fCh[2] = {f.data(), f.data()};
    REQUIRE(floats.write(fCh, 2));
    REQUIRE(floats.finish());
    const testaudio::WavFile fw = testaudio::readWav(floats.finalPath());
    CHECK(fw.audio.channels[0][0] == 1.75);
    CHECK(fw.audio.channels[0][1] == -2.5);
}

TEST_CASE("Print file: mono 24-bit with an odd data size is padded and complete", "[print]")
{
    const auto dir = freshScratch("mono");
    const auto x = floatNoise(1001, 0.5, 3);
    const float* ch[1] = {x.data()};
    PrintFile file;
    REQUIRE(file.open(dir, "mono", {44100, 1, SampleFormat::Int24, 1.0}));
    REQUIRE(file.write(ch, 1001));
    REQUIRE(file.finish());
    const Header h = readHeader(file.finalPath());
    CHECK(h.complete());
    CHECK(h.dataSize == 3003);
    CHECK(h.fileBytes == 44u + 3003u + 1u);
    CHECK(h.sampleRate == 44100);
    const testaudio::WavFile wav = testaudio::readWav(file.finalPath());
    CHECK(wav.headerComplete);
    CHECK(wav.audio.frames() == 1001);
}

TEST_CASE("Print file: names never overwrite", "[print]")
{
    const auto dir = freshScratch("no overwrite");
    writeTextFile(dir / "beat.wav", "precious");
    writeTextFile(dir / "beat (2).wav", "also precious");
    writeTextFile(dir / "beat.partial.wav", "a crash's leftover");

    PrintFile file;
    REQUIRE(file.open(dir, "beat", kFloatStereo));
    CHECK(file.partialPath() == dir / "beat (2).partial.wav");
    REQUIRE(writeNoise(file, 1000, 5));
    REQUIRE(file.finish());
    CHECK(file.finalPath() == dir / "beat (3).wav");
    CHECK(readTextFile(dir / "beat.wav") == "precious");
    CHECK(readTextFile(dir / "beat (2).wav") == "also precious");
    CHECK(readTextFile(dir / "beat.partial.wav") == "a crash's leftover");
    CHECK(readHeader(dir / "beat (3).wav").complete());
}

TEST_CASE("Print file: two prints of the same name that finish together both keep their audio", "[print]")
{
    const auto dir = freshScratch("same name");
    PrintFile a;
    PrintFile b;
    REQUIRE(a.open(dir, "beat", kFloatStereo));
    REQUIRE(b.open(dir, "beat", kFloatStereo));
    CHECK(a.partialPath() == dir / "beat.partial.wav");
    CHECK(b.partialPath() == dir / "beat (2).partial.wav");
    REQUIRE(writeNoise(a, 3000, 7));
    REQUIRE(writeNoise(b, 5000, 9));
    REQUIRE(b.finish());
    REQUIRE(a.finish());
    CHECK(b.finalPath() == dir / "beat.wav");
    CHECK(a.finalPath() == dir / "beat (2).wav");
    CHECK(readHeader(b.finalPath()).frames() == 5000);
    CHECK(readHeader(a.finalPath()).frames() == 3000);
    CHECK(filesIn(dir) == std::vector<std::string>{"beat (2).wav", "beat.wav"});
}

TEST_CASE("Print file: abandon keeps the partial, discard and the destructor delete it", "[print]")
{
    const auto dir = freshScratch("stops");
    {
        PrintFile file;
        REQUIRE(file.open(dir, "abandoned", kFloatStereo));
        REQUIRE(writeNoise(file, 300000, 11));
        file.abandon();
        CHECK_FALSE(file.isOpen());
    }
    {
        PrintFile file;
        REQUIRE(file.open(dir, "discarded", kFloatStereo));
        REQUIRE(writeNoise(file, 1000, 13));
        file.discard();
    }
    {
        PrintFile file;
        REQUIRE(file.open(dir, "dropped", kFloatStereo));
        REQUIRE(writeNoise(file, 1000, 15));
    }
    CHECK(filesIn(dir) == std::vector<std::string>{"abandoned.partial.wav"});

    // The abandoned partial keeps every frame written, with its placeholder sizes.
    const Header h = readHeader(dir / "abandoned.partial.wav");
    CHECK(h.ok);
    CHECK(h.dataSize == 0);
    CHECK(h.fileBytes == headerBytes(SampleFormat::Float32) + 300000u * 8u);
    const testaudio::WavFile wav = testaudio::readWav(dir / "abandoned.partial.wav");
    CHECK_FALSE(wav.headerComplete);
    CHECK(wav.audio.frames() == 300000);
}

TEST_CASE("Print file: the partial of a print that was stopped is listed with its length", "[print]")
{
    const auto dir = freshScratch("partials");
    {
        PrintFile file;
        REQUIRE(file.open(dir, "beat", kInt24Stereo));
        REQUIRE(writeNoise(file, 48000, 17));
        file.abandon();
    }
    writeTextFile(dir / "notes.txt", "not a print");
    writeTextFile(dir / "garbage.partial.wav", "not a WAV");
    {
        PrintFile done;
        REQUIRE(done.open(dir, "done", kFloatStereo));
        REQUIRE(writeNoise(done, 100, 19));
        REQUIRE(done.finish());
    }

    const auto partials = findPartials(dir);
    REQUIRE(partials.size() == 2);
    CHECK(partials[0].path == dir / "beat.partial.wav");
    CHECK(partials[0].readable);
    CHECK(partials[0].frames == 48000);
    CHECK(partials[0].sampleRate == 48000);
    CHECK(partials[0].channels == 2);
    CHECK(partials[0].bitsPerSample == 24);
    CHECK(partials[0].seconds() == 1.0);
    CHECK(partials[1].path == dir / "garbage.partial.wav");
    CHECK_FALSE(partials[1].readable);
    CHECK(partials[1].frames == 0);

    CHECK(findPartials(dir / "missing").empty());
}

// Run only by the next test, in a child process: start a print, write enough for the data to reach the disk, then
// wait to be killed.
TEST_CASE("Print file: the child process that is killed", "[.print-child]")
{
#if defined(_WIN32)
    wchar_t buffer[4096];
    const DWORD n = GetEnvironmentVariableW(kChildDirVariable, buffer, 4096);
    if (n == 0 || n >= 4096)
        SKIP("run by the test of a killed writer");
    const std::filesystem::path dir(std::wstring(buffer, n));
#else
    const char* value = std::getenv(kChildDirVariable);
    if (value == nullptr || *value == '\0')
        SKIP("run by the test of a killed writer");
    const std::filesystem::path dir(value);
#endif

    Resampler resampler(15.0 / 14.0, 2);
    PrintFile file;
    REQUIRE(file.open(dir, "killed", kFloatStereo));
    const auto x = floatNoise(480000, 0.5, 23);
    const float* ch[2] = {x.data(), x.data()};
    REQUIRE(resampler.push(ch, 480000, file));
    writeTextFile(dir.parent_path() / "child-ready", "ready");
#if defined(_WIN32)
    Sleep(60000);
#else
    std::this_thread::sleep_for(std::chrono::seconds(60));
#endif
}

TEST_CASE("Print file: a killed writer leaves only a .partial.wav", "[print]")
{
    const auto base = freshScratch("killed");
    const auto dir = base / "prints";
    std::filesystem::create_directories(dir);

#if defined(_WIN32)
    std::wstring exe(32768, L'\0');
    exe.resize(GetModuleFileNameW(nullptr, exe.data(), static_cast<DWORD>(exe.size())));
    std::wstring commandLine = L"\"" + exe + L"\" \"Print file: the child process that is killed\"";

    REQUIRE(SetEnvironmentVariableW(kChildDirVariable, dir.c_str()));
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION child{};
    const BOOL started = CreateProcessW(exe.c_str(), commandLine.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                                        nullptr, nullptr, &startup, &child);
    SetEnvironmentVariableW(kChildDirVariable, nullptr);
    REQUIRE(started);

    // Wait until the child has written its audio, then kill it as a crash would.
    bool ready = false;
    for (int i = 0; i < 600 && !ready; ++i)
    {
        ready = std::filesystem::exists(base / "child-ready");
        if (!ready)
            Sleep(50);
    }
    TerminateProcess(child.hProcess, 99);
    WaitForSingleObject(child.hProcess, 10000);
    CloseHandle(child.hThread);
    CloseHandle(child.hProcess);
    REQUIRE(ready);
#else
    // The same run of this executable as a child, with the folder in its environment; SIGKILL is the crash.
    const std::string exe = (exeDirectory() / std::filesystem::path(spool::test::print::exeName())).string();
    std::string childName = "Print file: the child process that is killed";
    std::vector<std::string> environment;
    for (char** e = environ; *e != nullptr; ++e)
        if (std::string_view(*e).rfind(std::string(kChildDirVariable) + "=", 0) != 0)
            environment.emplace_back(*e);
    environment.push_back(std::string(kChildDirVariable) + "=" + dir.string());
    std::vector<char*> envp;
    for (auto& e : environment)
        envp.push_back(e.data());
    envp.push_back(nullptr);
    std::string exeArg = exe;
    char* argv[] = {exeArg.data(), childName.data(), nullptr};
    pid_t child = -1;
    const int spawned = posix_spawn(&child, exe.c_str(), nullptr, nullptr, argv, envp.data());
    REQUIRE(spawned == 0);

    // Wait until the child has written its audio, then kill it as a crash would.
    bool ready = false;
    for (int i = 0; i < 600 && !ready; ++i)
    {
        ready = std::filesystem::exists(base / "child-ready");
        if (!ready)
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    kill(child, SIGKILL);
    int status = 0;
    waitpid(child, &status, 0);
    REQUIRE(ready);
#endif

    CHECK(filesIn(dir) == std::vector<std::string>{"killed.partial.wav"});
    const Header h = readHeader(dir / "killed.partial.wav");
    CHECK(h.ok);
    CHECK_FALSE(h.complete());
    CHECK(h.riffSize == 0);
    CHECK(h.dataSize == 0);
    const auto partials = findPartials(dir);
    REQUIRE(partials.size() == 1);
    CHECK(partials[0].readable);
    CHECK(partials[0].frames > 0);
    CHECK(static_cast<std::uint64_t>(partials[0].frames) * 8u + headerBytes(SampleFormat::Float32) <= h.fileBytes);
}

TEST_CASE("Print file: a missing folder is an error, and RIFF's 4 GiB is the limit", "[print]")
{
    const auto dir = freshScratch("errors");
    PrintFile file;
    CHECK_FALSE(file.open(dir / "missing", "beat", kFloatStereo));
    CHECK_FALSE(file.error().empty());
    CHECK_FALSE(file.isOpen());

    CHECK(headerBytes(SampleFormat::Float32) == 58);
    CHECK(headerBytes(SampleFormat::Int24) == 44);
    CHECK(bytesPerFrame(SampleFormat::Float32, 2) == 8);
    CHECK(bytesPerFrame(SampleFormat::Int24, 2) == 6);
    CHECK(bytesPerFrame(SampleFormat::Int24, 1) == 3);
    // The RIFF size, the file less 8 bytes, must fit 32 bits.
    const std::int64_t floatMax = (0xFFFFFFFFll - (58 - 8)) / 8;
    CHECK(fitsInWav(floatMax, SampleFormat::Float32, 2));
    CHECK_FALSE(fitsInWav(floatMax + 1, SampleFormat::Float32, 2));
    const std::int64_t int24Max = (0xFFFFFFFFll - (44 - 8)) / 6;
    CHECK(fitsInWav(int24Max, SampleFormat::Int24, 2));
    CHECK_FALSE(fitsInWav(int24Max + 1, SampleFormat::Int24, 2));
    CHECK_FALSE(fitsInWav(-1, SampleFormat::Int24, 2));
}

TEST_CASE("Print file: the 24-bit rule", "[print]")
{
    // Fits: unity, 24-bit.
    {
        const Int24Decision d = decideInt24(0.5, -0.5, OversRule::Trim);
        CHECK(d.format == SampleFormat::Int24);
        CHECK(d.gain == 1.0);
        CHECK(d.trimTenthsDb == 0);
        CHECK_FALSE(d.wouldClip());
    }
    // -1.0 is a 24-bit code (-8,388,608); +1.0 is not (the largest is 8,388,607).
    CHECK(fitsInt24(0.5, -1.0, 1.0));
    CHECK_FALSE(fitsInt24(1.0, 0.0, 1.0));
    CHECK(fitsInt24(8388607.0 / 8388608.0, 0.0, 1.0));
    CHECK_FALSE(fitsInt24(8388607.5 / 8388608.0, 0.0, 1.0));  // a tie counts as a clip
    CHECK_FALSE(fitsInt24(0.0, -8388608.5 / 8388608.0, 1.0));
    CHECK(fitsInt24(2.0, -2.0, 0.49));
    {
        const Int24Decision d = decideInt24(1.0, 0.0, OversRule::Trim);
        CHECK(d.wouldClip());
        CHECK(d.trimTenthsDb == 1);
        CHECK(d.clipTenthsDb() == 1);
        CHECK(fitsInt24(1.0, 0.0, d.gain));
    }
    // 1.3 is 2.28 dB over: trimmed by 2.3 dB and named so; or written as float.
    {
        const Int24Decision d = decideInt24(1.3, -0.9, OversRule::Trim);
        CHECK(d.format == SampleFormat::Int24);
        CHECK(d.trimTenthsDb == 23);
        CHECK(d.trimDb() == 2.3);
        CHECK(d.gain == std::pow(10.0, -23.0 / 200.0));
        CHECK(std::abs(d.clipDb - 20.0 * std::log10(1.3 * 8388608.0 / 8388607.5)) < 1e-12);
        CHECK(d.clipTenthsDb() == 23);
        CHECK(fitsInt24(1.3, -0.9, d.gain));
    }
    {
        const Int24Decision d = decideInt24(1.3, -0.9, OversRule::Float);
        CHECK(d.format == SampleFormat::Float32);
        CHECK(d.gain == 1.0);
        CHECK(d.trimTenthsDb == 0);
        CHECK(d.clipTenthsDb() == 23);
        CHECK(d.wouldClip());
    }
    // The negative side counts too.
    CHECK(decideInt24(0.5, -1.6, OversRule::Trim).trimTenthsDb == 41);
    // The trim is the smallest whole tenth that fits, for any overshoot.
    for (double peak = 1.0001; peak < 4.0; peak *= 1.0137)
    {
        const Int24Decision d = decideInt24(peak, -peak * 0.7, OversRule::Trim);
        CAPTURE(peak, d.trimTenthsDb);
        CHECK(fitsInt24(peak, -peak * 0.7, d.gain));
        CHECK_FALSE(fitsInt24(peak, -peak * 0.7, std::pow(10.0, -(d.trimTenthsDb - 1) / 200.0)));
    }
}

TEST_CASE("Print file: a 24-bit print trimmed by the rule never clips", "[print]")
{
    const auto dir = freshScratch("trim never clips");
    auto x = floatNoise(48000, 0.9, 29);
    x[1000] = 1.31f;
    x[2000] = -1.4f;
    const double rate = 15.0 / 14.0;

    // The dry run measures the print's extremes; the same resampler writes the same samples.
    Resampler dry(rate, 2);
    NullSink nothing;
    const float* ch[2] = {x.data(), x.data()};
    REQUIRE(dry.push(ch, 48000, nothing));
    REQUIRE(dry.finish(nothing));
    const Int24Decision d = decideInt24(dry.maxSample(), dry.minSample(), OversRule::Trim);
    REQUIRE(d.wouldClip());

    Resampler wet(rate, 2);
    PrintFile file;
    REQUIRE(file.open(dir, "hot", {48000, 2, SampleFormat::Int24, d.gain}));
    REQUIRE(wet.push(ch, 48000, file));
    REQUIRE(wet.finish(file));
    REQUIRE(file.finish());
    CHECK(file.clippedSamples() == 0);
    CHECK(wet.maxSample() == dry.maxSample());
    CHECK(wet.minSample() == dry.minSample());
    const testaudio::WavFile wav = testaudio::readWav(file.finalPath());
    double hi = 0.0;
    double lo = 0.0;
    for (const auto& channel : wav.audio.channels)
        for (const double v : channel)
        {
            hi = std::max(hi, v);
            lo = std::min(lo, v);
        }
    CHECK(hi * 8388608.0 <= 8388607.0);
    CHECK(lo * 8388608.0 >= -8388608.0);
    // The trim is the smallest whole tenth of a dB that fits, so the fuller side ends within 0.1 dB of full scale.
    const double fullness = std::max(hi * 8388608.0 / 8388607.0, -lo);
    CHECK(fullness > std::pow(10.0, -0.1 / 20.0) - 1e-6);
}
