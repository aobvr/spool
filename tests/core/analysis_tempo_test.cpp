// DESIGN 9.6 items 1 to 4 (T3.06): the tempo helpers for a dropped file. PLAN T3.06's check, the exact-loop rule
// on trimmed loops; the tempo token in a file name (a print's own name included); the WAV acid chunk, ID3v2's TBPM
// (2.2, 2.3, 2.4, every text encoding) and FLAC's BPM comment, from bytes and from files written into the build
// tree; /2 and x2; and the suggestions in 9.6's order.

#include "spool_core/Analysis.h"

#include "analysis_test_support.h"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <format>
#include <limits>
#include <optional>
#include <string>
#include <vector>

namespace
{
    namespace an = spool::analysis;
    namespace ta = spool::test::analysis;

    std::string threeDecimals(double bpm)
    {
        return std::format("{:.3f}", bpm);
    }

    bool same(std::optional<double> got, double expected)
    {
        return got.has_value() && std::abs(*got - expected) < 1e-9;
    }
}

TEST_CASE("analysis: the exact-loop rule on trimmed loops (9.6 item 3 and PLAN T3.06)", "[analysis]")
{
    // 4 bars at 140 BPM at 48 kHz are 329,142.857 samples: trimmed to a whole sample either way, the rule still
    // reads 140.000, with 3 and 5 bars after it.
    for (const std::int64_t frames : {std::int64_t{329143}, std::int64_t{329142}})
    {
        INFO(frames);
        const auto c = an::loopTempos(frames, 48000.0);
        REQUIRE(c.size() == 3);
        CHECK(c[0].bars == 4);
        CHECK(c[0].beats == 16);
        CHECK(threeDecimals(c[0].bpm) == "140.000");
        CHECK(std::abs(c[0].bpm - 140.0) < 0.0005);
        CHECK(c[1].bars == 3);
        CHECK(threeDecimals(c[1].bpm) == "105.000");
        CHECK(c[2].bars == 5);
        CHECK(threeDecimals(c[2].bpm) == "175.000");
        CHECK(c[0].bpm == 16.0 * 60.0 * 48000.0 / static_cast<double>(frames));
    }
    // "One sample of trim moves a 4-bar 140 BPM loop by 0.0005 BPM" at most.
    const double a = an::loopTempos(329142, 48000.0)[0].bpm;
    const double b = an::loopTempos(329143, 48000.0)[0].bpm;
    CHECK(a - b > 0.0);
    CHECK(a - b < 0.0005);

    // 8 bars at 174 at 44.1 kHz (486,620.69 samples, trimmed to 486,621): 8 bars first, then 5, 6 and 7.
    {
        const auto c = an::loopTempos(486621, 44100.0);
        REQUIRE(c.size() == 4);
        CHECK(c[0].bars == 8);
        CHECK(threeDecimals(c[0].bpm) == "174.000");
        CHECK(c[1].bars == 5);
        CHECK(threeDecimals(c[1].bpm) == "108.750");
        CHECK(c[2].bars == 6);
        CHECK(threeDecimals(c[2].bpm) == "130.500");
        CHECK(c[3].bars == 7);
        CHECK(threeDecimals(c[3].bpm) == "152.250");
    }

    // 2 bars at 128 at 48 kHz are exactly 180,000 samples: the only candidate in 88 .. 176.
    {
        const auto c = an::loopTempos(180000, 48000.0);
        REQUIRE(c.size() == 1);
        CHECK(c[0].bars == 2);
        CHECK(c[0].beats == 8);
        CHECK(c[0].bpm == 128.0);
    }

    // 1 bar at 120 at 48 kHz is exactly 96,000 samples. Its 2 bars would read 240, outside 88 .. 176, so the rule
    // must try a single bar: it is the only candidate.
    {
        const auto c = an::loopTempos(96000, 48000.0);
        REQUIRE(c.size() == 1);
        CHECK(c[0].bars == 1);
        CHECK(c[0].beats == 4);
        CHECK(c[0].bpm == 120.0);
    }
    // A trimmed 1-bar loop: 1 bar at 140 at 48 kHz is 82,285.714 samples, trimmed to 82,286, and still reads 140.000
    // (2 bars would read 280).
    {
        const auto c = an::loopTempos(82286, 48000.0);
        REQUIRE(c.size() == 1);
        CHECK(c[0].bars == 1);
        CHECK(threeDecimals(c[0].bpm) == "140.000");
    }

    // 16 bars at 125 at 96 kHz.
    {
        const auto c = an::loopTempos(2949120, 96000.0);
        REQUIRE_FALSE(c.empty());
        CHECK(c[0].bars == 16);
        CHECK(c[0].bpm == 125.0);
    }

    // The research's table with the range 70 .. 180: 302,400 samples at 44.1 kHz give 70, 140 and 105 (the
    // table lists those three), and 175 for 5 bars, which is in the range too.
    {
        const auto c = an::loopTempos(302400, 44100.0, 70.0, 180.0);
        REQUIRE(c.size() == 4);
        CHECK(c[0].bars == 2);
        CHECK(c[0].bpm == 70.0);
        CHECK(c[1].bars == 4);
        CHECK(c[1].bpm == 140.0);
        CHECK(c[2].bars == 3);
        CHECK(c[2].bpm == 105.0);
        CHECK(c[3].bars == 5);
        CHECK(c[3].bpm == 175.0);
    }

    // Three beats to the bar: 6 bars of 3/4 at 120 at 48 kHz (432,000 samples) are among the candidates.
    {
        const auto c = an::loopTempos(432000, 48000.0, an::kLoopMinBpm, an::kLoopMaxBpm, 3);
        bool found = false;
        for (const auto& t : c)
            if (t.bars == 6)
            {
                found = true;
                CHECK(t.beats == 18);
                CHECK(t.bpm == 120.0);
            }
        CHECK(found);
    }

    // A whole song is no loop of 64 bars or fewer in the range: 3:00 at 48 kHz gives nothing.
    CHECK(an::loopTempos(8640000, 48000.0).empty());
    // Nothing for no frames, a bad rate or an empty range.
    CHECK(an::loopTempos(0, 48000.0).empty());
    CHECK(an::loopTempos(-5, 48000.0).empty());
    CHECK(an::loopTempos(329143, 0.0).empty());
    CHECK(an::loopTempos(329143, std::numeric_limits<double>::quiet_NaN()).empty());
    CHECK(an::loopTempos(329143, 48000.0, 176.0, 88.0).empty());
}

TEST_CASE("analysis: a tempo token in the file name (9.6 item 2)", "[analysis]")
{
    const struct
    {
        const char* name;
        std::optional<double> bpm;
    } cases[] = {
        {"beat 140bpm.wav", 140.0},
        {"Loop_128BPM_Am.wav", 128.0},
        {"kick 174 bpm.wav", 174.0},
        {"drums-90-bpm.flac", 90.0},
        {"bpm120 groove.mp3", 120.0},
        {"BPM_96 thing.wav", 96.0},
        {"Am_120_Bpm_Kit.aif", 120.0},
        {"pad 128.5bpm.wav", 128.5},
        {"Loop140bpm.wav", 140.0},
        {"beat 2026-12-09 1412 [125-140bpm +196c Bm 10A].wav", 140.0},
        {"track 5000bpm 140bpm.wav", 140.0},
        {"loop 140bpm 150bpm.wav", 140.0},
        {"20bpm.wav", 20.0},
        {"999bpm.wav", 999.0},
        {"19bpm.wav", std::nullopt},
        {"track 2140bpm.wav", std::nullopt},
        {"no tempo 140.wav", std::nullopt},
        {"bpm.wav", std::nullopt},
        {"140  bpm.wav", std::nullopt},
        {"beats per minute 140", std::nullopt},
        {"", std::nullopt},
    };
    for (const auto& c : cases)
    {
        INFO(c.name);
        const auto got = an::fileNameTempo(c.name);
        REQUIRE(got.has_value() == c.bpm.has_value());
        if (c.bpm)
            CHECK(*got == *c.bpm);
    }
}

TEST_CASE("analysis: the WAV acid chunk's tempo (9.6 item 2)", "[analysis]")
{
    CHECK(same(an::acidChunkTempo(ta::acidPayload(128.5f)), 128.5));
    CHECK(same(an::acidChunkTempo(ta::acidPayload(140.0f, 0x06)), 140.0));
    CHECK_FALSE(an::acidChunkTempo(ta::acidPayload(128.0f, 0x01)).has_value());  // a one-shot
    CHECK_FALSE(an::acidChunkTempo(ta::acidPayload(0.0f)).has_value());
    CHECK_FALSE(an::acidChunkTempo(ta::acidPayload(1000.0f)).has_value());
    CHECK_FALSE(an::acidChunkTempo(ta::acidPayload(std::numeric_limits<float>::quiet_NaN())).has_value());
    auto shortChunk = ta::acidPayload(128.0f);
    shortChunk.pop_back();
    CHECK_FALSE(an::acidChunkTempo(shortChunk).has_value());
    auto longer = ta::acidPayload(97.25f);
    longer.insert(longer.end(), 8, 0xAB);
    CHECK(same(an::acidChunkTempo(longer), 97.25));
}

TEST_CASE("analysis: ID3v2's TBPM in 2.2 and 2.3 and 2.4 (9.6 item 2)", "[analysis]")
{
    using ta::Id3Frame;
    // 2.3, ISO-8859-1, after a title frame.
    CHECK(same(an::id3Tempo(ta::id3Tag(3, {{"TIT2", ta::textPayload(0, ta::latin1("A song"))}, {"TBPM", ta::textPayload(0, ta::latin1("140"))}})),
               140.0));
    // 2.4, UTF-8, with decimals, after a 200-byte frame: 2.4's sizes are synchsafe (0x00 0x00 0x01 0x48), which
    // read as plain integers would be 328.
    const std::string longTitle(199, 'x');
    CHECK(same(an::id3Tempo(ta::id3Tag(4, {{"TIT2", ta::textPayload(3, ta::latin1(longTitle))}, {"TBPM", ta::textPayload(3, ta::latin1("128.00"))}})),
               128.0));
    // 2.3 sizes are plain: the same 200-byte frame read as synchsafe would be 328 too, the other way round.
    CHECK(same(an::id3Tempo(ta::id3Tag(3, {{"TIT2", ta::textPayload(0, ta::latin1(longTitle))}, {"TBPM", ta::textPayload(0, ta::latin1("126"))}})),
               126.0));
    // 2.2: three-letter IDs and three-byte sizes, TBP.
    CHECK(same(an::id3Tempo(ta::id3Tag(2, {{"TT2", ta::textPayload(0, ta::latin1("x"))}, {"TBP", ta::textPayload(0, ta::latin1("100"))}})),
               100.0));
    // UTF-16 with a byte order mark, UTF-16BE (2.4), and a terminating zero.
    CHECK(same(an::id3Tempo(ta::id3Tag(3, {{"TBPM", ta::textPayload(1, ta::utf16WithBom("174"))}})), 174.0));
    CHECK(same(an::id3Tempo(ta::id3Tag(4, {{"TBPM", ta::textPayload(2, ta::Bytes{0, '9', 0, '0'})}})), 90.0));
    CHECK(same(an::id3Tempo(ta::id3Tag(3, {{"TBPM", ta::textPayload(0, ta::latin1("140", true))}}, 64)), 140.0));
    // Extended headers are skipped: 2.3's size excludes itself, 2.4's is synchsafe and includes itself.
    CHECK(same(an::id3Tempo(ta::id3Tag(3, {{"TBPM", ta::textPayload(0, ta::latin1("150"))}}, 0, 0x40,
                                       ta::Bytes{0, 0, 0, 6, 0, 0, 0, 0, 0, 0})),
               150.0));
    CHECK(same(an::id3Tempo(ta::id3Tag(4, {{"TBPM", ta::textPayload(0, ta::latin1("151"))}}, 0, 0x40, ta::Bytes{0, 0, 0, 6, 1, 0})),
               151.0));
    // 2.3 unsynchronisation (flag 0x80): every 0xFF is followed by an inserted 0x00, and the frame sizes count the
    // restored bytes.
    {
        auto tag = ta::id3Tag(3, {{"TIT2", ta::Bytes{0, 0xFF, 0x41}}, {"TBPM", ta::textPayload(0, ta::latin1("142"))}}, 0, 0x80);
        REQUIRE(tag[21] == 0xFF);
        tag.insert(tag.begin() + 22, 0x00);
        tag[9] = static_cast<std::uint8_t>(tag[9] + 1);
        CHECK(same(an::id3Tempo(tag), 142.0));
    }

    // Nothing: no TBPM, text that is no tempo, a tempo out of range, not a tag, a frame cut short.
    CHECK_FALSE(an::id3Tempo(ta::id3Tag(3, {{"TIT2", ta::textPayload(0, ta::latin1("140"))}})).has_value());
    CHECK_FALSE(an::id3Tempo(ta::id3Tag(3, {{"TBPM", ta::textPayload(0, ta::latin1("fast"))}})).has_value());
    CHECK_FALSE(an::id3Tempo(ta::id3Tag(3, {{"TBPM", ta::textPayload(0, ta::latin1("1000"))}})).has_value());
    CHECK_FALSE(an::id3Tempo(ta::latin1("TAG not an id3v2 tag")).has_value());
    auto cut = ta::id3Tag(3, {{"TBPM", ta::textPayload(0, ta::latin1("140"))}});
    cut.resize(cut.size() - 2);
    CHECK_FALSE(an::id3Tempo(cut).has_value());
    // A tag whose header claims more than there is still gives the frames that are complete.
    auto claimsMore = ta::id3Tag(3, {{"TBPM", ta::textPayload(0, ta::latin1("133"))}}, 0);
    claimsMore[9] = 0x7F;
    CHECK(same(an::id3Tempo(claimsMore), 133.0));
    CHECK_FALSE(an::id3Tempo({}).has_value());
}

TEST_CASE("analysis: FLAC's BPM comment", "[analysis]")
{
    CHECK(same(an::flacTempo(ta::flacFile({"TITLE=x", "BPM=126"})), 126.0));
    CHECK(same(an::flacTempo(ta::flacFile({"bpm=126.5"})), 126.5));
    CHECK(same(an::flacTempo(ta::flacFile({"TEMPO=90"})), 90.0));
    CHECK_FALSE(an::flacTempo(ta::flacFile({"TITLE=140 bpm"})).has_value());
    CHECK_FALSE(an::flacTempo(ta::flacFile({"BPM=abc"})).has_value());
    CHECK_FALSE(an::flacTempo(ta::latin1("RIFF")).has_value());
}

TEST_CASE("analysis: tempo metadata read from files (9.6 item 2)", "[analysis]")
{
    const auto dir = ta::freshScratch("tempo-metadata");
    auto write = [&dir](const char* name, const ta::Bytes& bytes) {
        const auto file = dir / name;
        ta::writeBytes(file, bytes);
        return file;
    };

    const auto tbpm = [](const char* text) { return ta::id3Tag(3, {{"TBPM", ta::textPayload(0, ta::latin1(text))}}); };

    CHECK(same(an::tempoMetadata(write("acid.wav", ta::wavFile({{"acid", ta::acidPayload(128.0f)}}, 4800))), 128.0));
    // After a chunk of odd size, the next chunk starts after its pad byte.
    CHECK(same(an::tempoMetadata(write("odd.wav", ta::wavFile({{"junk", ta::Bytes(3, 0x11)}, {"acid", ta::acidPayload(129.0f)}}, 4800))),
               129.0));
    CHECK(same(an::tempoMetadata(write("id3-after-data.wav", ta::wavFile({}, 4801, {{"id3 ", tbpm("122")}}))), 122.0));
    CHECK(same(an::tempoMetadata(write("ID3-upper.wav", ta::wavFile({}, 4800, {{"ID3 ", tbpm("123")}}))), 123.0));
    // The acid chunk wins over an ID3 tag in the same file.
    CHECK(same(an::tempoMetadata(write("both.wav", ta::wavFile({{"acid", ta::acidPayload(128.0f)}}, 4800, {{"id3 ", tbpm("140")}}))),
               128.0));
    CHECK(same(an::tempoMetadata(write("tagged.aif", ta::aiffFile(tbpm("97"), 4800))), 97.0));
    {
        ta::Bytes mp3 = ta::id3Tag(4, {{"TBPM", ta::textPayload(3, ta::latin1("174"))}}, 256);
        mp3.insert(mp3.end(), {0xFF, 0xFB, 0x90, 0x00});
        mp3.insert(mp3.end(), 1000, 0x55);
        CHECK(same(an::tempoMetadata(write("tagged.mp3", mp3)), 174.0));
    }
    CHECK(same(an::tempoMetadata(write("tagged.flac", ta::flacFile({"BPM=126"}))), 126.0));

    CHECK_FALSE(an::tempoMetadata(write("plain.wav", ta::wavFile({}, 4800))).has_value());
    CHECK_FALSE(an::tempoMetadata(write("text.wav", ta::latin1("this is not audio at all"))).has_value());
    CHECK_FALSE(an::tempoMetadata(write("empty.wav", {})).has_value());
    CHECK_FALSE(an::tempoMetadata(dir / "missing.wav").has_value());
    // A chunk whose size runs past the end of the file stops the walk without reading beyond it.
    {
        ta::Bytes broken = ta::wavFile({}, 10);
        broken.insert(broken.end(), {'a', 'c', 'i', 'd', 0xFF, 0xFF, 0xFF, 0x7F, 1, 2});
        CHECK_FALSE(an::tempoMetadata(write("broken.wav", broken)).has_value());
    }
}

TEST_CASE("analysis: /2 and x2 (9.6 item 4)", "[analysis]")
{
    CHECK(same(an::halfTempo(140.0), 70.0));
    CHECK(same(an::doubleTempo(140.0), 280.0));
    CHECK(same(an::halfTempo(40.0), 20.0));
    CHECK_FALSE(an::halfTempo(39.99).has_value());
    CHECK(same(an::doubleTempo(499.5), 999.0));
    CHECK_FALSE(an::doubleTempo(500.0).has_value());
    CHECK_FALSE(an::halfTempo(std::numeric_limits<double>::quiet_NaN()).has_value());
    CHECK_FALSE(an::doubleTempo(-140.0).has_value());
    // Full precision is kept: 148.3253 halves to 74.16265.
    CHECK(*an::halfTempo(148.3253) == 148.3253 / 2.0);
}

TEST_CASE("analysis: tempo suggestions in 9.6's order with equal tempos merged", "[analysis]")
{
    const an::LoopTempo loop[] = {{4, 16, 16.0 * 60.0 * 48000.0 / 329143.0}, {3, 12, 105.0}, {5, 20, 175.0}};
    {
        const auto s = an::tempoSuggestions(140.0, std::nullopt, 140.0, loop);
        REQUIRE(s.size() == 3);
        CHECK(s[0].bpm == 140.0);
        CHECK(s[0].sources == (an::kFromDeck | an::kFromFileName | an::kFromLoop));
        CHECK(s[0].bars == 4);
        CHECK(s[1].bpm == 105.0);
        CHECK(s[1].sources == an::kFromLoop);
        CHECK(s[1].bars == 3);
        CHECK(s[2].bpm == 175.0);
    }
    {
        const auto s = an::tempoSuggestions(125.0, 128.0, 128.0004, {});
        REQUIRE(s.size() == 2);
        CHECK(s[0].bpm == 125.0);
        CHECK(s[0].sources == an::kFromDeck);
        CHECK(s[1].bpm == 128.0);
        CHECK(s[1].sources == (an::kFromMetadata | an::kFromFileName));
        CHECK(s[1].bars == 0);
    }
    {
        // 0.0006 apart is two suggestions; a Deck BPM of 0 or out of range is left out.
        const auto s = an::tempoSuggestions(0.0, 128.0, 128.0006, {});
        REQUIRE(s.size() == 2);
        CHECK(s[0].sources == an::kFromMetadata);
        CHECK(s[1].sources == an::kFromFileName);
        CHECK(an::tempoSuggestions(std::numeric_limits<double>::quiet_NaN(), 5000.0, std::nullopt, {}).empty());
    }
    CHECK(an::tempoSuggestions(std::nullopt, std::nullopt, std::nullopt, {}).empty());
}
