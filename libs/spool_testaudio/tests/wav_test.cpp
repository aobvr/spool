// Wav.h: float32 and int24 (and the other formats) read and written, headers checked, and the
// incomplete header of a writer that stopped early detected.

#include "spool_testaudio/Signals.h"
#include "spool_testaudio/Wav.h"

#include "TestHelpers.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace ta = spool::testaudio;

namespace
{
    // Little-endian byte building for hand-made files.
    struct Bytes
    {
        std::vector<std::byte> data;

        Bytes& tag(const char (&id)[5])
        {
            for (int i = 0; i < 4; ++i)
                data.push_back(static_cast<std::byte>(id[i]));
            return *this;
        }
        Bytes& u16(std::uint32_t v)
        {
            for (int i = 0; i < 2; ++i)
                data.push_back(static_cast<std::byte>((v >> (8 * i)) & 0xFF));
            return *this;
        }
        Bytes& u24(std::uint32_t v)
        {
            for (int i = 0; i < 3; ++i)
                data.push_back(static_cast<std::byte>((v >> (8 * i)) & 0xFF));
            return *this;
        }
        Bytes& u32(std::uint32_t v)
        {
            for (int i = 0; i < 4; ++i)
                data.push_back(static_cast<std::byte>((v >> (8 * i)) & 0xFF));
            return *this;
        }
        Bytes& raw(std::initializer_list<unsigned> values)
        {
            for (unsigned v : values)
                data.push_back(static_cast<std::byte>(v));
            return *this;
        }
    };

    std::uint32_t readU32(const std::vector<std::byte>& b, std::size_t at)
    {
        std::uint32_t v = 0;
        for (int i = 0; i < 4; ++i)
            v |= static_cast<std::uint32_t>(b[at + static_cast<std::size_t>(i)]) << (8 * i);
        return v;
    }

    std::uint32_t readU16(const std::vector<std::byte>& b, std::size_t at)
    {
        return static_cast<std::uint32_t>(b[at]) | (static_cast<std::uint32_t>(b[at + 1]) << 8);
    }

    std::string readTag(const std::vector<std::byte>& b, std::size_t at)
    {
        std::string s(4, ' ');
        for (std::size_t i = 0; i < 4; ++i)
            s[i] = static_cast<char>(b[at + i]);
        return s;
    }

    // The 14 bytes of the KSDATAFORMAT_SUBTYPE GUIDs after the format code.
    constexpr unsigned kGuidTail[14] = {0x00, 0x00, 0x00, 0x00, 0x10, 0x00, 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71};

    ta::Audio stereo(double rate, std::vector<double> left, std::vector<double> right)
    {
        ta::Audio a;
        a.sampleRate = rate;
        a.channels = {std::move(left), std::move(right)};
        return a;
    }

    bool sameBits(double a, double b)
    {
        return std::bit_cast<std::uint64_t>(a) == std::bit_cast<std::uint64_t>(b);
    }
}

TEST_CASE("float32 files round trip bit for bit", "[wav]")
{
    std::vector<float> values{0.0f,
                              -0.0f,
                              1.0f,
                              -1.0f,
                              2.5f,
                              -7.25f,
                              std::numeric_limits<float>::min(),
                              std::numeric_limits<float>::denorm_min(),
                              -std::numeric_limits<float>::denorm_min(),
                              std::numeric_limits<float>::max(),
                              0.1f,
                              1e-30f};
    const auto noise = ta::whiteNoise(1000, 1.0, 8);
    for (double v : noise)
        values.push_back(static_cast<float>(v));

    std::vector<double> left(values.begin(), values.end());
    std::vector<double> right(left.rbegin(), left.rend());
    const ta::Audio audio = stereo(48000.0, left, right);

    const auto bytes = ta::encodeWav(audio, ta::SampleFormat::Float32);
    const ta::WavFile file = ta::parseWav(bytes);
    CHECK(file.format == ta::SampleFormat::Float32);
    CHECK(file.headerComplete);
    CHECK(file.audio.sampleRate == 48000.0);
    REQUIRE(file.audio.channelCount() == 2);
    REQUIRE(file.audio.frames() == values.size());
    for (std::size_t i = 0; i < values.size(); ++i)
    {
        REQUIRE(sameBits(file.audio.channels[0][i], left[i]));
        REQUIRE(sameBits(file.audio.channels[1][i], right[i]));
    }

    // Written again, the bytes are the same.
    CHECK(ta::encodeWav(file.audio, ta::SampleFormat::Float32) == bytes);
}

TEST_CASE("the float32 header is complete and correct", "[wav]")
{
    const ta::Audio audio = stereo(44100.0, {0.5, -0.5, 0.25}, {0.0, 1.0, -1.0});
    const auto b = ta::encodeWav(audio, ta::SampleFormat::Float32);

    REQUIRE(b.size() == 12 + 26 + 12 + 8 + 24);
    CHECK(readTag(b, 0) == "RIFF");
    CHECK(readU32(b, 4) == b.size() - 8);
    CHECK(readTag(b, 8) == "WAVE");
    CHECK(readTag(b, 12) == "fmt ");
    CHECK(readU32(b, 16) == 18);
    CHECK(readU16(b, 20) == 3);      // WAVE_FORMAT_IEEE_FLOAT
    CHECK(readU16(b, 22) == 2);      // channels
    CHECK(readU32(b, 24) == 44100);  // sample rate
    CHECK(readU32(b, 28) == 44100 * 8);
    CHECK(readU16(b, 32) == 8);      // block align
    CHECK(readU16(b, 34) == 32);     // bits
    CHECK(readU16(b, 36) == 0);      // cbSize
    CHECK(readTag(b, 38) == "fact");
    CHECK(readU32(b, 42) == 4);
    CHECK(readU32(b, 46) == 3);      // frames
    CHECK(readTag(b, 50) == "data");
    CHECK(readU32(b, 54) == 24);
    CHECK(readU32(b, 58) == std::bit_cast<std::uint32_t>(0.5f)); // interleaved: L0 first
    CHECK(readU32(b, 62) == std::bit_cast<std::uint32_t>(0.0f)); // then R0
}

TEST_CASE("int24 files hold 24-bit values exactly and round the rest to nearest", "[wav]")
{
    constexpr double lsb = 1.0 / 8388608.0;
    std::vector<double> exact{0.0, lsb, -lsb, 8388607.0 * lsb, -1.0, 0.5, -0.25 + lsb};
    std::uint64_t state = 99;
    for (int i = 0; i < 1000; ++i)
        exact.push_back((std::floor(ta::nextUniform(state) * 16777216.0) - 8388608.0) * lsb);

    ta::Audio audio;
    audio.sampleRate = 96000.0;
    audio.channels = {exact};
    std::size_t clipped = 99;
    const auto bytes = ta::encodeWav(audio, ta::SampleFormat::Int24, &clipped);
    CHECK(clipped == 0);
    CHECK(readU16(bytes, 20) == 1); // WAVE_FORMAT_PCM
    CHECK(readU16(bytes, 34) == 24);
    const ta::WavFile file = ta::parseWav(bytes);
    CHECK(file.format == ta::SampleFormat::Int24);
    CHECK(file.headerComplete);
    REQUIRE(file.audio.frames() == exact.size());
    CHECK(file.audio.channels[0] == exact);

    // Ties to even, and clipping at the format's range.
    ta::Audio edge;
    edge.sampleRate = 48000.0;
    edge.channels = {{0.5 * lsb, 1.5 * lsb, -2.5 * lsb, 0.6 * lsb, 1.0, -1.0, 2.0, -1.5}};
    const ta::WavFile back = ta::parseWav(ta::encodeWav(edge, ta::SampleFormat::Int24, &clipped));
    CHECK(clipped == 3); // 1.0, 2.0 and -1.5; -1.0 fits exactly
    const std::vector<double> expected{0.0, 2.0 * lsb, -2.0 * lsb, lsb, 8388607.0 * lsb, -1.0, 8388607.0 * lsb, -1.0};
    CHECK(back.audio.channels[0] == expected);
}

TEST_CASE("int16 and float64 files round trip", "[wav]")
{
    const auto noise = ta::whiteNoise(500, 0.9, 4);

    ta::Audio audio;
    audio.sampleRate = 22050.0;
    audio.channels = {noise};
    const ta::WavFile f64 = ta::parseWav(ta::encodeWav(audio, ta::SampleFormat::Float64));
    CHECK(f64.format == ta::SampleFormat::Float64);
    CHECK(f64.audio.channels[0] == noise);

    const ta::WavFile i16 = ta::parseWav(ta::encodeWav(audio, ta::SampleFormat::Int16));
    CHECK(i16.format == ta::SampleFormat::Int16);
    double worst = 0.0;
    for (std::size_t i = 0; i < noise.size(); ++i)
        worst = std::max(worst, std::abs(i16.audio.channels[0][i] - noise[i]));
    CHECK(worst <= 0.5 / 32768.0);
}

TEST_CASE("WAVE_FORMAT_EXTENSIBLE files are read", "[wav]")
{
    // 24-bit PCM in 3-byte containers, two channels, two frames.
    Bytes ext24;
    ext24.tag("RIFF").u32(4 + 8 + 40 + 8 + 12).tag("WAVE");
    ext24.tag("fmt ").u32(40).u16(0xFFFE).u16(2).u32(48000).u32(48000 * 6).u16(6).u16(24).u16(22).u16(24).u32(3);
    ext24.u16(1).raw({kGuidTail[0], kGuidTail[1], kGuidTail[2], kGuidTail[3], kGuidTail[4], kGuidTail[5], kGuidTail[6],
                      kGuidTail[7], kGuidTail[8], kGuidTail[9], kGuidTail[10], kGuidTail[11], kGuidTail[12],
                      kGuidTail[13]});
    ext24.tag("data").u32(12).u24(0x400000).u24(0xC00000).u24(0x000001).u24(0xFFFFFF);
    const ta::WavFile a = ta::parseWav(ext24.data);
    CHECK(a.extensible);
    CHECK(a.format == ta::SampleFormat::Int24);
    CHECK(a.headerComplete);
    REQUIRE(a.audio.frames() == 2);
    CHECK(a.audio.channels[0] == std::vector<double>{0.5, 1.0 / 8388608.0});
    CHECK(a.audio.channels[1] == std::vector<double>{-0.5, -1.0 / 8388608.0});

    // 32-bit float through the extensible header.
    Bytes extFloat;
    extFloat.tag("RIFF").u32(4 + 8 + 40 + 8 + 8).tag("WAVE");
    extFloat.tag("fmt ").u32(40).u16(0xFFFE).u16(1).u32(44100).u32(44100 * 4).u16(4).u16(32).u16(22).u16(32).u32(4);
    extFloat.u16(3).raw({kGuidTail[0], kGuidTail[1], kGuidTail[2], kGuidTail[3], kGuidTail[4], kGuidTail[5],
                         kGuidTail[6], kGuidTail[7], kGuidTail[8], kGuidTail[9], kGuidTail[10], kGuidTail[11],
                         kGuidTail[12], kGuidTail[13]});
    extFloat.tag("data").u32(8).u32(std::bit_cast<std::uint32_t>(0.75f)).u32(std::bit_cast<std::uint32_t>(-2.0f));
    const ta::WavFile b = ta::parseWav(extFloat.data);
    CHECK(b.format == ta::SampleFormat::Float32);
    CHECK(b.audio.channels[0] == std::vector<double>{0.75, -2.0});

    // 24 valid bits in 32-bit containers read as 32-bit integers.
    Bytes ext32;
    ext32.tag("RIFF").u32(4 + 8 + 40 + 8 + 4).tag("WAVE");
    ext32.tag("fmt ").u32(40).u16(0xFFFE).u16(1).u32(48000).u32(48000 * 4).u16(4).u16(32).u16(22).u16(24).u32(4);
    ext32.u16(1).raw({kGuidTail[0], kGuidTail[1], kGuidTail[2], kGuidTail[3], kGuidTail[4], kGuidTail[5], kGuidTail[6],
                      kGuidTail[7], kGuidTail[8], kGuidTail[9], kGuidTail[10], kGuidTail[11], kGuidTail[12],
                      kGuidTail[13]});
    ext32.tag("data").u32(4).u32(0xC0000000u);
    const ta::WavFile c = ta::parseWav(ext32.data);
    CHECK(c.format == ta::SampleFormat::Int32);
    CHECK(c.audio.channels[0] == std::vector<double>{-0.5});
}

TEST_CASE("unknown chunks, odd sizes and 8-bit PCM are handled", "[wav]")
{
    Bytes b;
    b.tag("RIFF").u32(4 + 8 + 16 + 8 + 3 + 1 + 8 + 3 + 1).tag("WAVE");
    b.tag("fmt ").u32(16).u16(1).u16(1).u32(8000).u32(8000).u16(1).u16(8);
    b.tag("LIST").u32(3).raw({'a', 'b', 'c', 0}); // odd size, then its pad byte
    b.tag("data").u32(3).raw({128, 255, 0, 0});    // three samples, then the pad byte
    const ta::WavFile f = ta::parseWav(b.data);
    CHECK(f.format == ta::SampleFormat::Int8);
    CHECK(f.headerComplete);
    CHECK(f.audio.sampleRate == 8000.0);
    CHECK(f.audio.channels[0] == std::vector<double>{0.0, 127.0 / 128.0, -1.0});
}

TEST_CASE("an incomplete header is reported and the samples present are read", "[wav]")
{
    ta::Audio audio;
    audio.sampleRate = 48000.0;
    audio.channels = {{0.1, 0.2, 0.3, 0.4}, {-0.1, -0.2, -0.3, -0.4}};
    const auto good = ta::encodeWav(audio, ta::SampleFormat::Float32);
    const std::size_t dataSizeAt = good.size() - 32 - 4;

    SECTION("a data size larger than what follows")
    {
        auto bytes = good;
        bytes.resize(bytes.size() - 12); // one and a half frames missing
        const ta::WavFile f = ta::parseWav(bytes);
        CHECK_FALSE(f.headerComplete);
        CHECK_FALSE(f.headerProblem.empty());
        REQUIRE(f.audio.frames() == 2); // whole frames only
        CHECK(f.audio.channels[1][1] == static_cast<double>(-0.2f));
    }
    SECTION("placeholder sizes of a writer that stopped")
    {
        auto bytes = good;
        for (std::size_t at : {std::size_t{4}, dataSizeAt})
            for (std::size_t i = 0; i < 4; ++i)
                bytes[at + i] = std::byte{0};
        const ta::WavFile f = ta::parseWav(bytes);
        CHECK_FALSE(f.headerComplete);
        CHECK(f.audio.frames() == 4);
        CHECK(f.audio.channels[0][3] == static_cast<double>(0.4f));
    }
    SECTION("a streaming placeholder of 0xFFFFFFFF")
    {
        auto bytes = good;
        for (std::size_t i = 0; i < 4; ++i)
            bytes[dataSizeAt + i] = std::byte{0xFF};
        const ta::WavFile f = ta::parseWav(bytes);
        CHECK_FALSE(f.headerComplete);
        CHECK(f.audio.frames() == 4);
    }
    SECTION("a RIFF size that does not match the file")
    {
        auto bytes = good;
        bytes.push_back(std::byte{0}); // trailing junk after the last chunk
        bytes.push_back(std::byte{0});
        const ta::WavFile f = ta::parseWav(bytes);
        CHECK_FALSE(f.headerComplete);
        CHECK(f.audio.frames() == 4);
    }
}

TEST_CASE("files that are not supported WAV files are refused", "[wav]")
{
    const std::vector<std::byte> empty;
    CHECK_THROWS_AS(ta::parseWav(empty), ta::WavError);

    Bytes notWave;
    notWave.tag("RIFF").u32(4).tag("AVI ");
    CHECK_THROWS_AS(ta::parseWav(notWave.data), ta::WavError);

    Bytes adpcm;
    adpcm.tag("RIFF").u32(4 + 8 + 16 + 8).tag("WAVE");
    adpcm.tag("fmt ").u32(16).u16(2).u16(1).u32(8000).u32(4000).u16(256).u16(4);
    adpcm.tag("data").u32(0);
    CHECK_THROWS_AS(ta::parseWav(adpcm.data), ta::WavError);

    Bytes noData;
    noData.tag("RIFF").u32(4 + 8 + 16).tag("WAVE");
    noData.tag("fmt ").u32(16).u16(1).u16(1).u32(8000).u32(16000).u16(2).u16(16);
    CHECK_THROWS_AS(ta::parseWav(noData.data), ta::WavError);

    Bytes noFormat;
    noFormat.tag("RIFF").u32(4 + 8 + 2).tag("WAVE").tag("data").u32(2).u16(0);
    CHECK_THROWS_AS(ta::parseWav(noFormat.data), ta::WavError);

    ta::Audio ragged;
    ragged.sampleRate = 48000.0;
    ragged.channels = {{0.0, 0.0}, {0.0}};
    CHECK_THROWS_AS(ta::encodeWav(ragged, ta::SampleFormat::Float32), ta::WavError);

    ta::Audio fractionalRate;
    fractionalRate.sampleRate = 44100.5;
    fractionalRate.channels = {{0.0}};
    CHECK_THROWS_AS(ta::encodeWav(fractionalRate, ta::SampleFormat::Float32), ta::WavError);
}

TEST_CASE("writeWav and readWav go through a file", "[wav]")
{
    const auto dir = spool::testaudio::test::scratchDirectory("wav");
    ta::Audio audio;
    audio.sampleRate = 48000.0;
    audio.channels = {ta::sine(4800, 48000.0, 1000.0, 0.5), ta::sine(4800, 48000.0, 1500.0, 0.25)};
    for (auto& channel : audio.channels)
        for (double& v : channel)
            v = static_cast<double>(static_cast<float>(v));

    const auto path = dir / "two tones.wav";
    CHECK(ta::writeWav(path, audio, ta::SampleFormat::Float32) == 0);
    const ta::WavFile file = ta::readWav(path);
    CHECK(file.fileBytes == std::filesystem::file_size(path));
    CHECK(file.headerComplete);
    CHECK(file.audio.channels == audio.channels);

    CHECK_THROWS_AS(ta::readWav(dir / "missing.wav"), ta::WavError);
}

TEST_CASE("format names parse and print", "[wav]")
{
    for (auto format : {ta::SampleFormat::Int8, ta::SampleFormat::Int16, ta::SampleFormat::Int24,
                        ta::SampleFormat::Int32, ta::SampleFormat::Float32, ta::SampleFormat::Float64})
        CHECK(ta::parseFormatName(ta::formatName(format)) == format);
    CHECK(ta::formatName(ta::SampleFormat::Int24) == "int24");
    CHECK(ta::bitsPerSample(ta::SampleFormat::Float32) == 32);
    CHECK_FALSE(ta::parseFormatName("pcm24").has_value());
}
