#pragma once

#include "DeckSettings.h"
#include "DeckStatus.h"

#include "common/StripModel.h"

#include "spool_core/KeyMath.h"

#include <juce_core/juce_core.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// The Deck window's view-model (PLAN T1.10; DESIGN 6.2, 6.6.3, 6.6.6, 6.8.4, 8.1 to 8.8, 9.1). It turns what the
// processor reports (DeckSettings, DeckStatus) into every text the window shows, and every user action into an Edit:
// a new speed, a settings patch, a mode, a hint. The window (Editor.cpp) only draws views and applies edits; all the
// rules live here, so plugins/deck/tests/view_model_test.cpp checks them without a window or a host:
//   - typing any field gives the right speed and never changes a declared BPM (anti-goal X6);
//   - the "FL is at" switch's question and the reverse-flip rule (6.2);
//   - snap as input quantisation (8.5) and the key readout's hysteresis (9.1);
//   - the state line, the badge and the instruction lines for each corridor state and placement (6.6.3, 6.6.6, 8.8).
//
// MS1 shows seconds only for the lag ("hearing bar X, FL at Y" needs the tag table, MS3). The armed export print, the
// lookahead, loop slip, gestures, hold-to-hear-live and the monitor trim are MS3's and are not offered.
//
// UI thread only (text allocates).
namespace spool::deck::view
{
    using Tone = common::strip::Tone;

    struct Line
    {
        std::string text;
        Tone tone = Tone::Normal;
    };

    // A sticky note and the kNote... bit that dismisses it.
    struct Note
    {
        std::uint32_t bit = 0;
        std::string text;
    };

    // What only the window keeps.
    struct WindowState
    {
        double hzFrom = common::strip::kDefaultHzFrom;          // the Hz pair's "from": A4 = 440 by default
        keys::Notation notation = keys::Notation::NoteNames;    // note names or Camelot first (9.1)
        bool keyBoth = false;                                   // the key readout's hysteresis, as last shown
    };

    struct Inputs
    {
        DeckSettings settings;  // Processor::settings(): the stored settings and the parameters' values
        DeckStatus status;      // Processor::status()
        WindowState window;
    };

    // ---- the strip's arithmetic for the Deck (8.1, 6.2) ----

    // The host's tempo, or the manual one when the host sends none or "force manual" is on (8.8).
    [[nodiscard]] double hostBpm(const Inputs& in) noexcept;
    [[nodiscard]] bool atNewTempo(const Inputs& in) noexcept;
    [[nodiscard]] bool tapeSelected(const Inputs& in) noexcept;  // TAPE is the mode in effect (no resume waiting)
    [[nodiscard]] common::strip::Strip strip(const Inputs& in);
    [[nodiscard]] double totalRatio(const Inputs& in);
    // SOURCE (FL at the original tempo: typed, or the host's tempo) or ORIGINAL (at the new tempo; 0 when not typed).
    [[nodiscard]] double sourceBpm(const Inputs& in) noexcept;

    // ---- the view ----

    struct View
    {
        // Header (8.7): mode buttons, badge, state, resume, latency.
        bool tape = false;                 // the TAPE button is lit (mode TAPE, no resume waiting)
        std::string badge;                 // "TRUE VARISPEED", "1.00x (STARVED)", "STOPPED: 1.00x", ...; empty in THRU
        Tone badgeTone = Tone::Normal;
        std::string state;                 // the corridor state with its numbers (6.6.3)
        Tone stateTone = Tone::Normal;
        std::string resume;                // "TAPE +119.44 c (print armed): resume", or empty
        std::string latency;               // "66 smp 1.38 ms"

        // "FL is at" and placement (6.2, 6.6.6).
        bool newTempo = false;
        bool newTempoAllowed = true;       // TAPE forces "the original tempo"
        std::string placement;             // "Master (auto)", "a track: 'Bus 2' (auto)", "not known: say where"
        PlacementSetting placementSetting = PlacementSetting::Auto;

        // The BPM row (8.1, 8.7, 8.8).
        std::string leftLabel;             // "SOURCE", "HOST" (no SOURCE typed and the manual tempo in use), "ORIGINAL"
        std::string leftValue;             // "125.000"; empty for an ORIGINAL not typed yet
        std::string leftTag;               // "HOST", "TYPED", "MANUAL" or empty
        Tone leftTagTone = Tone::Dim;
        bool leftSetsManual = false;       // typing the left field sets the manual BPM
        bool sourceIsHost = false;         // "= host" is in effect (SOURCE follows FL)
        std::string rightLabel;            // "RESULT" or "HOST"
        std::string rightValue;
        std::string rightTag;              // "HOST", "MANUAL" or empty
        Tone rightTagTone = Tone::Dim;
        bool rightEditable = true;         // RESULT always; HOST only when the manual tempo is in use
        bool manualForce = false;
        std::string tempoNote;             // "the host sends no tempo", or empty

        // The TOTAL row (8.1, 8.2, 8.4).
        common::strip::Totals totals;
        std::string hzFrom;                // "440.00"
        std::string hzTo;                  // "471.43"

        // The KEY row (9.1, 9.2).
        std::string typedKey;              // "A min (8A)", or empty
        std::string tuning;                // "+0.00 c"
        std::string reading;               // "Bb min (3A) +19.4 c", "between ... and ...", "+1 st +19.4 c"
        bool readingBoth = false;          // the hysteresis state now (keep it in WindowState)
        std::string a4;                    // "A4 = 445.0"
        std::string landing;               // "exact +1 st at RESULT 148.325"
        std::string keepTempo;             // at the new tempo: "keep 124.000: shift the vocal ..."
        std::string snapAdvice;            // at the new tempo with a snap: "set FL to 148.325 for exactly +1 st"

        // The SPEED fader and its row (8.5).
        double faderLow = -10.0;
        double faderHigh = 10.0;
        double faderStep = 0.05;
        double faderPercent = 0.0;         // the speed's percent
        std::string faderText;             // "+12.000 %"
        std::string faderLowText;          // "-10"
        std::string faderHighText;         // "+10"
        double shadeFrom = 0.0;            // the part that cannot be honoured now (6.6.3); none when shadeFrom >= shadeTo
        double shadeTo = 0.0;
        double unreachableBelow = -1000.0; // custom spans below -75 %: the parameter ends at -2400 c
        std::string bankText;              // "bank 4.00 s = 40.0 s at this speed"
        std::size_t rangeIndex = 2;        // in kRanges
        std::string customPercent;         // "10"
        DeckSettings::Snap snap = DeckSettings::Snap::Off;
        std::string glide;                 // "80"

        // The corridor meter (6.6.3), TAPE only.
        bool corridorVisible = false;
        double ringSeconds = 0.0;          // C; 0 without a ring
        double headSeconds = 0.0;          // d: the read head's distance from the newest input
        double restSeconds = 0.0;          // d0
        std::string corridorText;          // "lag 2.30 s", "bank 0.62 s", "at rest"
        std::string ringText;              // "ring 60 s"
        bool returnEnabled = false;        // Return (MS1: an immediate resync to rest)
        Tone corridorTone = Tone::Normal;

        // Print (6.8.2, 6.8.4): what the panel takes from the Deck's settings.
        ExportRole exportRole = ExportRole::Master;
        std::string project;               // the project name; empty: "untitled"
        std::string printSpeeds;           // the further speeds: "140.000, 110.000"
        std::string printTotal;            // what PRINT prints first: "140.000 BPM (+196.20 c)", "+196.20 c"

        // The instruction lines (8.7, 6.6.6, 6.8.4) and the sticky notes (8.8).
        std::vector<Line> lines;
        std::vector<Note> notes;
    };

    [[nodiscard]] View makeView(const Inputs& in);

    // The state line alone (also used by makeView).
    [[nodiscard]] Line stateLine(const Inputs& in);

    // ---- edits ----

    struct Edit
    {
        std::optional<double> speedCents;  // a new speed: one gesture the host sees
        juce::var settings;                // a patch of SETT keys for Processor::applySettings, or void
        std::optional<DeckMode> mode;      // Processor::setMode
        std::optional<double> hzFrom;      // the window's Hz "from"
        std::string hint;                  // a line to show after the edit
        std::optional<double> hintClearsAtBpm; // the hint goes when the host's tempo reaches this
        std::string problem;               // why a typed text was not taken; nothing else is set then

        [[nodiscard]] bool hasSetting(const char* key) const;
        [[nodiscard]] juce::var setting(const char* key) const;
        [[nodiscard]] bool empty() const;
    };

    // The speed range the window sets: the parameter's -2400 .. +2400 c (8.5: typed values reach the full range).
    inline constexpr double kMinCents = -DeckSettings::kMaxSpeedCents;
    inline constexpr double kMaxCents = DeckSettings::kMaxSpeedCents;

    // Typing a total (percent, semitones, cents or the ratio): solves for the speed (8.1). Never snapped.
    [[nodiscard]] Edit typeTotal(const Inputs& in, common::strip::Field field, std::string_view text);
    // The Hz pair (8.2): typing "to" solves with the window's "from"; typing "from" changes only the reference;
    // a preset sets both.
    [[nodiscard]] Edit typeHzTo(const Inputs& in, std::string_view text);
    [[nodiscard]] Edit typeHzFrom(const Inputs& in, std::string_view text);
    [[nodiscard]] Edit chooseHzPreset(const Inputs& in, std::size_t preset);
    [[nodiscard]] Edit resetHzFrom(const Inputs& in);  // back to A4 = 440

    // The BPM row (8.1, 6.2).
    [[nodiscard]] Edit typeResult(const Inputs& in, std::string_view text);    // solves for the speed
    [[nodiscard]] Edit typeLeft(const Inputs& in, std::string_view text);      // SOURCE, ORIGINAL, or the manual BPM
    [[nodiscard]] Edit typeSource(const Inputs& in, std::string_view text);    // declares SOURCE; the speed is kept
    [[nodiscard]] Edit sourceEqualsHost(const Inputs& in);
    [[nodiscard]] Edit typeOriginal(const Inputs& in, std::string_view text);  // sets ORIGINAL; the speed is kept
    [[nodiscard]] Edit originalEqualsHost(const Inputs& in);
    [[nodiscard]] Edit originalHalf(const Inputs& in);
    [[nodiscard]] Edit originalDouble(const Inputs& in);
    [[nodiscard]] Edit typeHostBpm(const Inputs& in, std::string_view text);   // the manual BPM
    [[nodiscard]] Edit setManualForce(const Inputs& in, bool on);

    // The KEY row (9.2).
    [[nodiscard]] Edit typeKey(const Inputs& in, std::string_view text);
    [[nodiscard]] Edit typeTuning(const Inputs& in, std::string_view text);

    // The fader (8.5): an absolute position in percent, put on the range's grid, then snapped (FL at the original
    // tempo only; at the new tempo the window shows snapAdvice instead).
    [[nodiscard]] Edit faderTo(const Inputs& in, double percent);
    [[nodiscard]] Edit faderReset(const Inputs& in);  // double-click: 0, not snapped
    [[nodiscard]] Edit chooseRange(const Inputs& in, std::size_t rangeIndex);
    [[nodiscard]] Edit typeCustomRange(const Inputs& in, std::string_view text);
    [[nodiscard]] Edit chooseSnap(const Inputs& in, DeckSettings::Snap snap);
    [[nodiscard]] Edit typeGlide(const Inputs& in, std::string_view text);

    // Modes and the "FL is at" switch (6.2).
    inline constexpr const char* kFlipQuestion = "Is FL already at the new tempo?";
    inline constexpr const char* kFlipYes = "Yes";
    inline constexpr const char* kFlipNo = "No, I am about to change it";

    enum class FlipAnswer
    {
        AlreadyThere,   // ORIGINAL takes the last declared value or waits to be typed; the speed is kept
        AboutToChange,  // ORIGINAL := Bh and the speed := 0; "now set FL's tempo to <Bh * r>"
    };

    // Original -> new (the window asks kFlipQuestion first). Refused in TAPE, which needs the original tempo.
    [[nodiscard]] Edit flipToNew(const Inputs& in, FlipAnswer answer);
    // New -> original: speed := 1200 log2(Bh / Bo) + speed, so the total is unchanged; "set FL back to <Bo>".
    [[nodiscard]] Edit flipToOriginal(const Inputs& in);
    // The mode buttons. TAPE from "the new tempo" flips back first (6.2), as one edit.
    [[nodiscard]] Edit pressMode(const Inputs& in, DeckMode mode);
    [[nodiscard]] Edit choosePlacement(const Inputs& in, PlacementSetting placement);

    // Print (6.8.2, 6.8.4).
    [[nodiscard]] Edit chooseRole(const Inputs& in, ExportRole role);
    [[nodiscard]] Edit typeProject(const Inputs& in, std::string_view text);
    [[nodiscard]] Edit typePrintSpeeds(const Inputs& in, std::string_view text);

    // A host tempo step seen by the window while the speed is not 0 (6.2), or empty:
    //   - SOURCE on "= host": "RESULT follows FL's tempo; speed held at +119.44 c";
    //   - in TAPE, whatever SOURCE is: "Changing FL's tempo and the Deck's speed at the same time applies both"
    //     (after the first, when both apply).
    [[nodiscard]] std::string tempoFollowHint(const Inputs& in, double previousHostBpm);

    // ---- formatting used by the window ----

    // "2:40.714" (8.7's print length), "0:05.000"; "-" for a negative or non-finite length.
    [[nodiscard]] std::string lengthText(double seconds);
    // A linear peak as "-0.3 dBFS"; "-inf dBFS" for silence.
    [[nodiscard]] std::string dbfsText(double linear);
    // "1.2 GB", "340 MB", "12 kB", "0 B".
    [[nodiscard]] std::string bytesText(std::uint64_t bytes);
}
