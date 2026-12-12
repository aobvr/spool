// The tag table (T3.01; DESIGN 6.6.1, 13.3, 13.4 #5):
//   - sized from the ring: C / 256 entries plus 4,096, 24 bytes each (2.8 MB at 300 s and 96 kHz);
//   - lookups across a full 300 s ring at 96 kHz, with 1-sample and 21-sample block plans [rev-host H6, rev-dsp F8];
//   - entries at strides, discontinuities and tempo steps over 0.01 BPM; the PPQ inside a stride from the tempo;
//   - FL 26.2's measured transport (fl-26.2.md M2, M4, M15, M20): wraps on block boundaries with 0 to 0.43 sample past
//     the loop start, clamped wraps whose next block is 0.143 to 0.429 sample low, and behind a latent slot a wrap seen
//     L samples early (rule 2) and a PPQ that runs on for about L after a stop (rule 3); rule 1 (never the host's sample
//     position) holds by construction: HostPosition has no such field;
//   - a wrap the host did not split at, moved back to where it happened with the loop points;
//   - findPpq for the export's head trim behind a latent slot (6.8.3, M20, M7), and "hearing bar X, FL at Y".

#include "alloc_counter.h"
#include "loop_test_support.h"

#include "spool_core/TagTable.h"

#include "spool_testaudio/Signals.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <set>
#include <string>
#include <utility>
#include <vector>

using namespace spool;
using namespace spool::test::loop;

namespace
{
    // ---- The 300 s ring at 96 kHz ----

    constexpr double kFs96 = 96000.0;
    constexpr std::int64_t kSeekAt = 8'400'000;   // 87.5 s: a seek back to bar 9
    constexpr std::int64_t kTempoAt = 16'800'000; // 175 s: 140 -> 150 BPM
    constexpr std::int64_t kStopAt = 21'000'000;  // 218.75 s: stop; the PPQ goes to the restart position
    constexpr std::int64_t kPlayAt = 22'050'000;  // 229.69 s: play a loop of bars 17 to 20
    constexpr std::int64_t kLoopFrames = 614'400; // 16 beats at 150 BPM and 96 kHz
    constexpr std::int64_t kTotal96 = 30'720'000; // 320 s
    constexpr std::int64_t kCorridor96 = 28'800'000; // C = 300 s

    // What the host reports at sample w, exactly. Every event falls on a multiple of 21, so both block plans see it at a
    // block start, except the loop's wraps: they fall 3 samples later each pass, inside the 21-sample blocks, and the
    // table must move them back with the loop points.
    HostPosition hostAt96(std::int64_t w)
    {
        HostPosition h;
        h.hasPpq = true;
        h.hasTempo = true;
        const double b140 = 140.0 / (60.0 * kFs96);
        const double b150 = 150.0 / (60.0 * kFs96);
        if (w < kSeekAt)
        {
            h.playing = true;
            h.bpm = 140.0;
            h.ppq = static_cast<double>(w) * b140;
        }
        else if (w < kTempoAt)
        {
            h.playing = true;
            h.bpm = 140.0;
            h.ppq = 32.0 + static_cast<double>(w - kSeekAt) * b140;
        }
        else if (w < kStopAt)
        {
            h.playing = true;
            h.bpm = 150.0;
            h.ppq = 32.0 + static_cast<double>(kTempoAt - kSeekAt) * b140 + static_cast<double>(w - kTempoAt) * b150;
        }
        else if (w < kPlayAt)
        {
            h.playing = false;
            h.bpm = 150.0;
            h.ppq = 64.0;
        }
        else
        {
            h.playing = true;
            h.bpm = 150.0;
            h.ppq = 64.0 + static_cast<double>((w - kPlayAt) % kLoopFrames) * b150;
            h.hasLoop = true;
            h.loopStartPpq = 64.0;
            h.loopEndPpq = 80.0;
        }
        return h;
    }

    void writePlan(TagTable& table, std::int64_t block)
    {
        for (std::int64_t w = 0; w < kTotal96; w += block)
            (void)table.write(w, static_cast<int>(std::min(block, kTotal96 - w)), hostAt96(w));
    }

    double samplesOff(const TagTable::Tag& tag, const HostPosition& truth)
    {
        return std::abs(tag.ppq - truth.ppq) / (truth.bpm / (60.0 * kFs96));
    }

    // ---- Small hand-made streams at 48 kHz ----

    constexpr double kFs = 48000.0;
    constexpr double kBps140 = 140.0 / (60.0 * kFs);

    HostPosition playingAt(double ppq, double bpm = 140.0)
    {
        HostPosition h;
        h.playing = true;
        h.hasPpq = true;
        h.ppq = ppq;
        h.hasTempo = true;
        h.bpm = bpm;
        return h;
    }

    HostPosition stoppedAt(double ppq, double bpm = 140.0)
    {
        HostPosition h = playingAt(ppq, bpm);
        h.playing = false;
        return h;
    }

    bool hasEntryAt(const TagTable& table, std::int64_t w)
    {
        for (std::int64_t i = 0; i < table.size(); ++i)
            if (table.entry(i).w == w)
                return true;
        return false;
    }

    // Every sample of a run whose audio has a true position: the table's tag against it, in samples.
    double worstTagError(const TagTable& table, const Run& run, double bps, std::int64_t from, std::int64_t to)
    {
        double worst = 0.0;
        for (std::int64_t w = from; w < to; ++w)
        {
            const double truth = run.truePpq[static_cast<std::size_t>(w)];
            if (std::isnan(truth))
                continue;
            const TagTable::Tag tag = table.at(w);
            if (!tag.known || !tag.hasPpq)
                return 1e9;
            worst = std::max(worst, std::abs(tag.ppq - truth) / bps);
        }
        return worst;
    }

    TagTable writeRun(const Run& run, double corridorSeconds = 10.0, double fs = kFs)
    {
        TagTable table(static_cast<std::int64_t>(corridorSeconds * fs), fs);
        for (const Block& b : run.blocks)
            (void)table.write(b.w0, b.frames, b.host);
        return table;
    }
}

TEST_CASE("TagTable: sized from the corridor with 24-byte entries", "[t301][tagtable]")
{
    // 6.6.1: C * fs / 256 entries plus 4,096, which is 2.8 MB at 300 s and 96 kHz.
    CHECK(sizeof(TagTable::Entry) == 24);
    CHECK(TagTable::entriesFor(kCorridor96) == 112'500 + 4'096);
    CHECK(TagTable::entriesFor(kCorridor96) * static_cast<std::int64_t>(sizeof(TagTable::Entry)) == 2'798'304);
    CHECK(TagTable::entriesFor(60 * 48'000) == 11'250 + 4'096);
    CHECK(TagTable::entriesFor(257) == 2 + 4'096); // rounded up
    const TagTable table(60 * 48'000, kFs);
    CHECK(table.capacity() == 11'250 + 4'096);
    CHECK(table.size() == 0);
    CHECK_FALSE(table.at(std::int64_t{0}).known);
}

TEST_CASE("TagTable: lookups across a full 300 s ring at 96 kHz with 1-sample and 21-sample blocks", "[t301][tagtable]")
{
    // 320 s are written into a table sized for a 300 s corridor, with a seek, a tempo step, a stop, a restart and a
    // looping section. Every sample of the newest 300 s must be known and tagged with the host's position.
    TagTable ones(kCorridor96, kFs96);
    TagTable twentyOnes(kCorridor96, kFs96);
    writePlan(ones, 1);
    writePlan(twentyOnes, 21);

    std::vector<std::int64_t> probes;
    for (std::int64_t w = kTotal96 - kCorridor96; w < kTotal96; w += 997)
        probes.push_back(w);
    for (std::int64_t event : {kSeekAt, kTempoAt, kStopAt, kPlayAt})
        for (std::int64_t d = -2; d <= 2; ++d)
            probes.push_back(event + d);
    for (std::int64_t wrap = kPlayAt + kLoopFrames; wrap < kTotal96; wrap += kLoopFrames)
        for (std::int64_t d = -2; d <= 2; ++d)
            probes.push_back(wrap + d);
    probes.push_back(kTotal96 - kCorridor96);
    probes.push_back(kTotal96 - 1);

    for (const TagTable* table : {&ones, &twentyOnes})
    {
        INFO("block plan: " << (table == &ones ? 1 : 21) << " samples");
        CHECK(table->oldest() <= kTotal96 - kCorridor96);
        CHECK(table->next() == kTotal96);
        CHECK(table->size() <= table->capacity());
        double worst = 0.0;
        int unknown = 0;
        int wrongFlags = 0;
        for (std::int64_t w : probes)
        {
            const HostPosition truth = hostAt96(w);
            const TagTable::Tag tag = table->at(w);
            if (!tag.known || !tag.hasPpq)
            {
                ++unknown;
                continue;
            }
            if (tag.playing != truth.playing || tag.bpm != truth.bpm)
                ++wrongFlags;
            worst = std::max(worst, samplesOff(tag, truth));

            // A fractional read position halfway to the next sample, inside the same stretch of play.
            const HostPosition after = hostAt96(w + 1);
            const double slope = truth.playing ? truth.bpm / (60.0 * kFs96) : 0.0;
            if (after.playing == truth.playing && std::abs(after.ppq - truth.ppq - slope) < 1e-9)
            {
                const TagTable::Tag half = table->at(Fix{w, std::uint64_t{1} << 63});
                REQUIRE(half.known);
                CHECK(std::abs(half.ppq - (truth.ppq + 0.5 * slope)) <= 1e-6 * (truth.bpm / (60.0 * kFs96)));
            }
        }
        CHECK(unknown == 0);
        CHECK(wrongFlags == 0);
        CHECK(worst <= 1e-6);
        // What is older than the corridor and the spare entries has been dropped, oldest first.
        CHECK_FALSE(table->at(std::int64_t{500'000}).known);
        CHECK_FALSE(table->at(kTotal96).known);
    }

    // The two plans agree everywhere, also between the probes.
    double apart = 0.0;
    for (std::int64_t w = kTotal96 - kCorridor96; w < kTotal96; w += 4'099)
    {
        const TagTable::Tag a = ones.at(w);
        const TagTable::Tag b = twentyOnes.at(w);
        REQUIRE(a.known);
        REQUIRE(b.known);
        apart = std::max(apart, std::abs(a.ppq - b.ppq) / (hostAt96(w).bpm / (60.0 * kFs96)));
    }
    CHECK(apart <= 1e-6);
}

TEST_CASE("TagTable: through FL's tempo automation every tick makes an entry and the table still reaches most of the ring", "[t301][tagtable]")
{
    // M15: tempo automation reaches a plugin as one step of 0.012 to 0.013 BPM per 96-PPQ tick, at the tick's block;
    // each is above 6.6.1's 0.01 BPM, so every tick makes an entry, with a stride 256 samples later when a tick lasts
    // longer. Through a ramp that outlasts the ring the table reaches only part of it (about 84 % of a 300 s ring at
    // 96 kHz; a 60 s ring at 48 kHz stays covered), and the PPQ stays exact within that reach.
    struct Case
    {
        double fs;
        double seconds;
        double minReach;
    };
    for (const Case c : {Case{48000.0, 60.0, 1.0}, Case{96000.0, 300.0, 0.8}})
    {
        INFO(c.seconds << " s ring at " << c.fs << " Hz");
        const auto corridor = static_cast<std::int64_t>(c.seconds * c.fs);
        TagTable table(corridor, c.fs);
        // A looped automation clip, 140 to 150 BPM over 2 bars and back (2e of M15), on FL's 0.001 BPM grid; the PPQ
        // runs straight on and every block ends at the next tick.
        const std::int64_t total = corridor + static_cast<std::int64_t>(20.0 * c.fs);
        std::vector<std::pair<std::int64_t, double>> probes;
        double ppq = 0.0;
        std::int64_t w = 0;
        int blocks = 0;
        while (w < total)
        {
            const double tick = std::floor(ppq * 96.0 + 1e-9);
            const double bpm = 140.0 + std::round(10.0 * std::fmod(tick, 768.0) / 768.0 * 1000.0) / 1000.0;
            const double bps = bpm / (60.0 * c.fs);
            const int frames = std::max(1, static_cast<int>(std::ceil(((tick + 1.0) / 96.0 - ppq) / bps - 1e-9)));
            (void)table.write(w, frames, playingAt(ppq, bpm));
            if (++blocks % 37 == 0)
                probes.emplace_back(w + frames / 2, ppq + static_cast<double>(frames / 2) * bps);
            ppq += static_cast<double>(frames) * bps;
            w += frames;
        }
        const double reach = static_cast<double>(table.next() - table.oldest()) / static_cast<double>(corridor);
        CHECK(reach >= c.minReach);
        double worst = 0.0;
        int checked = 0;
        for (const auto& [sample, truth] : probes)
        {
            if (sample < table.oldest())
                continue;
            const TagTable::Tag tag = table.at(sample);
            REQUIRE(tag.known);
            worst = std::max(worst, std::abs(tag.ppq - truth) / (tag.bpm / (60.0 * c.fs)));
            ++checked;
        }
        CHECK(checked > 300);
        CHECK(worst <= 1e-4);
    }
}

TEST_CASE("TagTable: entries at strides and discontinuities and tempo steps", "[t301][tagtable]")
{
    TagTable table(10 * 48'000, kFs);
    std::int64_t w = 0;
    const auto block = [&](int frames, const HostPosition& h)
    {
        const TagTable::Change change = table.write(w, frames, h);
        w += frames;
        return change;
    };

    // A start, then strides every 256 samples from the latest entry; the PPQ between them from the tempo.
    TagTable::Change c = block(100, playingAt(0.0));
    CHECK(c.kind == TagTable::Change::Kind::Start);
    while (w < 1000)
        c = block(100, playingAt(static_cast<double>(w) * kBps140));
    CHECK(c.kind == TagTable::Change::Kind::None);
    REQUIRE(table.size() == 4);
    CHECK(table.entry(0).w == 0);
    CHECK(table.entry(1).w == 256);
    CHECK(table.entry(3).w == 768);
    CHECK(std::abs(table.entry(2).ppq - 512.0 * kBps140) < 1e-12);
    CHECK(std::abs(table.at(std::int64_t{700}).ppq - 700.0 * kBps140) < 1e-12);
    CHECK(table.at(std::int64_t{700}).playing);

    // A tempo step of 0.005 BPM makes no entry; 0.013 BPM (one of FL's ramp steps, M15) does.
    double ppq = static_cast<double>(w) * kBps140;
    c = block(100, playingAt(ppq, 140.005));
    CHECK_FALSE(c.tempoStep);
    CHECK_FALSE(hasEntryAt(table, 1000));
    ppq += 100.0 * kBps140;
    const double bps1 = 140.005 / (60.0 * kFs);
    c = block(100, playingAt(ppq, 140.018));
    CHECK(c.tempoStep);
    CHECK(c.kind == TagTable::Change::Kind::None);
    CHECK(hasEntryAt(table, 1100));
    CHECK(table.at(std::int64_t{1100}).bpm == static_cast<double>(static_cast<float>(140.018)));
    (void)bps1;

    // FL's PPQ is not tick-quantised; a block start 0.3 sample off makes no entry, 0.7 sample does (a Jump).
    const double bps2 = 140.018 / (60.0 * kFs);
    ppq += 100.0 * bps2;
    for (int i = 0; i < 3; ++i)
    {
        c = block(100, playingAt(ppq, 140.018));
        ppq += 100.0 * bps2;
    }
    const std::int64_t small = w;
    c = block(100, playingAt(ppq - 0.3 * bps2, 140.018));
    CHECK(c.kind == TagTable::Change::Kind::None);
    CHECK_FALSE(hasEntryAt(table, small));
    ppq += 100.0 * bps2 - 0.3 * bps2;
    const std::int64_t large = w;
    c = block(100, playingAt(ppq + 0.7 * bps2, 140.018));
    CHECK(c.kind == TagTable::Change::Kind::Jump);
    CHECK(hasEntryAt(table, large));
    CHECK(std::abs(table.at(large).ppq - (ppq + 0.7 * bps2)) < 1e-12);
    ppq += 0.7 * bps2 + 100.0 * bps2;

    // A stop: the PPQ jumps to the restart position in the same block (M2) and stands still while stopped.
    const std::int64_t stop = w;
    c = block(300, stoppedAt(0.0, 140.018));
    CHECK(c.kind == TagTable::Change::Kind::Stop);
    CHECK(c.reportedPpq == 0.0);
    CHECK(hasEntryAt(table, stop));
    CHECK_FALSE(table.at(stop + 200).playing);
    CHECK(table.at(stop + 200).ppq == 0.0);
    // Moving the position while stopped is not a seek (6.6.5), but the stopped audio is tagged with it.
    const std::int64_t moved = w;
    c = block(300, stoppedAt(8.0, 140.018));
    CHECK(c.kind == TagTable::Change::Kind::None);
    CHECK(table.at(moved + 10).ppq == 8.0);
    c = block(300, stoppedAt(8.0, 140.018));
    CHECK(c.kind == TagTable::Change::Kind::None);

    // A start from there, then a forward seek and a backward jump with no loop points: plain jumps at the block start.
    const std::int64_t start = w;
    c = block(200, playingAt(8.0));
    CHECK(c.kind == TagTable::Change::Kind::Start);
    CHECK(table.at(start).ppq == 8.0);
    c = block(200, playingAt(8.0 + 200.0 * kBps140));
    CHECK(c.kind == TagTable::Change::Kind::None);
    const std::int64_t seek = w;
    c = block(200, playingAt(40.0));
    CHECK(c.kind == TagTable::Change::Kind::Jump);
    CHECK(std::abs(c.expectedPpq - (8.0 + 400.0 * kBps140)) < 1e-12);
    CHECK(c.reportedPpq == 40.0);
    CHECK_FALSE(c.hostLoopWrap);
    CHECK_FALSE(c.earlyWrap);
    CHECK(c.audioAt == seek);
    const std::int64_t back = w;
    c = block(200, playingAt(4.0));
    CHECK(c.kind == TagTable::Change::Kind::Jump);
    CHECK_FALSE(c.earlyWrap);
    CHECK(c.audioAt == back);
    CHECK(std::abs(table.at(back + 100).ppq - (4.0 + 100.0 * kBps140)) < 1e-12);
}

TEST_CASE("TagTable: a backward jump of nearly the loop's length is a seek, not the loop's wrap", "[t301][tagtable]")
{
    // With loop points [0, 16) a backward jump is the loop's wrap only when it is the loop's length, within 0.001 beat.
    // A user's seek back by 15.95 or 15.9 beats is a seek, although it lands 1,029 or 2,057 samples past the loop start,
    // inside the 4,096-sample block before it, where a wrap the host did not split at would have happened; 16 beats
    // from the loop's end is the wrap.
    constexpr int kFirst = 4096;
    for (const double back : {16.0, 15.95, 15.9})
    {
        INFO("back by " << back << " beats");
        TagTable table(10 * 48'000, kFs);
        HostPosition h = playingAt(16.0 - kFirst * kBps140);
        h.hasLoop = true;
        h.loopStartPpq = 0.0;
        h.loopEndPpq = 16.0;
        TagTable::Change c = table.write(0, kFirst, h);
        REQUIRE(c.kind == TagTable::Change::Kind::Start);
        h.ppq = 16.0 - back;
        REQUIRE((16.0 - back) / kBps140 < kFirst);
        c = table.write(kFirst, 1024, h);
        CHECK(c.kind == TagTable::Change::Kind::Jump);
        CHECK(std::abs(c.expectedPpq - 16.0) < 1e-9);
        CHECK(c.hostLoopWrap == (back == 16.0));
        CHECK_FALSE(c.earlyWrap);
        CHECK(c.audioAt == kFirst);
    }
}

TEST_CASE("TagTable: FL's wraps 0 to 0.43 sample past the loop start or clamped make no extra entries", "[t301][tagtable]")
{
    // M4: seven passes cycle through 0.14, 0.29 and 0.43 sample past the loop start, then four clamped to it whose next
    // block is 0.143 to 0.429 sample low. Every wrap is a block start and a wrap of the loop points; the corrections
    // after a clamp are below kJumpSamples and make no entry; the tags stay within 0.43 sample of the audio.
    Song song;
    song.total = 8 * 329'143 + 20'000;
    const Run run = generate(song);
    REQUIRE(run.wrapsAt.size() == 8);
    TagTable table(60 * 48'000, kFs); // the whole run
    std::set<std::int64_t> wraps(run.wrapsAt.begin(), run.wrapsAt.end());
    int wrapChanges = 0;
    int otherChanges = 0;
    for (const Block& b : run.blocks)
    {
        const TagTable::Change c = table.write(b.w0, b.frames, b.host);
        if (wraps.count(b.w0) != 0)
        {
            ++wrapChanges;
            CHECK(c.kind == TagTable::Change::Kind::Jump);
            CHECK(c.hostLoopWrap);
            CHECK_FALSE(c.earlyWrap);
            CHECK(c.audioAt == b.w0);
            // A clamped wrap reports the loop start 0.143 to 0.429 sample above the true position.
            CHECK(std::abs(c.expectedPpq - c.reportedPpq - 16.0) <= 0.43 * kBps140);
        }
        else if (c.kind != TagTable::Change::Kind::None && c.kind != TagTable::Change::Kind::Start)
        {
            ++otherChanges;
        }
    }
    CHECK(wrapChanges == 8);
    CHECK(otherChanges == 0);

    // Each entry is the start, a wrap, or a stride from the entry before it.
    int odd = 0;
    for (std::int64_t i = 1; i < table.size(); ++i)
    {
        const std::int64_t w = table.entry(i).w;
        if (w - table.entry(i - 1).w != TagTable::kStride && wraps.count(w) == 0)
            ++odd;
    }
    CHECK(odd == 0);
    CHECK(worstTagError(table, run, kBps140, 0, song.total) <= 0.429 + 1e-6);
}

TEST_CASE("TagTable: behind a latent slot a wrap seen L early is tagged where the audio wraps (rule 2)", "[t301][tagtable]")
{
    // M20: behind a plugin of latency L the PPQ wraps L samples before the audio, to the loop start minus L (-1023.86
    // and -11999.86 samples measured). The L samples after it still hold the old pass, and are tagged with it.
    for (const std::int64_t latency : {std::int64_t{1024}, std::int64_t{12'000}})
    {
        for (const bool points : {true, false})
        {
            INFO("L = " << latency << ", loop points " << points);
            Song song;
            song.latency = latency;
            song.loopPoints = points;
            song.total = 3 * 329'143 + latency + 20'000;
            const Run run = generate(song);
            REQUIRE(run.wrapsAt.size() == 3);
            TagTable table(10 * 48'000, kFs);
            int early = 0;
            for (const Block& b : run.blocks)
            {
                const TagTable::Change c = table.write(b.w0, b.frames, b.host);
                if (b.w0 == run.wrapsAt[0])
                {
                    ++early;
                    CHECK(c.kind == TagTable::Change::Kind::Jump);
                    CHECK(c.earlyWrap);
                    CHECK(c.hostLoopWrap == points);
                    // The first pass ends 0.143 sample after its exact time, so the PPQ lands L - 0.143 below 0.
                    CHECK(std::abs(c.latencySamples - (static_cast<double>(latency) - 1.0 / 7.0)) < 1e-6);
                    CHECK(c.audioAt == run.wrapsAt[0] + latency);
                    CHECK(c.reportedPpq < 0.0);
                }
            }
            CHECK(early == 1);
            // Every sample with song audio is tagged with that audio's position, within FL's clamp of 0.43 sample.
            CHECK(worstTagError(table, run, kBps140, 0, song.total) <= 0.429 + 1e-6);
            // The wrap entry sits where the audio wraps, not at the wrap block.
            CHECK(hasEntryAt(table, run.wrapsAt[0] + latency));
            const TagTable::Tag before = table.at(run.wrapsAt[0] + latency - 1);
            const TagTable::Tag after = table.at(run.wrapsAt[0] + latency);
            CHECK(before.ppq > 15.99);
            CHECK(after.ppq < 0.01);
            CHECK(after.ppq >= 0.0);
        }
    }

    SECTION("a loop at bars 33 to 36 lands L below its start, at a positive PPQ: the loop points tell")
    {
        Song song;
        song.loopStart = 128.0;
        song.loopEnd = 144.0;
        song.latency = 1024;
        song.total = 2 * 329'143 + 30'000;
        const Run run = generate(song);
        const TagTable table = writeRun(run);
        CHECK(worstTagError(table, run, kBps140, 0, song.total) <= 0.429 + 1e-6);
        CHECK(hasEntryAt(table, run.wrapsAt[0] + 1024));
    }
}

TEST_CASE("TagTable: behind a latent slot the PPQ runs on after a stop (rule 3)", "[t301][tagtable]")
{
    // M5, M20: the playing flag clears L - 202 to L - 422 samples after the song's stop; until then the delayed audio
    // plays out under a running PPQ. Those samples keep their running tags; the stop is tagged where the flag clears,
    // with the restart position.
    Song song;
    song.latency = 12'000;
    song.stop = 400'000;
    song.total = 460'000;
    const Run run = generate(song);
    TagTable table(10 * 48'000, kFs);
    std::int64_t stopSeen = -1;
    for (const Block& b : run.blocks)
        if (table.write(b.w0, b.frames, b.host).kind == TagTable::Change::Kind::Stop)
            stopSeen = b.w0;
    CHECK(stopSeen == run.deckStop);
    CHECK(run.deckStop == song.stop + song.latency - 429);
    // Played out under running tags: from the song's stop to the Deck's.
    CHECK(worstTagError(table, run, kBps140, song.stop, run.deckStop) <= 1e-6);
    for (std::int64_t w = song.stop; w < run.deckStop; w += 97)
        CHECK(table.at(w).playing);
    const TagTable::Tag stopped = table.at(run.deckStop + 5);
    CHECK_FALSE(stopped.playing);
    CHECK(stopped.ppq == 0.0);
}

TEST_CASE("TagTable: a wrap inside a block is moved back to where it happened", "[t301][tagtable]")
{
    // A host that wraps inside its 512-sample blocks reports the next block already past the loop start; expected -
    // reported is still the loop length (6.6.4). With loop points the table puts the wrap at its own sample.
    Song song;
    song.split = false;
    song.buffer = 512;
    song.total = 3 * 329'143 + 10'000;

    SECTION("with loop points")
    {
        const Run run = generate(song);
        TagTable table(10 * 48'000, kFs);
        int wraps = 0;
        for (const Block& b : run.blocks)
        {
            const TagTable::Change c = table.write(b.w0, b.frames, b.host);
            if (c.kind == TagTable::Change::Kind::Jump)
            {
                ++wraps;
                CHECK(c.hostLoopWrap);
                CHECK(std::abs(c.expectedPpq - c.reportedPpq - 16.0) < 1e-9);
                const double exact = static_cast<double>(wraps) * run.lambda;
                CHECK(c.audioAt == static_cast<std::int64_t>(std::ceil(exact)));
                CHECK(c.audioAt < b.w0);
            }
        }
        CHECK(wraps == 3);
        CHECK(worstTagError(table, run, kBps140, 0, song.total) <= 1e-6);
    }
    SECTION("without loop points the wrap stays at the block start")
    {
        song.loopPoints = false;
        const Run run = generate(song);
        TagTable table(10 * 48'000, kFs);
        int wraps = 0;
        for (const Block& b : run.blocks)
        {
            const TagTable::Change c = table.write(b.w0, b.frames, b.host);
            if (c.kind == TagTable::Change::Kind::Jump)
            {
                ++wraps;
                CHECK_FALSE(c.hostLoopWrap);
                CHECK_FALSE(c.earlyWrap);
                CHECK(c.audioAt == b.w0);
            }
        }
        CHECK(wraps == 3);
    }
}

TEST_CASE("TagTable: lookups agree on FL-like blocks with extra splits", "[t301][tagtable]")
{
    // The same latent FL stream cut two ways: the tags differ by at most FL's own clamp of 0.43 sample, which the host
    // reports at whichever block start follows a clamped wrap.
    Song song;
    song.latency = 1024;
    song.total = 4 * 329'143;
    const Run plain = generate(song);
    std::uint64_t state = 99;
    for (int i = 0; i < 3000; ++i)
        song.extraEdges.push_back(static_cast<std::int64_t>(testaudio::nextUniform(state) * static_cast<double>(song.total)));
    const Run split = generate(song);
    REQUIRE(split.blocks.size() > plain.blocks.size() + 2000);
    const TagTable a = writeRun(plain);
    const TagTable b = writeRun(split);
    double worst = 0.0;
    int playing = 0;
    for (std::int64_t w = 0; w < song.total; ++w)
    {
        const TagTable::Tag x = a.at(w);
        const TagTable::Tag y = b.at(w);
        REQUIRE(x.known);
        REQUIRE(y.known);
        REQUIRE(x.playing == y.playing);
        if (x.playing)
        {
            ++playing;
            worst = std::max(worst, std::abs(x.ppq - y.ppq) / kBps140);
        }
    }
    CHECK(playing == song.total - plain.deckStart);
    CHECK(worst <= 0.429 + 1e-6);
}

TEST_CASE("TagTable: findPpq finds an export's true start behind a latent slot", "[t301][tagtable]")
{
    // M20, M7, 6.8.3: in a render behind a slot of latency L the Deck first gets L - 429 samples of stopped blocks at
    // PPQ 0, then the playing flag 2 ticks early at PPQ -0.0209, and the PPQ reaches 0 exactly at sample L, where FL
    // read -8.6e-15 or -9.3e-13. findPpq(0) must give L, not the next block, and not the stopped blocks at PPQ 0.
    for (const double atStart : {-9.3e-13, -8.6e-15, 0.0})
    {
        INFO("PPQ at the true start: " << atStart);
        const std::int64_t latency = 48'000;
        TagTable table(10 * 48'000, kFs);
        std::int64_t w = 0;
        while (w < latency - 429)
        {
            const int frames = static_cast<int>(std::min<std::int64_t>(512, latency - 429 - w));
            (void)table.write(w, frames, stoppedAt(0.0));
            w += frames;
        }
        while (w < latency + 30'000)
        {
            double ppq = static_cast<double>(w - latency) * kBps140;
            if (w == latency)
                ppq = atStart;
            const int frames = w < latency ? static_cast<int>(latency - w) : 214;
            (void)table.write(w, frames, playingAt(ppq));
            w += frames;
        }
        CHECK(table.at(latency - 429).playing);
        CHECK(table.at(latency - 429).ppq < -0.0208);
        CHECK(std::abs(table.at(latency).ppq) < 1e-9);
        CHECK(table.findPpq(0.0, 0, w) == latency);
        CHECK(table.findPpq(0.0, 0, latency) == -1);
        CHECK(table.findPpq(0.0, latency + 5, w) == latency + 5);
        CHECK(table.findPpq(1.0, 0, w) == latency + static_cast<std::int64_t>(std::ceil(1.0 / kBps140 - 1e-6)));
    }
}

TEST_CASE("TagTable: what the table does not hold is unknown and the oldest entries go first", "[t301][tagtable]")
{
    TagTable table(1024, kFs); // 4 + 4096 entries
    CHECK_FALSE(table.at(std::int64_t{0}).known);
    std::int64_t w = 0;
    while (w < 2'000'000)
    {
        (void)table.write(w, 1000, playingAt(static_cast<double>(w) * kBps140));
        w += 1000;
    }
    CHECK(table.size() == table.capacity());
    CHECK(table.next() == 2'000'000);
    CHECK(table.oldest() > 0);
    CHECK(table.oldest() >= 2'000'000 - table.capacity() * TagTable::kStride);
    CHECK_FALSE(table.at(std::int64_t{0}).known);
    CHECK_FALSE(table.at(table.oldest() - 1).known);
    CHECK(table.at(table.oldest()).known);
    CHECK(table.at(std::int64_t{1'999'999}).known);
    CHECK_FALSE(table.at(std::int64_t{2'000'000}).known);
    CHECK(std::abs(table.at(std::int64_t{1'999'999}).ppq - 1'999'999.0 * kBps140) < 1e-9);

    // An empty table classifies blocks all the same.
    TagTable none;
    CHECK(none.capacity() == 0);
    CHECK(none.write(0, 100, playingAt(0.0)).kind == TagTable::Change::Kind::Start);
    CHECK(none.write(100, 100, playingAt(40.0)).kind == TagTable::Change::Kind::Jump);
    CHECK_FALSE(none.at(std::int64_t{50}).known);

    // A restart forgets everything.
    table.restart(5'000);
    CHECK(table.size() == 0);
    CHECK(table.next() == 5'000);
    CHECK(table.write(5'000, 100, playingAt(1.0)).kind == TagTable::Change::Kind::Start);
    CHECK(table.at(std::int64_t{5'050}).known);
}

TEST_CASE("TagTable: writing and looking up never allocate", "[t301][tagtable]")
{
    Song song;
    song.latency = 1024;
    song.total = 2 * 329'143;
    const Run run = generate(song);
    TagTable table(10 * 48'000, kFs);
    test::AllocationCounter counter;
    int known = 0;
    for (const Block& b : run.blocks)
    {
        (void)table.write(b.w0, b.frames, b.host);
        known += table.at(b.w0).known && table.at(Fix{b.w0, 12345}).known ? 1 : 0;
    }
    const std::int64_t found = table.findPpq(8.0, 0, song.total);
    const std::uint64_t allocations = counter.allocations();
    CHECK(allocations == 0);
    CHECK(known == static_cast<int>(run.blocks.size()));
    CHECK(found == run.deckStart + 429 + static_cast<std::int64_t>(std::ceil(8.0 / kBps140 - 1e-6)));
}

TEST_CASE("TagTable: hearing bar X and FL at Y", "[t301][tagtable]")
{
    // 8.7: bars from 1, one decimal, rounded down.
    TagTable::Tag heard;
    heard.known = true;
    heard.hasPpq = true;
    heard.playing = true;
    heard.ppq = 144.8;
    HostPosition host = playingAt(154.8);
    CHECK(hearingText(heard, host) == "hearing bar 37.2, FL at 39.7");
    heard.ppq = 147.99;
    CHECK(hearingText(heard, host) == "hearing bar 37.9, FL at 39.7");
    CHECK(barOf(0.0, 4.0) == 1.0);
    CHECK(barOf(6.0, 3.0) == 3.0);
    heard.ppq = 9.0;
    CHECK(hearingText(heard, host, 3.0) == "hearing bar 4.0, FL at 52.6");
    heard.known = false;
    CHECK(hearingText(heard, host) == "hearing bar -, FL at 39.7");
    heard.known = true;
    host.hasPpq = false;
    CHECK(hearingText(heard, host, 4.0, "Live") == "hearing bar 3.2, Live at -");
}
