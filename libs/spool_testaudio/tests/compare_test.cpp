// Compare.h: the band-limited comparison behind `spool_wavtool compare`.

#include "spool_testaudio/Compare.h"
#include "spool_testaudio/Filters.h"
#include "spool_testaudio/Json.h"
#include "spool_testaudio/Signals.h"
#include "spool_testaudio/Wav.h"

#include "TestHelpers.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace ta = spool::testaudio;

namespace
{
    constexpr double kRate = 48000.0;
    constexpr std::size_t kFrames = 65536;
    const ta::Gate kGate{50000.0, 4096.0, 4096.0};
    constexpr double kMinusInfinity = -std::numeric_limits<double>::infinity();

    // x delayed by whole samples with zeros shifted in: silence first, and x's last samples cut off.
    std::vector<double> zeroFilled(const std::vector<double>& x, std::size_t delay)
    {
        std::vector<double> y(x.size(), 0.0);
        std::copy(x.begin(), x.end() - static_cast<std::ptrdiff_t>(delay), y.begin() + static_cast<std::ptrdiff_t>(delay));
        return y;
    }

    // Two channels of broadband material (partials up to 18 kHz), starting 2000 samples in.
    ta::Audio material(double delay)
    {
        ta::Audio audio;
        audio.sampleRate = kRate;
        for (std::uint64_t seed : {1u, 2u})
        {
            const auto parts = ta::randomPartials(48, 30.0, 18000.0, 0.3, seed);
            audio.channels.push_back(ta::partials(kFrames, kRate, parts, 2000.0 + delay, kGate));
        }
        return audio;
    }

    ta::Audio asFloat32(ta::Audio audio)
    {
        for (auto& channel : audio.channels)
            for (double& v : channel)
                v = static_cast<double>(static_cast<float>(v));
        return audio;
    }
}

TEST_CASE("T1.02 check: the residual of identical files is at the -inf floor", "[compare]")
{
    const auto dir = spool::testaudio::test::scratchDirectory("compare-identical");
    const ta::Audio audio = asFloat32(material(0.0));
    ta::writeWav(dir / "a.wav", audio, ta::SampleFormat::Float32);
    ta::writeWav(dir / "b.wav", audio, ta::SampleFormat::Float32);
    const ta::WavFile a = ta::readWav(dir / "a.wav");
    const ta::WavFile b = ta::readWav(dir / "b.wav");

    SECTION("as they are")
    {
        const ta::Comparison c = ta::compare(a.audio, b.audio);
        CHECK(c.overall.exact());
        CHECK(c.overall.peakDb() == -std::numeric_limits<double>::infinity());
        CHECK(c.overall.rmsDb() == -std::numeric_limits<double>::infinity());
        CHECK(c.range.size() == kFrames);
    }
    SECTION("low-passed at 18 kHz and aligned to a fraction of a sample")
    {
        ta::CompareOptions options;
        options.lowpassHz = 18000.0;
        options.align = ta::AlignMode::Subsample;
        const ta::Comparison c = ta::compare(a.audio, b.audio, options);
        CHECK(c.alignment.lag == 0.0);
        CHECK(c.overall.exact());
        CHECK(c.overall.rmsDb() == -std::numeric_limits<double>::infinity());
        for (const auto& channel : c.channels)
            CHECK(channel.residual.exact());
    }
}

TEST_CASE("a band-limited comparison aligns a fractional delay away", "[compare]")
{
    ta::CompareOptions options;
    options.lowpassHz = 18000.0;
    options.align = ta::AlignMode::Subsample;
    const ta::Comparison c = ta::compare(material(0.0), material(0.37), options);
    CHECK(std::abs(c.alignment.lag - 0.37) < 1e-6);
    CHECK(c.overall.rmsDb() < -110.0);
    CHECK(c.overall.peakDb() < -100.0);
    REQUIRE(c.channels.size() == 2);
    CHECK(std::abs(c.channels[0].gainDb) < 1e-6);

    // The compared range leaves out the low-pass's edges and the shift's reach.
    const std::size_t half = ta::measurementLowpass(kRate).halfLength();
    CHECK(c.lowpassTaps == 2 * half + 1);
    CHECK(c.range.begin >= half + 63);
    CHECK(c.range.end <= kFrames - half - 64);
    CHECK(c.range.size() > kFrames - 2 * half - 2 * 64 - 2);

    // Without the alignment the delay is all residual.
    options.align = ta::AlignMode::None;
    CHECK(ta::compare(material(0.0), material(0.37), options).overall.rmsDb() > -40.0);
}

TEST_CASE("skipStart and skipEnd shrink the compared range", "[compare]")
{
    ta::CompareOptions options;
    options.skipStart = 1000;
    options.skipEnd = 500;
    const ta::Comparison c = ta::compare(material(0.0), material(0.0), options);
    CHECK(c.range.begin == 1000);
    CHECK(c.range.end == kFrames - 500);
}

TEST_CASE("the comparison reports the gain from the reference to the test", "[compare]")
{
    const ta::Audio reference = material(0.0);
    ta::Audio test = reference;
    for (auto& channel : test.channels)
        for (double& v : channel)
            v *= 0.5;
    const ta::Comparison c = ta::compare(reference, test);
    CHECK(std::abs(c.channels[0].gainDb - 20.0 * std::log10(0.5)) < 1e-9);
    CHECK(std::abs(c.overall.rmsDbRelative() - 20.0 * std::log10(0.5)) < 1e-9);
    CHECK(std::abs(c.channels[1].test.rms - 0.5 * c.channels[1].reference.rms) < 1e-12);
}

TEST_CASE("one channel compares through the Samples overload", "[compare]")
{
    const auto x = ta::sine(10000, kRate, 1000.0, 0.5);
    const ta::Comparison c = ta::compare(x, x, kRate);
    CHECK(c.overall.exact());
    CHECK(c.channels.size() == 1);
}

TEST_CASE("mismatched files are refused", "[compare]")
{
    const ta::Audio a = material(0.0);
    ta::Audio otherRate = a;
    otherRate.sampleRate = 44100.0;
    CHECK_THROWS_AS(ta::compare(a, otherRate), std::invalid_argument);

    ta::Audio mono = a;
    mono.channels.pop_back();
    CHECK_THROWS_AS(ta::compare(a, mono), std::invalid_argument);

    ta::Audio tiny;
    tiny.sampleRate = kRate;
    tiny.channels = {std::vector<double>(100, 0.0), std::vector<double>(100, 0.0)};
    ta::CompareOptions options;
    options.lowpassHz = 18000.0;
    CHECK_THROWS_AS(ta::compare(tiny, tiny, options), std::invalid_argument);
}

TEST_CASE("the comparison writes its JSON report", "[compare]")
{
    ta::CompareOptions options;
    options.lowpassHz = 18000.0;
    options.align = ta::AlignMode::Subsample;

    ta::JsonWriter exact;
    exact.beginObject();
    ta::writeComparisonJson(exact, ta::compare(material(0.0), material(0.0), options), options);
    exact.endObject();
    const std::string& text = exact.str();
    CHECK(text.find("\"exact\": true") != std::string::npos);
    CHECK(text.find("\"rms_dbfs\": null") != std::string::npos);
    CHECK(text.find("\"lag\": 0") != std::string::npos);
    CHECK(text.find("\"lowpass\": {") != std::string::npos);
    CHECK(text.find("\"channels\": [") != std::string::npos);

    ta::JsonWriter shifted;
    shifted.beginObject();
    ta::writeComparisonJson(shifted, ta::compare(material(0.0), material(0.37), options), options);
    shifted.endObject();
    CHECK(shifted.str().find("\"exact\": false") != std::string::npos);
    const std::string lagKey = "\"lag\": ";
    const auto at = shifted.str().find(lagKey);
    REQUIRE(at != std::string::npos);
    CHECK(std::abs(std::stod(shifted.str().substr(at + lagKey.size(), 30)) - 0.37) < 1e-6);

    // The members added for T1.02 #1 and #2.
    CHECK(shifted.str().find("\"expected_lag\": 0") != std::string::npos);
    const std::string refinedKey = "\"refined_lag\": ";
    const auto refinedAt = shifted.str().find(refinedKey);
    REQUIRE(refinedAt != std::string::npos);
    CHECK(std::abs(std::stod(shifted.str().substr(refinedAt + refinedKey.size(), 30)) - 0.37) < 1e-6);
    CHECK(shifted.str().find("\"windowed\": true") != std::string::npos);
    CHECK(shifted.str().find("\"whole_sample_shift\": false") != std::string::npos);
}

TEST_CASE("T1.02 #1: a whole-sample delay of a tone running through both file edges compares to an exact null",
          "[compare]")
{
    // 440 Hz at full level from the first sample to the last, then the same 66 samples late with
    // zeros shifted in. Before the fix the alignment found 65.9991 and left -79.7 dBFS peak.
    const auto x = ta::sine(48000, kRate, 440.0, 0.5, 0.3);
    ta::CompareOptions options;
    options.align = ta::AlignMode::Subsample;
    const ta::Comparison c = ta::compare(x, zeroFilled(x, 66), kRate, options);
    CHECK(c.alignment.lag == 66.0);
    CHECK(c.overall.exact());
    CHECK(c.overall.peakDb() == kMinusInfinity);
    CHECK(c.overall.rmsDb() == kMinusInfinity);
    CHECK(c.range.size() == x.size() - 66);
}

TEST_CASE("T1.02 #2: compare searches around an expected lag", "[compare]")
{
    // A steady 440 Hz tone and the same tone 66 samples late, with its earlier content before the
    // start: 66 is past half the tone's period, so the search is centred on it.
    const auto x = ta::sine(48000, kRate, 440.0, 0.5, 0.3);
    const auto y = ta::sine(48000, kRate, 440.0, 0.5, 0.3, 66.0);
    ta::CompareOptions options;
    options.align = ta::AlignMode::Subsample;
    options.maxLag = 50;
    options.expectedLag = 66;
    const ta::Comparison c = ta::compare(x, y, kRate, options);
    CHECK(c.alignment.lag == 66.0);
    CHECK(c.overall.exact());

    ta::JsonWriter json;
    json.beginObject();
    ta::writeComparisonJson(json, c, options);
    json.endObject();
    CHECK(json.str().find("\"expected_lag\": 66") != std::string::npos);
    CHECK(json.str().find("\"max_lag\": 50") != std::string::npos);
}

TEST_CASE("compare takes the whole-sample shift next to a subsample lag only if it is no worse", "[compare]")
{
    ta::CompareOptions options;
    options.align = ta::AlignMode::Subsample;

    SECTION("full-band noise 66 samples late: the refined lag is a hair off and the whole shift nulls")
    {
        // White noise reaches Nyquist, where the band-limited refinement is least accurate.
        const auto noise = ta::whiteNoise(48000, 0.5, 11);
        const ta::Comparison c = ta::compare(noise, zeroFilled(noise, 66), kRate, options);
        CHECK(c.alignment.refinedLag != 66.0);
        CHECK(std::abs(c.alignment.refinedLag - 66.0) < 1e-3);
        CHECK(c.wholeSampleShift);
        CHECK(c.alignment.lag == 66.0);
        CHECK(c.overall.exact());

        options.wholeSampleTolerance = 0.0; // the check turned off
        const ta::Comparison off = ta::compare(noise, zeroFilled(noise, 66), kRate, options);
        CHECK_FALSE(off.wholeSampleShift);
        CHECK(off.alignment.lag == off.alignment.refinedLag);
        CHECK_FALSE(off.overall.exact());
    }
    SECTION("a true delay of 66.0005 samples keeps its subsample lag")
    {
        options.lowpassHz = 18000.0;
        const ta::Comparison c = ta::compare(material(0.0), material(66.0005), options);
        CHECK_FALSE(c.wholeSampleShift);
        CHECK(std::abs(c.alignment.lag - 66.0005) < 1e-9);
        CHECK(c.overall.rmsDb() < -110.0);
    }
}
