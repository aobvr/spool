#pragma once

#include <array>
#include <string>
#include <string_view>

// Units and conversions (DESIGN 8.1 to 8.5). Every unit is a view of one speed ratio r > 0: above 1 is
// faster and higher. The plugins store cents (8.1); everything else on screen is computed here, from
// the stored double, never from a displayed value (8.4).
//
// The conversions are pure arithmetic: allocation-free, noexcept and safe on the audio thread. They do
// not validate their inputs: a ratio, BPM, length or frequency must be > 0, or the result is inf or NaN.
// The format* functions build display text (8.4) and allocate: UI thread only. They never use the C
// locale, so the decimal point is always ".".

namespace spool::units
{
    // ---- 8.2: percent, cents, semitones ----

    [[nodiscard]] double percentFromRatio(double r) noexcept;            // (r - 1) * 100
    [[nodiscard]] double ratioFromPercent(double percent) noexcept;      // 1 + p / 100
    [[nodiscard]] double centsFromRatio(double r) noexcept;              // 1200 * log2(r)
    [[nodiscard]] double ratioFromCents(double cents) noexcept;          // 2^(c / 1200)
    [[nodiscard]] double semitonesFromRatio(double r) noexcept;          // 12 * log2(r)
    [[nodiscard]] double ratioFromSemitones(double semitones) noexcept;  // 2^(s / 12)

    // ---- 8.2: the BPM pair and length ----

    [[nodiscard]] double bpmOut(double inBpm, double r) noexcept;                   // B_out = B_in * r
    [[nodiscard]] double bpmIn(double outBpm, double r) noexcept;                   // B_in = B_out / r
    [[nodiscard]] double ratioFromBpmPair(double inBpm, double outBpm) noexcept;    // B_out / B_in
    [[nodiscard]] double lengthOut(double inLength, double r) noexcept;             // len / r
    [[nodiscard]] double ratioFromLengths(double inLength, double outLength) noexcept;  // len_in / len_out

    // ---- 8.2: the three Hz readings ----

    inline constexpr double kConcertA4Hz = 440.0;

    // "What A4 becomes": 440 * r, the number FL's Master Pitch accepts as "tuning of A".
    [[nodiscard]] double a4BecomesHz(double r) noexcept;
    [[nodiscard]] double ratioFromA4Hz(double a4Hz) noexcept;  // f / 440

    // "From -> to": a tuning reference (440 -> 432), a note pair, or sample-rate style (44,100 -> 48,000).
    [[nodiscard]] double hzTo(double fromHz, double r) noexcept;                // f_to = f_from * r
    [[nodiscard]] double ratioFromHzPair(double fromHz, double toHz) noexcept;  // f_to / f_from

    // "Equivalent tuning", display only: 440 * 2^(residual / 1200), where the residual is what is left
    // after the nearest semitone (9.1, keys::KeyReading).
    [[nodiscard]] double equivalentA4Hz(double residualCents) noexcept;

    // A source tuning typed as A4 in Hz (9.2), as cents from A4 = 440: 1200 * log2(f / 440). The
    // inverse is equivalentA4Hz.
    [[nodiscard]] double tuningCentsFromA4Hz(double a4Hz) noexcept;

    // The presets of the Hz "from -> to" pair (8.2), in the design's order. The ratio of a preset is
    // ratioFromHzPair(from, to); the record speeds are covered by the same pair.
    struct HzPairPreset
    {
        std::string_view label;
        double from;
        double to;
    };

    inline constexpr std::array<HzPairPreset, 6> kHzPairPresets{{
        {"440 -> 432", 440.0, 432.0},
        {"432 -> 440", 432.0, 440.0},
        {"44.1k -> 48k", 44100.0, 48000.0},
        {"48k -> 44.1k", 48000.0, 44100.0},
        {"33 1/3 -> 45", 100.0 / 3.0, 45.0},
        {"45 -> 33 1/3", 45.0, 100.0 / 3.0},
    }};

    // ---- 8.2: turntable ----

    inline constexpr double kRpm33 = 100.0 / 3.0;  // 33 1/3
    inline constexpr double kRpm45 = 45.0;
    inline constexpr double kRpm78 = 78.0;

    [[nodiscard]] double ratioFromTurntable(double rpmCut, double rpmPlay) noexcept;  // rpm_play / rpm_cut

    // ---- 8.1: one source of truth ----

    // Each plugin's total ratio, r = tempoRatio * 2^(cents / 1200):
    //   Spool Host     tempoRatio = Bh / Bs in TEMPO lock, 1 in FIXED; cents = the offset
    //   Spool Deck     FL at the original tempo: tempoRatio = 1; at the new tempo: Bh / Bo; cents = the speed
    [[nodiscard]] double totalRatio(double tempoRatio, double cents) noexcept;

    // Typing into a "total" field (percent, semitones, cents, ratio, a Hz pair) solves for the stored
    // cents and never for a declared BPM (8.1, anti-goal X6): 1200 * log2(typed / tempoRatio).
    [[nodiscard]] double offsetForTotal(double typedRatio, double tempoRatio) noexcept;

    // Typing RESULT (the Deck, FL at the original tempo) solves for the speed: 1200 * log2(typed / SOURCE).
    [[nodiscard]] double speedForResultBpm(double typedResultBpm, double sourceBpm) noexcept;

    // ---- 8.5: fader ranges ----

    // The window's fader is linear in percent between low and high; the stored value stays in cents.
    enum class FaderRange : unsigned char
    {
        Pct6,
        Pct8,
        Pct10,
        Pct16,
        Wide,
        Custom,
    };

    inline constexpr FaderRange kDefaultFaderRange = FaderRange::Pct10;  // 6.14: faderRange defaults to 10

    struct FaderSpan
    {
        double lowPercent;       // the bottom of the fader, e.g. -10
        double highPercent;      // the top, e.g. +10
        double fineStepPercent;  // the Shift-drag step, as on Pioneer decks
    };

    // The bottom of WIDE: the Deck's -75 % (-2400 c), and the Host's floor, (rhoFloor - 1) * 100
    // (-50 % at the default floor x0.5, -75 % at x0.25).
    inline constexpr double kDeckWideLowPercent = -75.0;
    [[nodiscard]] double hostWideLowPercent(double rhoFloor) noexcept;

    // The span of a range button. wideLowPercent is used by WIDE only (its top is +100 %, +1200 c);
    // customPercent by custom only, as +/- customPercent clamped to 1 .. 100 %. A custom bottom below
    // -75 % lies below the -2400 c the parameter can hold; the window clamps what it sets (8.5).
    [[nodiscard]] FaderSpan faderSpan(FaderRange range, double wideLowPercent = kDeckWideLowPercent,
                                      double customPercent = 10.0) noexcept;

    // A step on the whole percents of the total (8.5 "Steps", the Deck's `1 %`): the cents of the next whole percent of
    // the ratio strictly above (direction > 0) or below (direction < 0). A total on a whole percent (within 1e-6 c, as
    // keys::kExactCents) moves a whole percent; a total off them lands on the next. +100 %, +300 % and -75 % come out
    // as exactly +1200, +2400 and -2400 c. NaN for cents that are not finite, for a direction of 0, and below -99 %
    // (no ratio is -100 %).
    [[nodiscard]] double nextWholePercentCents(double cents, int direction) noexcept;

    // ---- 8.4: display text ----

    // Signed views ("+7.143", "-119.44") carry a sign on every non-zero value and none on zero ("0.00").
    // Rounding is never hidden: a non-zero value that rounds to zero keeps its sign ("+0.00"). Ratios,
    // BPM and Hz carry no sign. A value that is not finite is shown as "-".
    [[nodiscard]] std::string formatRatio(double r);               // 6 decimals: "1.071429"
    [[nodiscard]] std::string formatPercent(double percent);       // 3 decimals: "+7.143"
    [[nodiscard]] std::string formatCents(double cents);           // 2 decimals: "+119.44"
    [[nodiscard]] std::string formatSemitones(double semitones);   // 3 decimals: "+1.194"
    [[nodiscard]] std::string formatBpm(double bpm);               // 3 decimals: "140.000"
    [[nodiscard]] std::string formatHz(double hz);                 // 2 decimals: "471.43"

    // Any value at any precision (0 .. 17 decimals) with the rules above, signed or not:
    // formatFixed(19.44, 1, true) is "+19.4", formatFixed(445.04, 1, false) is "445.0".
    [[nodiscard]] std::string formatFixed(double value, int decimals, bool withSign);

    // Whole semitones plus the remainder in cents, with the rounding of 9.1 (keys::nearestSemitone):
    // "+1 st +19.4 c", "-1 st +45.0 c", "0 st -40.3 c". The bare form ("+1 st", "0 st") is used only
    // when the remainder is below keys::kExactCents, so +1.194 st is never shown as "+1 st".
    [[nodiscard]] std::string formatSemitonesAndCents(double cents);

    // A latency in samples and in milliseconds at the current sample rate: "70 smp 1.46 ms". With no
    // valid sample rate, the samples only: "70 smp".
    [[nodiscard]] std::string formatLatency(int samples, double sampleRate);
}
