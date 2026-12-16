#pragma once

// File fixtures for the key and tempo analysis tests (T3.06; DESIGN 9.6): scratch folders in the build tree, and WAV,
// AIFF, ID3v2 and FLAC bytes built by hand. The synthetic audio is in analysis_test_signals.h.

#include "analysis_test_signals.h"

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

#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace spool::test::analysis
{
    // ---- files ----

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

    // <exe folder>\analysis-scratch\<name>, emptied and made: inside the build tree.
    inline std::filesystem::path freshScratch(std::string_view name)
    {
        const auto dir = exeDirectory() / "analysis-scratch" / std::filesystem::path(std::string(name));
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
        std::filesystem::create_directories(dir);
        return dir;
    }

    using Bytes = std::vector<std::uint8_t>;

    inline void put(Bytes& b, std::string_view text)
    {
        b.insert(b.end(), text.begin(), text.end());
    }

    inline void putLe(Bytes& b, std::uint64_t value, int bytes)
    {
        for (int i = 0; i < bytes; ++i)
            b.push_back(static_cast<std::uint8_t>(value >> (8 * i)));
    }

    inline void putBe(Bytes& b, std::uint64_t value, int bytes)
    {
        for (int i = bytes - 1; i >= 0; --i)
            b.push_back(static_cast<std::uint8_t>(value >> (8 * i)));
    }

    inline void putFloatLe(Bytes& b, float value)
    {
        std::uint32_t bits = 0;
        std::memcpy(&bits, &value, 4);
        putLe(b, bits, 4);
    }

    // 28-bit synchsafe integer (ID3v2.4 sizes and every tag size).
    inline void putSynchsafe(Bytes& b, std::uint32_t value)
    {
        for (int i = 3; i >= 0; --i)
            b.push_back(static_cast<std::uint8_t>((value >> (7 * i)) & 0x7F));
    }

    // The acid chunk's 24-byte payload.
    inline Bytes acidPayload(float tempo, std::uint32_t flags = 0x02, std::uint32_t beats = 16)
    {
        Bytes b;
        putLe(b, flags, 4);
        putLe(b, 57, 2);       // root note
        putLe(b, 0x8000, 2);
        putFloatLe(b, 0.0f);
        putLe(b, beats, 4);
        putLe(b, 4, 2);        // metre denominator
        putLe(b, 4, 2);        // numerator
        putFloatLe(b, tempo);
        return b;
    }

    // An ID3v2 text frame's payload: the encoding byte, then the text as given (already encoded).
    inline Bytes textPayload(std::uint8_t encoding, const Bytes& text)
    {
        Bytes b{encoding};
        b.insert(b.end(), text.begin(), text.end());
        return b;
    }

    inline Bytes latin1(std::string_view text, bool terminated = false)
    {
        Bytes b(text.begin(), text.end());
        if (terminated)
            b.push_back(0);
        return b;
    }

    // UTF-16 little-endian with its byte order mark (ASCII text only).
    inline Bytes utf16WithBom(std::string_view text)
    {
        Bytes b{0xFF, 0xFE};
        for (const char c : text)
        {
            b.push_back(static_cast<std::uint8_t>(c));
            b.push_back(0);
        }
        return b;
    }

    struct Id3Frame
    {
        std::string id;  // "TBPM", "TIT2", ... ("TBP" for 2.2)
        Bytes payload;
    };

    // A whole ID3v2 tag of the given major version (2, 3 or 4), with `padding` zero bytes after the frames.
    inline Bytes id3Tag(int version, const std::vector<Id3Frame>& frames, std::size_t padding = 0, std::uint8_t flags = 0,
                        const Bytes& extendedHeader = {})
    {
        Bytes body = extendedHeader;
        for (const auto& f : frames)
        {
            put(body, f.id);
            const auto size = static_cast<std::uint32_t>(f.payload.size());
            if (version == 2)
                putBe(body, size, 3);
            else if (version == 3)
                putBe(body, size, 4);
            else
                putSynchsafe(body, size);
            if (version != 2)
                putBe(body, 0, 2);  // frame flags
            body.insert(body.end(), f.payload.begin(), f.payload.end());
        }
        body.insert(body.end(), padding, 0);
        Bytes tag;
        put(tag, "ID3");
        tag.push_back(static_cast<std::uint8_t>(version));
        tag.push_back(0);
        tag.push_back(flags);
        putSynchsafe(tag, static_cast<std::uint32_t>(body.size()));
        tag.insert(tag.end(), body.begin(), body.end());
        return tag;
    }

    // A RIFF/WAVE file of 16-bit mono silence with extra chunks before and after "data", each padded to an even size.
    struct Chunk
    {
        std::string id;
        Bytes payload;
    };

    inline Bytes wavFile(const std::vector<Chunk>& before, std::uint32_t frames, const std::vector<Chunk>& after = {},
                         std::uint32_t rate = 48000)
    {
        Bytes body;
        put(body, "WAVE");
        auto chunk = [&body](std::string_view id, const Bytes& payload) {
            put(body, id);
            putLe(body, payload.size(), 4);
            body.insert(body.end(), payload.begin(), payload.end());
            if (payload.size() & 1u)
                body.push_back(0);
        };
        Bytes fmt;
        putLe(fmt, 1, 2);
        putLe(fmt, 1, 2);
        putLe(fmt, rate, 4);
        putLe(fmt, rate * 2u, 4);
        putLe(fmt, 2, 2);
        putLe(fmt, 16, 2);
        chunk("fmt ", fmt);
        for (const auto& c : before)
            chunk(c.id, c.payload);
        chunk("data", Bytes(static_cast<std::size_t>(frames) * 2u, 0));
        for (const auto& c : after)
            chunk(c.id, c.payload);
        Bytes file;
        put(file, "RIFF");
        putLe(file, body.size(), 4);
        file.insert(file.end(), body.begin(), body.end());
        return file;
    }

    // A FORM/AIFF file of 16-bit mono silence with an "ID3 " chunk after the sound data (big-endian sizes).
    inline Bytes aiffFile(const Bytes& id3, std::uint32_t frames)
    {
        Bytes body;
        put(body, "AIFF");
        auto chunk = [&body](std::string_view id, const Bytes& payload) {
            put(body, id);
            putBe(body, payload.size(), 4);
            body.insert(body.end(), payload.begin(), payload.end());
            if (payload.size() & 1u)
                body.push_back(0);
        };
        Bytes comm;
        putBe(comm, 1, 2);
        putBe(comm, frames, 4);
        putBe(comm, 16, 2);
        // 48000 as an 80-bit extended float.
        const Bytes rate{0x40, 0x0E, 0xBB, 0x80, 0, 0, 0, 0, 0, 0};
        comm.insert(comm.end(), rate.begin(), rate.end());
        chunk("COMM", comm);
        Bytes ssnd;
        putBe(ssnd, 0, 4);
        putBe(ssnd, 0, 4);
        ssnd.insert(ssnd.end(), static_cast<std::size_t>(frames) * 2u, 0);
        chunk("SSND", ssnd);
        chunk("ID3 ", id3);
        Bytes file;
        put(file, "FORM");
        putBe(file, body.size(), 4);
        file.insert(file.end(), body.begin(), body.end());
        return file;
    }

    // "fLaC", a STREAMINFO block, a VORBIS_COMMENT block with the given comments (the last block), then a few bytes
    // standing in for frames.
    inline Bytes flacFile(const std::vector<std::string>& comments)
    {
        Bytes b;
        put(b, "fLaC");
        b.push_back(0x00);  // STREAMINFO, not last
        putBe(b, 34, 3);
        b.insert(b.end(), 34, 0);
        Bytes vc;
        const std::string vendor = "spool test";
        putLe(vc, vendor.size(), 4);
        put(vc, vendor);
        putLe(vc, comments.size(), 4);
        for (const auto& c : comments)
        {
            putLe(vc, c.size(), 4);
            put(vc, c);
        }
        b.push_back(0x80 | 4);  // VORBIS_COMMENT, last
        putBe(b, vc.size(), 3);
        b.insert(b.end(), vc.begin(), vc.end());
        b.insert(b.end(), {0xFF, 0xF8, 0x00, 0x00});
        return b;
    }

    inline void writeBytes(const std::filesystem::path& file, const Bytes& bytes)
    {
        std::ofstream out(file, std::ios::binary);
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    }
}
