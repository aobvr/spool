#pragma once

// Helpers for the Deck's in-process tests (label "deck"): scratch folders under the build tree, a log folder for one
// test, source files in every format the Print panel takes, and the print a file should give, made with spool_core's
// resampler from what JUCE decodes.

#include "spool_core/PrintWriter.h"
#include "spool_testaudio/Wav.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#if !JUCE_WINDOWS
#include <chrono>
#include <thread>

#include <unistd.h>

// The two Win32 calls the Deck's tests make, for macOS: the process id (which names a test's own settings lock) and a
// sleep of whole milliseconds.
inline unsigned long GetCurrentProcessId()
{
    return static_cast<unsigned long>(getpid());
}

inline void Sleep(unsigned long milliseconds)
{
    std::this_thread::sleep_for(std::chrono::milliseconds(milliseconds));
}
#endif

namespace spool::test::deck
{
    // Sets an environment variable of this process, as the code under test reads it (juce::SystemStats::
    // getEnvironmentVariable), or removes it when the value is empty.
    inline void setTestEnvironment(const char* name, const juce::String& value)
    {
       #if JUCE_WINDOWS
        _wputenv_s(juce::String(name).toWideCharPointer(), value.toWideCharPointer()); // empty removes it
       #else
        if (value.isEmpty())
            unsetenv(name);
        else
            setenv(name, value.toRawUTF8(), 1);
       #endif
    }

    // A path the tests only show, written the Windows way ("C:\\Prints\\beat"), for this platform: as it is on Windows;
    // on macOS without the drive and with '/' ("/Prints/beat"), since there a Windows path is not absolute (JUCE asserts
    // and takes it from the working folder).
    inline juce::String platformPath(const juce::String& windowsPath)
    {
       #if JUCE_WINDOWS
        return windowsPath;
       #else
        juce::String path = windowsPath;
        if (path.length() >= 2 && path[1] == ':')
            path = path.substring(2);
        return path.replaceCharacter('\\', '/');
       #endif
    }

    // <build>\plugins\deck\deck-test-out\<name>, emptied and made.
    inline juce::File freshDirectory(const char* name)
    {
        const juce::File dir = juce::File(SPOOL_DECK_TEST_DIR).getChildFile(name);
        dir.deleteRecursively();
        dir.createDirectory();
        return dir;
    }

    // SPOOL_LOG_DIR pointed at a fresh folder <build>\plugins\deck\deck-test-out\<name> for one test, and put back
    // after it. The log opens its file at the first line written while no file is open, in the folder named then.
    class LogFolder
    {
    public:
        explicit LogFolder(const char* name)
            : folder(freshDirectory(name)),
              previous(juce::SystemStats::getEnvironmentVariable("SPOOL_LOG_DIR", {}))
        {
            setTestEnvironment("SPOOL_LOG_DIR", folder.getFullPathName());
        }

        ~LogFolder()
        {
            setTestEnvironment("SPOOL_LOG_DIR", previous); // empty removes it
        }

        LogFolder(const LogFolder&) = delete;
        LogFolder& operator=(const LogFolder&) = delete;

        const juce::File folder;

    private:
        const juce::String previous;
    };

    inline std::vector<juce::File> filesIn(const juce::File& dir)
    {
        auto found = dir.findChildFiles(juce::File::findFiles, false, "*");
        found.sort();
        return std::vector<juce::File>(found.begin(), found.end());
    }

    using Channels = std::vector<std::vector<float>>;

    // Uniform noise from splitmix64, as float.
    inline std::vector<float> noise(std::size_t frames, double amplitude, std::uint64_t seed)
    {
        std::vector<float> x(frames);
        std::uint64_t state = seed;
        for (auto& v : x)
        {
            state += 0x9E3779B97F4A7C15ull;
            std::uint64_t z = state;
            z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
            z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
            z ^= z >> 31;
            v = static_cast<float>(amplitude * (2.0 * (static_cast<double>(z >> 11) * 0x1p-53) - 1.0));
        }
        return x;
    }

    // A tone under 10 ms raised-cosine fades.
    inline std::vector<float> tone(std::size_t frames, double rate, double hz, double amplitude)
    {
        std::vector<float> x(frames);
        const std::size_t fade = static_cast<std::size_t>(rate / 100.0);
        for (std::size_t n = 0; n < frames; ++n)
        {
            const std::size_t edge = std::min(n, frames - 1 - n);
            const double gain = edge >= fade ? 1.0 : 0.5 - 0.5 * std::cos(3.141592653589793 * static_cast<double>(edge) / fade);
            x[n] = static_cast<float>(gain * amplitude * std::sin(2.0 * 3.141592653589793 * hz * static_cast<double>(n) / rate));
        }
        return x;
    }

    inline void writeWav(const juce::File& file, const Channels& channels, double rate, testaudio::SampleFormat format)
    {
        testaudio::Audio audio;
        audio.sampleRate = rate;
        for (const auto& c : channels)
            audio.channels.emplace_back(c.begin(), c.end());
        testaudio::writeWav(std::filesystem::path(file.getFullPathName().toWideCharPointer()), audio, format);
    }

    // AIFF or FLAC through JUCE's own writers.
    inline void writeWithJuce(juce::AudioFormat& format, const juce::File& file, const Channels& channels, double rate, int bits)
    {
        file.deleteFile();
        std::unique_ptr<juce::OutputStream> stream = file.createOutputStream();
        REQUIRE(stream != nullptr);
        const auto options = juce::AudioFormatWriterOptions{}
                                 .withSampleRate(rate)
                                 .withNumChannels(static_cast<int>(channels.size()))
                                 .withBitsPerSample(bits);
        auto writer = format.createWriterFor(stream, options);
        REQUIRE(writer != nullptr);
        std::vector<const float*> pointers;
        for (const auto& c : channels)
            pointers.push_back(c.data());
        REQUIRE(writer->writeFromFloatArrays(pointers.data(), static_cast<int>(channels.size()),
                                             static_cast<int>(channels.front().size())));
    }

    // An MPEG-1 Layer III file made by hand, as no MP3 encoder is at hand: mono, 48 kHz, 128 kbit/s, frames of 384
    // bytes. Each granule codes one spectral line (line 40) as +1 in the count1 region with Huffman table B, so the
    // file decodes to a steady tone near 1.7 kHz. The level follows globalGain.
    inline void writeMp3(const juce::File& file, int frames, int globalGain)
    {
        juce::MemoryBlock bytes;
        for (int f = 0; f < frames; ++f)
        {
            unsigned char frame[384] = {};
            std::size_t bit = 0;
            auto put = [&](std::uint32_t value, int count) {
                for (int i = count - 1; i >= 0; --i, ++bit)
                    if ((value >> i) & 1u)
                        frame[bit / 8] |= static_cast<unsigned char>(0x80u >> (bit % 8));
            };
            // Header: sync, MPEG-1, Layer III, no CRC; 128 kbit/s, 48 kHz, no padding; mono.
            put(0xFFFB94C0u, 32);
            // Side information (17 bytes for mono): main data begins here; no private bits; no scfsi.
            put(0, 9);
            put(0, 5);
            put(0, 4);
            for (int granule = 0; granule < 2; ++granule)
            {
                put(45, 12);                  // part2_3_length: the 45 bits below
                put(0, 9);                    // big_values
                put(static_cast<std::uint32_t>(globalGain), 8);
                put(0, 4);                    // scalefac_compress: no scale factors
                put(0, 1);                    // window_switching_flag: long blocks
                put(0, 15);                   // table_select[3]
                put(0, 4);                    // region0_count
                put(0, 3);                    // region1_count
                put(0, 1);                    // preflag
                put(0, 1);                    // scalefac_scale
                put(1, 1);                    // count1table_select: table B, code = 15 - value
            }
            // Main data: per granule, ten all-zero quadruples (1111), then 1000 (0111) and its sign (+).
            for (int granule = 0; granule < 2; ++granule)
            {
                for (int q = 0; q < 10; ++q)
                    put(0xF, 4);
                put(0x7, 4);
                put(0, 1);
            }
            bytes.append(frame, sizeof(frame));
        }
        REQUIRE(file.replaceWithData(bytes.getData(), bytes.getSize()));
    }

    // Every channel of a file as JUCE's readers decode it (the Print service's own formats).
    inline Channels decode(const juce::File& file, double* rate = nullptr)
    {
        juce::AudioFormatManager formats;
        formats.registerFormat(new juce::WavAudioFormat(), true);
        formats.registerFormat(new juce::AiffAudioFormat(), false);
        formats.registerFormat(new juce::FlacAudioFormat(), false);
        formats.registerFormat(new juce::MP3AudioFormat(), false);
        const std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file));
        REQUIRE(reader != nullptr);
        Channels channels(reader->numChannels, std::vector<float>(static_cast<std::size_t>(reader->lengthInSamples)));
        std::vector<float*> pointers;
        for (auto& c : channels)
            pointers.push_back(c.data());
        REQUIRE(reader->read(pointers.data(), static_cast<int>(channels.size()), 0, static_cast<int>(reader->lengthInSamples)));
        if (rate != nullptr)
            *rate = reader->sampleRate;
        return channels;
    }

    // The print of decoded audio by spool_core's resampler, as floats.
    inline Channels resample(const Channels& source, double ratio)
    {
        const int channelCount = static_cast<int>(source.size());
        print::Resampler resampler(ratio, channelCount);
        class Collect final : public print::FrameSink
        {
        public:
            explicit Collect(int n) : out(static_cast<std::size_t>(n)) {}
            bool write(const float* const* ch, int frames) override
            {
                for (std::size_t c = 0; c < out.size(); ++c)
                    out[c].insert(out[c].end(), ch[c], ch[c] + frames);
                return true;
            }
            Channels out;
        } sink(channelCount);
        const float* pointers[2] = {source[0].data(), source[channelCount == 2 ? 1 : 0].data()};
        REQUIRE(resampler.push(pointers, static_cast<int>(source[0].size()), sink));
        REQUIRE(resampler.finish(sink));
        return sink.out;
    }

    inline testaudio::WavFile readWav(const juce::File& file)
    {
        return testaudio::readWav(std::filesystem::path(file.getFullPathName().toWideCharPointer()));
    }

    // The 24-bit code the writer makes for a sample: round(y * gain * 2^23), ties to even, as a fraction again.
    inline double int24Value(float y, double gain)
    {
        const double code = std::nearbyint(static_cast<double>(y) * gain * 8388608.0);
        return std::clamp(code, -8388608.0, 8388607.0) / 8388608.0;
    }
}
