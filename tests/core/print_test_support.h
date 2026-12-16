#pragma once

// Helpers for the print tests (T1.08; DESIGN 6.8, 13.3 "Print"): scratch folders beside the test executable, a
// WAV header reader that does not load the samples, a sink that keeps what a resampler writes, and whole prints
// run in memory with a chosen partition of the source.

#include "spool_core/PrintWriter.h"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#endif

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace spool::test::print
{
    // The folder of the running test executable.
    inline std::filesystem::path exeDirectory()
    {
#if defined(_WIN32)
        std::wstring path(32768, L'\0');
        const DWORD n = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
        path.resize(n);
        return std::filesystem::path(path).parent_path();
#elif defined(__APPLE__)
        std::uint32_t size = 0;
        _NSGetExecutablePath(nullptr, &size);
        std::string path(size, '\0');
        if (_NSGetExecutablePath(path.data(), &size) != 0)
            return std::filesystem::current_path();
        path.resize(std::strlen(path.c_str()));
        std::error_code ec;
        const auto real = std::filesystem::canonical(path, ec);
        return (ec ? std::filesystem::path(path) : real).parent_path();
#else
        return std::filesystem::canonical("/proc/self/exe").parent_path();
#endif
    }

#if !defined(_WIN32)
    // The running test executable's file name.
    inline std::string exeName()
    {
#if defined(__APPLE__)
        std::uint32_t size = 0;
        _NSGetExecutablePath(nullptr, &size);
        std::string path(size, '\0');
        if (_NSGetExecutablePath(path.data(), &size) != 0)
            return {};
        path.resize(std::strlen(path.c_str()));
        return std::filesystem::path(path).filename().string();
#else
        return std::filesystem::canonical("/proc/self/exe").filename().string();
#endif
    }
#endif

    // <exe folder>\print-scratch\<name>, emptied and made.
    inline std::filesystem::path freshScratch(std::string_view name)
    {
        const auto dir = exeDirectory() / "print-scratch" / spool::print::pathFromUtf8(name);
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
        std::filesystem::create_directories(dir);
        return dir;
    }

    // The names of the files in a folder, sorted, as UTF-8.
    inline std::vector<std::string> filesIn(const std::filesystem::path& dir)
    {
        std::vector<std::string> names;
        for (const auto& entry : std::filesystem::directory_iterator(dir))
            names.push_back(spool::print::utf8FromPath(entry.path().filename()));
        std::sort(names.begin(), names.end());
        return names;
    }

    inline void writeTextFile(const std::filesystem::path& file, std::string_view text)
    {
        std::ofstream out(file, std::ios::binary);
        out.write(text.data(), static_cast<std::streamsize>(text.size()));
    }

    inline std::string readTextFile(const std::filesystem::path& file)
    {
        std::ifstream in(file, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }

    // The sizes a WAV header declares, read without loading the samples.
    struct Header
    {
        bool ok = false;
        std::uint64_t fileBytes = 0;
        std::uint32_t riffSize = 0;
        std::uint16_t formatTag = 0;
        std::uint16_t channels = 0;
        std::uint32_t sampleRate = 0;
        std::uint16_t bitsPerSample = 0;
        std::uint16_t blockAlign = 0;
        bool hasFact = false;
        std::uint32_t factFrames = 0;
        std::uint32_t dataSize = 0;
        std::uint64_t dataOffset = 0;
        std::vector<std::string> chunks; // in file order, up to and including "data"

        // The header describes the file exactly: the RIFF size is the file less 8, and the data chunk holds
        // whole frames up to the end (with the pad byte of an odd size).
        [[nodiscard]] bool complete() const
        {
            return ok && riffSize + std::uint64_t{8} == fileBytes && blockAlign != 0 && dataSize % blockAlign == 0
                && dataOffset + dataSize + (dataSize & 1u) == fileBytes;
        }
        [[nodiscard]] std::uint64_t frames() const { return blockAlign ? dataSize / blockAlign : 0; }
    };

    inline Header readHeader(const std::filesystem::path& file)
    {
        Header h;
        std::ifstream in(file, std::ios::binary);
        if (!in)
            return h;
        h.fileBytes = std::filesystem::file_size(file);
        std::vector<unsigned char> b(512, 0);
        in.read(reinterpret_cast<char*>(b.data()), static_cast<std::streamsize>(b.size()));
        const auto got = static_cast<std::size_t>(in.gcount());
        auto u16 = [&](std::size_t at) { return static_cast<std::uint16_t>(b[at] | (b[at + 1] << 8)); };
        auto u32 = [&](std::size_t at) {
            return static_cast<std::uint32_t>(b[at]) | (static_cast<std::uint32_t>(b[at + 1]) << 8)
                 | (static_cast<std::uint32_t>(b[at + 2]) << 16) | (static_cast<std::uint32_t>(b[at + 3]) << 24);
        };
        if (got < 12 || std::memcmp(b.data(), "RIFF", 4) != 0 || std::memcmp(b.data() + 8, "WAVE", 4) != 0)
            return h;
        h.riffSize = u32(4);
        std::size_t at = 12;
        while (at + 8 <= got)
        {
            const std::string tag(reinterpret_cast<const char*>(b.data() + at), 4);
            const std::uint32_t size = u32(at + 4);
            h.chunks.push_back(tag);
            if (tag == "fmt " && at + 8 + 16 <= got)
            {
                h.formatTag = u16(at + 8);
                h.channels = u16(at + 10);
                h.sampleRate = u32(at + 12);
                h.blockAlign = u16(at + 20);
                h.bitsPerSample = u16(at + 22);
            }
            else if (tag == "fact" && at + 12 <= got)
            {
                h.hasFact = true;
                h.factFrames = u32(at + 8);
            }
            else if (tag == "data")
            {
                h.dataSize = size;
                h.dataOffset = at + 8;
                h.ok = true;
                return h;
            }
            at += 8 + size + (size & 1u);
        }
        return h;
    }

    // A sink that keeps every frame it is given.
    class CollectSink final : public spool::print::FrameSink
    {
    public:
        explicit CollectSink(int channels) : channels_(channels) {}

        bool write(const float* const* channels, int frames) override
        {
            ++writes;
            largestWrite = std::max(largestWrite, frames);
            for (int c = 0; c < channels_; ++c)
                out[c].insert(out[c].end(), channels[c], channels[c] + frames);
            return true;
        }

        std::vector<float> out[2];
        int writes = 0;
        int largestWrite = 0;

    private:
        int channels_;
    };

    // A whole print in memory: the source pushed in pieces of the given sizes (cycled), then finished.
    struct MemoryPrint
    {
        std::vector<float> left;
        std::vector<float> right;
        double peak = 0.0;
        float maxSample = 0.0f;
        float minSample = 0.0f;
    };

    inline MemoryPrint printInMemory(std::span<const float> left, std::span<const float> right, double rate,
                                     std::span<const int> pieceSizes, int channels = 2)
    {
        spool::print::Resampler resampler(rate, channels);
        CollectSink sink(channels);
        std::size_t at = 0;
        std::size_t piece = 0;
        while (at < left.size())
        {
            const auto n = std::min<std::size_t>(static_cast<std::size_t>(pieceSizes[piece % pieceSizes.size()]),
                                                 left.size() - at);
            const float* ch[2] = {left.data() + at, channels == 2 ? right.data() + at : left.data() + at};
            resampler.push(ch, static_cast<int>(n), sink);
            at += n;
            ++piece;
        }
        resampler.finish(sink);
        MemoryPrint p;
        p.left = std::move(sink.out[0]);
        p.right = std::move(sink.out[1]);
        p.peak = resampler.peak();
        p.maxSample = resampler.maxSample();
        p.minSample = resampler.minSample();
        return p;
    }

    inline MemoryPrint printInMemory(std::span<const float> left, std::span<const float> right, double rate)
    {
        const int whole[] = {static_cast<int>(std::max<std::size_t>(left.size(), 1))};
        return printInMemory(left, right, rate, whole);
    }

    // Uniform noise in [-amplitude, amplitude) from splitmix64, as float.
    inline std::vector<float> floatNoise(std::size_t frames, double amplitude, std::uint64_t seed)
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
            const double u = static_cast<double>(z >> 11) * 0x1p-53;
            v = static_cast<float>(amplitude * (2.0 * u - 1.0));
        }
        return x;
    }
}
