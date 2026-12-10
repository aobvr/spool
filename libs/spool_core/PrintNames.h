#pragma once

#include "spool_core/KeyMath.h"

#include <optional>
#include <string>
#include <string_view>

// The names of prints (DESIGN 6.8.5):
//
//     <project> <yyyy-mm-dd hhmm> [125-140bpm +196c Bm 10A].wav
//
// the BPM pair, the speed in cents and the resulting key when known, so FL's unshifted file can never be
// mistaken for the print; and with the 24-bit trim, " [24b -2.3dB]" after it. The folder is
// <printFolder>\<project>\. A name that exists gets " (2)", " (3)" and so on (PrintFile does that).
//
// Text in and out is UTF-8. These functions allocate: not for the audio thread.

namespace spool::print
{
    struct LocalTime
    {
        int year = 2026;
        int month = 1;
        int day = 1;
        int hour = 0;
        int minute = 0;
    };

    struct NameFields
    {
        std::string project;                  // the Deck's project name; empty reads "untitled"
        LocalTime time;                       // when PRINT was pressed
        double speedCents = 0.0;              // the print's speed, as stored
        double sourceBpm = 0.0;               // finite and > 0: the BPM pair "<source>-<source * r>bpm"
        std::optional<keys::Key> sourceKey;   // known: the resulting key, "Bm 10A"
        double tuningCents = 0.0;             // the source's tuning offset d0, for the resulting key (9.1)
        int trimTenthsDb = 0;                 // > 0: the 24-bit trim, " [24b -2.3dB]"
    };

    // "beat 2026-12-09 1412 [125-140bpm +196c Bm 10A]", with " [24b -2.3dB]" after it for a trim. A field
    // that is unknown is left out: "untitled 2026-12-09 1412 [+119c]".
    [[nodiscard]] std::string fileStem(const NameFields& fields);

    // The project as a file and folder name: characters Windows does not allow (< > : " / \ | ? * and control
    // characters) become "_", invalid UTF-8 becomes "_", leading and trailing spaces and trailing dots go, the
    // length is cut to kMaxProjectBytes of UTF-8 at a character boundary, a reserved device name (CON, PRN,
    // AUX, NUL, COM0-9, LPT0-9, with or without an extension) gets "_" appended, and nothing left reads
    // "untitled".
    inline constexpr std::size_t kMaxProjectBytes = 64;
    [[nodiscard]] std::string safeName(std::string_view utf8);

    // The parts of the bracket:
    //   bpmTag(140.0) "140", bpmTag(148.3253) "148.325": three decimals at most (8.4), trailing zeros dropped;
    //   centsTag(196.2) "+196c", centsTag(-119.44) "-119c": whole cents, with one decimal below 9.5 c so a
    //       small speed never reads "+0c" ("+3.4c");
    //   keyTag(B minor) "Bm 10A", keyTag(C major) "C 8B": the wheel's spelling and the Camelot code;
    //   trimTag(23) "24b -2.3dB".
    [[nodiscard]] std::string bpmTag(double bpm);
    [[nodiscard]] std::string centsTag(double cents);
    [[nodiscard]] std::string keyTag(keys::Key key);
    [[nodiscard]] std::string trimTag(int trimTenthsDb);

    // "2026-12-09 1412".
    [[nodiscard]] std::string timeTag(const LocalTime& time);
}
