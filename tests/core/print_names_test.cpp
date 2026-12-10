// Print names (T1.08; DESIGN 6.8.5): "<project> <yyyy-mm-dd hhmm> [125-140bpm +196c Bm 10A].wav", the 24-bit
// trim "[24b -2.3dB]" stated in the name, and project names made safe as Windows file and folder names.

#include "spool_core/KeyMath.h"
#include "spool_core/PrintNames.h"
#include "spool_core/Units.h"

#include <catch2/catch_test_macros.hpp>

#include <string>

using namespace spool;
using namespace spool::print;

namespace
{
    const keys::Key kAMinor{9, keys::Mode::Minor};
    const LocalTime kWhen{2026, 12, 9, 14, 12};
}

TEST_CASE("Print names: the design's example 125 to 140 BPM from A minor", "[print]")
{
    NameFields f;
    f.project = "beat";
    f.time = kWhen;
    f.speedCents = units::centsFromRatio(140.0 / 125.0);  // +196.20 c
    f.sourceBpm = 125.0;
    f.sourceKey = kAMinor;
    CHECK(fileStem(f) == "beat 2026-12-09 1412 [125-140bpm +196c Bm 10A]");
}

TEST_CASE("Print names: the BPM pair, cents and key of 8.3's cases", "[print]")
{
    NameFields f;
    f.project = "beat";
    f.time = kWhen;
    f.sourceKey = kAMinor;

    f.sourceBpm = 140.0;
    f.speedCents = units::centsFromRatio(150.0 / 140.0);  // +119.44 c: Bb min (3A)
    CHECK(fileStem(f) == "beat 2026-12-09 1412 [140-150bpm +119c Bbm 3A]");

    f.sourceBpm = 150.0;
    f.speedCents = units::centsFromRatio(140.0 / 150.0);  // -119.44 c: Ab min (1A)
    CHECK(fileStem(f) == "beat 2026-12-09 1412 [150-140bpm -119c Abm 1A]");

    f.sourceBpm = 140.0;
    f.speedCents = 100.0;  // +1 st: 140 becomes 148.325
    CHECK(fileStem(f) == "beat 2026-12-09 1412 [140-148.325bpm +100c Bbm 3A]");

    // The key follows the source's tuning offset (9.1): +45 c of tuning and +10 c of speed is 55 c, B-flat.
    f.speedCents = 10.0;
    f.tuningCents = 45.0;
    CHECK(fileStem(f) == "beat 2026-12-09 1412 [140-140.811bpm +10c Bbm 3A]");
}

TEST_CASE("Print names: unknown fields are left out", "[print]")
{
    NameFields f;
    f.project = "beat";
    f.time = kWhen;
    f.speedCents = units::centsFromRatio(150.0 / 140.0);

    CHECK(fileStem(f) == "beat 2026-12-09 1412 [+119c]");

    f.sourceKey = kAMinor;
    CHECK(fileStem(f) == "beat 2026-12-09 1412 [+119c Bbm 3A]");

    f.sourceKey.reset();
    f.sourceBpm = 140.0;
    CHECK(fileStem(f) == "beat 2026-12-09 1412 [140-150bpm +119c]");

    f.project.clear();
    CHECK(fileStem(f) == "untitled 2026-12-09 1412 [140-150bpm +119c]");

    // A BPM that is not finite and positive gives no pair.
    f.sourceBpm = 0.0;
    CHECK(fileStem(f) == "untitled 2026-12-09 1412 [+119c]");
    f.sourceBpm = -140.0;
    CHECK(fileStem(f) == "untitled 2026-12-09 1412 [+119c]");
}

TEST_CASE("Print names: the 24-bit trim is stated in the name", "[print]")
{
    NameFields f;
    f.project = "beat";
    f.time = kWhen;
    f.speedCents = units::centsFromRatio(140.0 / 125.0);
    f.sourceBpm = 125.0;
    f.sourceKey = kAMinor;
    f.trimTenthsDb = 23;
    CHECK(fileStem(f) == "beat 2026-12-09 1412 [125-140bpm +196c Bm 10A] [24b -2.3dB]");

    f.trimTenthsDb = 1;
    CHECK(fileStem(f) == "beat 2026-12-09 1412 [125-140bpm +196c Bm 10A] [24b -0.1dB]");
}

TEST_CASE("Print names: the tags", "[print]")
{
    CHECK(bpmTag(140.0) == "140");
    CHECK(bpmTag(148.32533) == "148.325");
    CHECK(bpmTag(130.66666666666666) == "130.667");
    CHECK(bpmTag(137.45) == "137.45");
    CHECK(bpmTag(124.0004) == "124");
    CHECK(bpmTag(99.9999) == "100");

    CHECK(centsTag(196.19832) == "+196c");
    CHECK(centsTag(-119.44281) == "-119c");
    CHECK(centsTag(119.5) == "+120c");
    CHECK(centsTag(3.4) == "+3.4c");
    CHECK(centsTag(-0.04) == "-0.0c");  // never "+0c" for a speed that is not 0 (8.4: rounding is never hidden)
    CHECK(centsTag(9.4) == "+9.4c");
    CHECK(centsTag(9.5) == "+10c");
    CHECK(centsTag(2400.0) == "+2400c");

    CHECK(keyTag({11, keys::Mode::Minor}) == "Bm 10A");
    CHECK(keyTag({10, keys::Mode::Minor}) == "Bbm 3A");
    CHECK(keyTag({6, keys::Mode::Minor}) == "F#m 11A");
    CHECK(keyTag({0, keys::Mode::Major}) == "C 8B");
    CHECK(keyTag({10, keys::Mode::Major}) == "Bb 6B");

    CHECK(trimTag(23) == "24b -2.3dB");
    CHECK(trimTag(5) == "24b -0.5dB");
    CHECK(trimTag(100) == "24b -10.0dB");

    CHECK(timeTag({2026, 12, 9, 14, 12}) == "2026-12-09 1412");
    CHECK(timeTag({2027, 1, 2, 3, 4}) == "2027-01-02 0304");
}

TEST_CASE("Print names: project names are made safe for Windows", "[print]")
{
    CHECK(safeName("beat") == "beat");
    CHECK(safeName("my:song*?") == "my_song__");
    CHECK(safeName("a/b\\c|d\"e<f>g") == "a_b_c_d_e_f_g");
    CHECK(safeName("a\tb\x01" "c") == "a_b_c");
    CHECK(safeName("  beat  ") == "beat");
    CHECK(safeName("beat...") == "beat");
    CHECK(safeName("beat. . ") == "beat");
    CHECK(safeName("") == "untitled");
    CHECK(safeName("   ") == "untitled");
    CHECK(safeName("...") == "untitled");

    // Reserved device names, with or without an extension, in any case.
    CHECK(safeName("CON") == "CON_");
    CHECK(safeName("nul") == "nul_");
    CHECK(safeName("com1") == "com1_");
    CHECK(safeName("LPT9.mix") == "LPT9_.mix");
    CHECK(safeName("Aux ") == "Aux_");
    CHECK(safeName("CONSOLE") == "CONSOLE");
    CHECK(safeName("con beat") == "con beat");

    // UTF-8 passes through; invalid bytes become "_".
    CHECK(safeName("Caf\xC3\xA9 \xE2\x99\xAA") == "Caf\xC3\xA9 \xE2\x99\xAA");
    CHECK(safeName("bad\xFF" "byte") == "bad_byte");
    CHECK(safeName("cut\xC3") == "cut_");

    // Cut to 64 bytes of UTF-8 at a character boundary.
    CHECK(safeName(std::string(100, 'a')) == std::string(64, 'a'));
    std::string accents;
    for (int i = 0; i < 40; ++i)
        accents += "\xC3\xA9";  // 2 bytes each
    std::string expected;
    for (int i = 0; i < 32; ++i)
        expected += "\xC3\xA9";
    CHECK(safeName(accents) == expected);
    CHECK(safeName(std::string(63, 'a') + "\xC3\xA9") == std::string(63, 'a'));
    CHECK(safeName(std::string(63, 'a') + " b") == std::string(63, 'a'));
}

TEST_CASE("Print names: the project in the stem is the safe name", "[print]")
{
    NameFields f;
    f.project = "my:beat ";
    f.time = kWhen;
    f.speedCents = -100.0;
    CHECK(fileStem(f) == "my_beat 2026-12-09 1412 [-100c]");
}
