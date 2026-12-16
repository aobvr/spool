#pragma once

#include "spool_core/KeyMath.h"
#include "spool_core/Units.h"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// The strip's view-model: one stored speed and every view of it (DESIGN 8.1 to 8.5, 9.1), shared by the Deck's
// window (T1.10) and the Host's (MS2). Plain C++ on top of spool_core, with no JUCE, so the rules are tested
// without a window (plugins/deck/tests/view_model_test.cpp).
//
// The rules it carries:
//   - One source of truth (8.1). r = tempoRatio * 2^(cents / 1200). Everything on screen is computed from the
//     stored double, never from a displayed value (8.4).
//   - Typing into a "total" field solves for the stored cents and never changes a declared BPM (anti-goal X6).
//   - Typed numbers keep 8.4's "accepted on entry" decimals: percent 4, semitones 3, cents 2, Hz 2; ratios and
//     BPMs keep what was typed ("full precision kept").
//   - The window's fader is linear in percent inside the chosen range (8.5); its values sit on the range's fine-step
//     grid (0.02 %, 0.05 % or 0.5 %, as on Pioneer decks).
//   - Snap quantises what the user enters with the fader, when they enter it (8.5, rev-pu PU27), and it is the grid a
//     step moves on (8.5 "Steps"). Typed values are exact: typing "+119.44 c" stores +119.44 c whatever the snap.
//
// Everything here allocates only for text: UI thread only.
namespace spool::common::strip
{
    // The colour a piece of text is shown in.
    enum class Tone : unsigned char
    {
        Normal,
        Dim,      // secondary text, tags
        Accent,   // TAPE and true varispeed
        Good,     // LOCKED
        Warning,  // STARVED, MANUAL without a host tempo, the standing export warning
        Hint,     // a line that follows an edit ("now set FL's tempo to 148.325")
    };

    // ---- 8.4: what the user types ----

    enum class Field : unsigned char
    {
        Percent,    // "+7.143", "7.143 %"
        Semitones,  // "+1", "1.194 st", "+1 st +19.4 c"
        Cents,      // "+119.44", "119.44 c"
        Ratio,      // "1.12", "x1.12", "15/14", "6:5"
        Hz,         // "432", "432 Hz", "44.1k", "48 kHz"
        Bpm,        // "140", "140.5 bpm"
        Ms,         // "80", "80 ms"
    };

    // The decimals 8.4 accepts on entry: percent 4, semitones 3, cents 2, Hz 2. -1: all of them (ratios, BPM, ms).
    [[nodiscard]] int acceptedDecimals(Field field) noexcept;

    // A typed number for a field, rounded to its accepted decimals; nothing when the text is not a finite number of
    // that kind. A leading '+' and the field's units are accepted; nothing else is (so "7.1 st" is not a percent).
    [[nodiscard]] std::optional<double> parseNumber(Field field, std::string_view text);

    // A source tuning (9.2) typed as cents ("+7.85", "-12 c") or as A4 in Hz ("442 Hz", "A4 = 442", or a bare
    // number above 100, which cannot be cents): cents from A4 = 440, clamped to the stored -50 .. +50.
    [[nodiscard]] std::optional<double> parseTuningCents(std::string_view text);

    // ---- 8.1: the arithmetic of one strip ----

    struct Strip
    {
        keys::Setting setting = keys::Setting::DeckOriginalTempo;
        double cents = 0.0;                  // the stored offset (Host) or speed (Deck)
        double hostBpm = 120.0;              // Bh: the host's tempo, or the manual one
        std::optional<double> declaredBpm;   // Bs (Host, TEMPO), SOURCE (Deck, original; none: "= host"), Bo (Deck,
                                             // new; none: not typed yet)
        double tuningCents = 0.0;            // d0, the source's tuning offset (9.1)
        std::optional<keys::Key> sourceKey;  // typed (MS1), detected or linked later
    };

    // The part of r the stored cents do not set (8.1): Bh / Bs in TEMPO lock, Bh / Bo with the Deck at the new tempo
    // (1 while Bo is not known), 1 otherwise.
    [[nodiscard]] double tempoRatio(const Strip& strip) noexcept;
    [[nodiscard]] double totalRatio(const Strip& strip) noexcept;
    [[nodiscard]] double totalCents(const Strip& strip) noexcept;

    // The left BPM: SOURCE (declared, or the host's tempo for the Deck's "= host"), Bs or Bo.
    [[nodiscard]] double declaredOrHostBpm(const Strip& strip) noexcept;

    // Whether the strip's landing advice and snaps can be phrased: a Deck at the new tempo needs its ORIGINAL.
    [[nodiscard]] bool landingKnown(const Strip& strip) noexcept;

    // The strip as KeyMath's SpeedSetting, for its landing functions.
    [[nodiscard]] keys::SpeedSetting speedSetting(const Strip& strip) noexcept;

    // Typing a total (percent, semitones, cents, ratio, a Hz pair): the stored cents that give it,
    // 1200 * log2(typed / tempoRatio), clamped to [minCents, maxCents]. A declared BPM never moves (X6).
    [[nodiscard]] double centsForTotal(const Strip& strip, double typedRatio, double minCents, double maxCents) noexcept;

    // The views of a total ratio, at 8.4's precision: "+7.143", "+1.194", "+119.44", "1.071429", "+1 st +19.4 c".
    struct Totals
    {
        std::string percent;
        std::string semitones;
        std::string cents;
        std::string ratio;
        std::string semitonesAndCents;
    };

    [[nodiscard]] Totals totals(double ratio);

    // ---- 8.2: the Hz pair ----

    // "from" defaults to A4 = 440, so "to" is what A4 becomes. Presets are units::kHzPairPresets.
    inline constexpr double kDefaultHzFrom = units::kConcertA4Hz;

    // The ratio a typed "to" gives with a "from" (f_to / f_from); nothing for values that are not > 0.
    [[nodiscard]] std::optional<double> ratioFromHzPair(double fromHz, double toHz) noexcept;

    // ---- 8.5: the fader ----

    // The range buttons' names as stored (6.14 faderRange): "6", "8", "10", "16", "WIDE", "custom". Anything else
    // reads as the default, 10.
    [[nodiscard]] units::FaderRange rangeFromName(std::string_view name) noexcept;
    [[nodiscard]] std::string_view rangeName(units::FaderRange range) noexcept;

    inline constexpr std::size_t kRangeCount = 6;
    inline constexpr units::FaderRange kRanges[kRangeCount] = {units::FaderRange::Pct6, units::FaderRange::Pct8,
                                                                units::FaderRange::Pct10, units::FaderRange::Pct16,
                                                                units::FaderRange::Wide, units::FaderRange::Custom};

    // The fader's value for stored cents: the percent of their ratio, (2^(c / 1200) - 1) * 100.
    [[nodiscard]] double percentForCents(double cents) noexcept;

    // The stored cents for a fader position in percent, clamped to [minCents, maxCents]. Positions at or below
    // -100 % (a stop, which is the Deck's Stop gesture, not a fader position) give minCents.
    [[nodiscard]] double centsForPercent(double percent, double minCents, double maxCents) noexcept;

    // The nearest multiple of the range's fine step.
    [[nodiscard]] double onGrid(double percent, double step) noexcept;

    // A fader position as the fader enters it: inside the span and on its grid.
    [[nodiscard]] double faderPosition(double percent, const units::FaderSpan& span) noexcept;

    // The end labels of a span: "-10" and "+10", "-75" and "+100", "-12.5" and "+12.5".
    [[nodiscard]] std::string spanEndText(double percent);

    // ---- 8.5: snap ----

    enum class Snap : unsigned char
    {
        Off,
        Semitone,  // the total moved to the nearest whole number of semitones
        Key,       // the total moved to the nearest exact landing on a key, given d0: 2^((100 n - d0) / 1200)
    };

    // The stored cents a snap makes of entered ones, for this strip's tempo ratio. With a tempo ratio of 1 the
    // result is exact (100 n, or 100 n - d0).
    [[nodiscard]] double snappedCents(Snap snap, const Strip& strip, double enteredCents) noexcept;

    // ---- 8.5: steps ----

    // One step on a snap's grid (8.5 "Steps"): the stored cents whose total is the next grid point strictly above
    // (direction > 0) or below (direction < 0) this strip's total. The grid is the snap's: the whole percents of the
    // total for Off (the Deck's `1 %`), its whole semitones, or its exact key landings, 100 n - d0. A total on the grid
    // (within keys::kExactCents) moves a whole step; one off it lands on it. A step up whose landing is above maxCents,
    // or down whose landing is below minCents, is not taken (nothing): a speed already past a limit can step back
    // towards it, one point at a time. A landing within keys::kExactCents of a limit is the limit exactly. With a tempo
    // ratio of 1 the result is exact. Nothing for stored cents that are not finite, and for a direction of 0.
    [[nodiscard]] std::optional<double> steppedCents(Snap snap, const Strip& strip, int direction, double minCents,
                                                     double maxCents) noexcept;

    // ---- lists of speeds ("140 and 110", 6.8.2) ----

    // Further print speeds as typed: bare numbers are result BPMs at sourceBpm (when it is known, > 0), and numbers
    // with a unit are totals: "+5 %", "-1 st", "+50 c", "x1.12". Separated by commas, semicolons, spaces or "and".
    // Each becomes cents (the stored unit). Nothing when any item is not understood.
    [[nodiscard]] std::optional<std::vector<double>> parseSpeedList(std::string_view text, double sourceBpm);

    // The list as BPMs at sourceBpm ("140.000, 110.000"), or as cents when sourceBpm is not known.
    [[nodiscard]] std::string speedListText(const std::vector<double>& cents, double sourceBpm);
}
