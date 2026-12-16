#pragma once

#include "AnalysisService.h"
#include "DeckSettings.h"
#include "DeckStatus.h"
#include "PrintService.h"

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
//   - the STEP row's steps on the snap's grid, the wheel's steps and the fine step with Shift (8.5 "Steps", added
//     2026-12-16), each one edit, never past the speed's limits;
//   - the state line, the badge and the instruction lines for each corridor state and placement (6.6.3, 6.6.6, 8.8).
//
// MS3 (T3.07) adds the window v2: the states of loop slip, PRE-ROLL, the gestures and Return with their numbers,
// "hearing bar X, FL at Y" and the loop's span on the corridor meter, the fader's shading from the engine's reach, the
// lookahead and loop controls, the gesture buttons' labels, the monitor trim, "reopen in TAPE", and texts that name
// only the Deck's own routes (the Host is parked with MS2, 2026-12-11).
//
// The tab layout (docs/design/deck-layout.md) adds what its status footer and its arm button show: the instruction
// lines sorted into the guidance, the warnings and one short sentence about the export, and the status line's detail.
// `lines` and `notes` keep their contents.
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
        AnalysisService::FileResult printAnalysis;  // Processor::printAnalysis(): the Print panel's file (T3.06)
        PrintService::ExportResult exportPrint;     // printService().exportResult(): the last export's print (T3.05)
        AnalysisService::CaptureResult exportAnalysis; // analysisService().captureResult(): its key, once analysed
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

        // The STEP row (8.5 "Steps", 8.7): the grid is `snap`. Whether each button steps now, and its tooltip: where it
        // goes ("Up to +2 st: RESULT 157.145") or why it cannot ("TAPE plays up to 2x").
        bool stepDownEnabled = false;
        bool stepUpEnabled = false;
        std::string stepDownTip;
        std::string stepUpTip;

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

        // The analysis of the Print panel's file (6.8.2, 9.2 to 9.6; T3.06), for the panel's source line. Empty while
        // no file is loaded.
        std::string printKey;              // "key A min (8A), margin 0.064 over C maj (8B), A4 = 440 (assumed)"
        Tone printKeyTone = Tone::Dim;
        std::string printKeyNote;          // which key names the prints: the typed one, else the detected one
        std::string printTempos;           // 9.6's suggestions: "BPM 140.000 (Deck, file name, 4 bars), 105.000 (3 bars)"

        // The export print (6.8.3; T3.05): PRINT ON EXPORT with its target, the pre-fader line the panel always shows,
        // and the last export's tile.
        bool printArmed = false;           // the arming in effect (off while a reopened save waits, 11.2)
        std::string printArm;              // "PRINT ON EXPORT 140.000 [armed]", "PRINT ON EXPORT +119.44 c"
        std::string printPreFader;         // PrintService::kPreFaderLine
        std::vector<Line> exportPrint;     // the tile: its state and file, PRINT INCOMPLETE in red, its notes; empty before one

        // The instruction lines (8.7, 6.6.6, 6.8.4) and the sticky notes (8.8).
        std::vector<Line> lines;
        std::vector<Note> notes;

        // ---- MS3 (T3.07) ----

        // The corridor meter (6.6.1, 6.6.4, 8.7): one loop's span on the ring, the bar being heard against FL's, and a
        // note under the read head when it has nothing ahead of it (8.8).
        double loopSeconds = 0.0;          // one loop; 0 while none is known
        std::string loopText;              // "one loop = 7.68 s"
        std::string hearing;               // "hearing bar 37.2, FL at 38.4"; empty while nothing under the head is tagged
        std::string meterNote;             // "read head at the newest input: no audio ahead of it exists yet"
        bool reprimeEnabled = false;       // Re-prime (6.6.4): TAPE engaged and playing
        bool hearLive = false;             // hold to hear live is in effect (6.6.6)
        std::string ring;                  // the ring's size in s, as the field shows it ("60")

        // The lookahead and the loop control (6.6.2, 6.6.4, 8.7).
        std::string lookahead;             // "2.00"
        std::string lookaheadTag;          // "PENDING - stop the transport to apply", "capped at 0.50 s while reported"
        Tone lookaheadTagTone = Tone::Dim;
        std::string lookaheadBuys;         // "2.00 s buys 0:16"
        bool reportLookahead = false;
        DeckSettings::LoopSlip loopSetting = DeckSettings::LoopSlip::Auto;
        std::string loopBars;              // the typed length's field: "4"

        // The gesture buttons (6.7, 8.7), each also a host parameter.
        std::string stopLabel;             // "STOP 500 ms"
        std::string dipLabel;              // "DIP x0.5 1 bar"
        std::string bendLabel;             // "BEND -/+ 4 %"
        std::string returnLabel;           // "RETURN bar"
        bool gesturesEnabled = false;      // TAPE engaged and playing in real time: gestures act (T3.04)
        bool stopOn = false;               // the `stop` switch is on: stopped until it is let go

        // The live output (6.6.6): the monitor trim; and the stored "reopen in TAPE" (6.14 restoreTape, 11.2).
        std::size_t trimIndex = 0;         // in kTrimSteps
        std::string trimText;              // "trim -3 dB"
        bool restoreTape = false;

        // ---- the tab layout (docs/design/deck-layout.md) ----

        // `lines` sorted by what each line is for, with nothing lost: every line of `lines` is part of `guide`, or is
        // the "Export ..." line that `exportShort` says in short, or is one of `warnings`.
        std::string guide;                 // the guidance lines of `lines`, joined with one space; never a warning
        std::string exportShort;           // the sentence beside PRINT ON EXPORT: "Your export also writes the 150.000
                                           // BPM print."; empty at ratio 1 and with FL at the new tempo
        // What the footer says on every tab: the standing export warning, then the automated-speed line, as in
        // `lines`; then the first line of `exportPrint` while the export's print is incomplete or failed (8.8: PRINT
        // INCOMPLETE is red and sticky in the window, and its tile is on the Print tab alone).
        std::vector<Line> warnings;

        // The status line beside the badge: the state without its badge while the tape plays ("LOOP 4 bars - audio
        // 2.3 s old ..."), bypassed or exporting; the guide in THRU and while TAPE rests (stopped, starved, idle, not
        // yet engaged). Beside its badge the state does not say the badge's words again ("HOLDING 4.0 s" beside
        // "1.00x") and does not open with a bracket ("MASTER role: held speed not in FL's file" beside "EXPORT").
        // Its tone is the state's, or Normal for the guide.
        std::string statusDetail;
        Tone statusDetailTone = Tone::Normal;
        // What the state says after its badge while the guidance has the detail, to stand beside the badge: STARVED's
        // reason ("nothing banked", "LOOP NOT REPEATING", "loop longer than the ring"; 8.8), "CLAMPED at 2.00x" while
        // stopped, why the ring failed. Empty when the detail is the state, and when there is no badge.
        std::string statusAside;
        Tone statusAsideTone = Tone::Normal;
    };

    // The monitor trim's steps (6.6.6, 6.14), in dB.
    inline constexpr double kTrimSteps[] = {0.0, -1.0, -3.0, -6.0};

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
    // LOCK (9.2): the key detected in the Print panel's file, and its tuning (to 0.01 c), into the state as the typed
    // key. A problem when no key was detected.
    [[nodiscard]] Edit lockDetectedKey(const Inputs& in);

    // The fader (8.5): an absolute position in percent, put on the range's grid, then snapped (FL at the original
    // tempo only; at the new tempo the window shows snapAdvice instead). A fine position (a Shift-drag) is not snapped:
    // under a grid a snapped fine move would not move at all.
    [[nodiscard]] Edit faderTo(const Inputs& in, double percent, bool fine = false);
    [[nodiscard]] Edit faderReset(const Inputs& in);  // double-click: 0, not snapped
    // A step (8.5 "Steps", the STEP row's - and +): direction -1 or +1, one step on the snap's grid from the speed as
    // stored. OFF moves to the next whole percent of the total, SEMITONE to its next whole semitone, KEY to its next
    // exact landing on a key (100 n - d0); a total on the grid moves a whole step, one off it lands on it. One edit,
    // as a typed value is. Empty (nothing to do, nothing to say) when the landing is past the speed's limits (-2400 ..
    // +2400 c, and 2x while TAPE is in effect; a speed already past one steps back towards it), and with FL at the new
    // tempo, where the ratio is fixed by two tempos and the advice names FL's tempo instead.
    [[nodiscard]] Edit stepSpeed(const Inputs& in, int direction);
    // A notch of the wheel over the ruler, or Up or Down on a step button: one step, as stepSpeed. With `fine` (Shift),
    // and for the wheel with FL at the new tempo: one fine step of the range (0.02 %, 0.05 % or 0.5 %) from the
    // speed's place on its grid, not snapped. Neither is held to the ruler's span (typed values are not either); both
    // stop at the speed's limits, as a step does.
    [[nodiscard]] Edit wheelStep(const Inputs& in, int direction, bool fine);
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
    // PRINT ON EXPORT (6.8.3 step 1): arms or disarms the export print. The calculator never arms it.
    [[nodiscard]] Edit setPrintArmed(const Inputs& in, bool armed);
    [[nodiscard]] Edit typeProject(const Inputs& in, std::string_view text);
    [[nodiscard]] Edit typePrintSpeeds(const Inputs& in, std::string_view text);

    // MS3's controls (T3.07): the lookahead in seconds (0 .. 60; a reported one is cut to 0.5 s by the engine, and the
    // hint says so), its report switch, the loop control (AUTO, OFF, or TYPED with 1 .. 64 bars), the ring's size
    // (10 .. 300 s, used from the next stop), the monitor trim (one of kTrimSteps) and "reopen in TAPE" (restoreTape).
    [[nodiscard]] Edit typeLookahead(const Inputs& in, std::string_view text);
    [[nodiscard]] Edit setReportLookahead(const Inputs& in, bool on);
    [[nodiscard]] Edit chooseLoop(const Inputs& in, DeckSettings::LoopSlip loop);
    [[nodiscard]] Edit typeLoopBars(const Inputs& in, std::string_view text);
    [[nodiscard]] Edit typeRing(const Inputs& in, std::string_view text);
    [[nodiscard]] Edit chooseTrim(const Inputs& in, double db);
    [[nodiscard]] Edit setRestoreTape(const Inputs& in, bool on);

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
