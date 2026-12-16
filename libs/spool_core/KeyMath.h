#pragma once

#include <optional>
#include <string>
#include <string_view>

// Key maths (DESIGN 9.1, 8.5's snaps). The sounding key is arithmetic: the source key, typed or
// detected once at its own speed, moved by the ratio (9.1):
//
//   total  = d0 + 1200 * log2(r)          d0 = the source's tuning offset in cents (0 if unknown)
//   n      = floor(total / 100 + 0.5)     the semitone transposition
//   resid  = total - 100 * n              in [-50, +50)
//   key    = the source key moved by n semitones, same mode
//   A4_eq  = 440 * 2^(resid / 1200)
//   Camelot: number + 7 * n (mod 12, 0 written as 12); letter unchanged
//
// The arithmetic is allocation-free and noexcept. The text functions allocate: UI thread only (9.7).

namespace spool::keys
{
    enum class Mode : unsigned char
    {
        Minor,
        Major,
    };

    struct Key
    {
        int pitchClass = 9;  // 0 = C, 1 = Db, ... 9 = A, 10 = Bb, 11 = B
        Mode mode = Mode::Minor;

        friend constexpr bool operator==(const Key&, const Key&) = default;
    };

    // A Camelot code: number 1 .. 12, letter 'A' (minor) or 'B' (major).
    struct Camelot
    {
        int number = 8;
        char letter = 'A';

        friend constexpr bool operator==(const Camelot&, const Camelot&) = default;
    };

    // The key moved by n semitones, same mode.
    [[nodiscard]] Key transpose(Key key, int semitones) noexcept;

    // The Camelot wheel of 9.1: A minor is 8A, C major is 8B, and a fifth up is one step clockwise.
    [[nodiscard]] Camelot camelotOf(Key key) noexcept;

    // The key of a code; nothing for a number outside 1 .. 12 or a letter other than A, B, a, b.
    [[nodiscard]] std::optional<Key> keyFromCamelot(Camelot code) noexcept;

    // number + 7 * n (mod 12, with 0 written as 12); the letter unchanged. Equals
    // camelotOf(transpose(key, n)) for the key of the code.
    [[nodiscard]] Camelot shiftCamelot(Camelot code, int semitones) noexcept;

    // ---- 9.1: transposition and residual ----

    // A remainder below this many cents counts as exact: "Bb min (3A) exactly", "+1 st". It absorbs the
    // round-trip noise of typed and snapped values (1200 * log2(2^(1/12)) is 100.00000000000001) and is
    // far below anything shown or heard.
    inline constexpr double kExactCents = 1e-6;

    // d0 + 1200 * log2(r).
    [[nodiscard]] double totalCentsFor(double ratio, double tuningCents = 0.0) noexcept;

    // n = floor(total / 100 + 0.5), the nearest semitone with ties going up, so -150 c gives -1 and a
    // residual of -50 (std::round would give -2 and +50 [rev-dsp F21]). Corrected for the rounding of
    // total / 100, so the residual is always in [-50, +50). A total that is not finite, or beyond
    // +/-1e8 c, gives 0.
    [[nodiscard]] int nearestSemitone(double cents) noexcept;

    // total - 100 * nearestSemitone(total): in [-50, +50) for every finite total within +/-1e8 c.
    [[nodiscard]] double residualOf(double cents) noexcept;

    struct KeyReading
    {
        double totalCents = 0.0;      // d0 + 1200 * log2(r)
        int semitones = 0;            // n
        double residualCents = 0.0;   // total - 100 n, in [-50, +50)
        double a4EquivalentHz = 440.0;
        Key key;                      // the source key moved by n semitones

        // The remainder is below kExactCents.
        [[nodiscard]] bool exact() const noexcept;

        // The neighbour on the other side of the total: n + 1 when the residual is >= 0, else n - 1.
        [[nodiscard]] int otherSemitones() const noexcept;
        [[nodiscard]] double otherResidualCents() const noexcept;  // total - 100 * otherSemitones()
        [[nodiscard]] Key otherKey() const noexcept;
    };

    // The reading of 9.1 for a source key, a total ratio and the source's tuning offset d0 in cents.
    [[nodiscard]] KeyReading readKey(Key source, double ratio, double tuningCents = 0.0) noexcept;

    // ---- 9.1: both neighbours, with hysteresis [rev-pu PU28] ----

    inline constexpr double kBothNeighboursAboveCents = 37.0;
    inline constexpr double kOneKeyBelowCents = 33.0;

    // Whether to show both neighbours now: from beyond 37 c of remainder, back to one key below 33 c,
    // and whatever was shown before in between, so the readout does not flicker while the fader rides.
    [[nodiscard]] bool showBothNeighbours(double residual, bool showingBoth) noexcept;

    // ---- 8.5 snaps and 9.1 landings ----

    // The ratio that lands exactly on the key n semitones from the source: 2^((100 n - d0) / 1200).
    [[nodiscard]] double landingRatio(int semitones, double tuningCents = 0.0) noexcept;

    // SEMITONE snap: the ratio whose total is the nearest whole number of semitones (d0 is ignored).
    [[nodiscard]] double semitoneSnapRatio(double ratio) noexcept;

    // KEY snap: the nearest ratio that lands exactly on a key, given the source's tuning offset:
    // landingRatio(n, d0) with n the nearest semitone of d0 + 1200 * log2(r).
    [[nodiscard]] double keySnapRatio(double ratio, double tuningCents = 0.0) noexcept;

    // A step on KEY's grid (8.5 "Steps"): the next exact landing, 100 n - d0 cents, strictly above the total (direction
    // > 0) or below it (direction < 0). A total on a landing (within kExactCents) moves a whole step; a total off the
    // grid lands on it with the first step, however near. With d0 = 0 the landings are the whole semitones (SEMITONE's
    // grid). NaN for a total that is not finite and for a direction of 0.
    [[nodiscard]] double nextLandingCents(double totalCents, double tuningCents, int direction) noexcept;

    // The setting a landing is phrased for, and how it makes its total ratio (8.1, 6.2).
    enum class Setting : unsigned char
    {
        HostTempoLock,      // r = (Bh / Bs) * 2^(offset / 1200); a landing moves SOURCE (Bs), offset kept
        HostFixed,          // r = 2^(offset / 1200); a landing moves the offset
        DeckOriginalTempo,  // r = 2^(speed / 1200); a landing moves RESULT (= SOURCE * r)
        DeckNewTempo,       // r = (Bh / Bo) * 2^(speed / 1200); a landing moves the project tempo, speed kept
    };

    struct SpeedSetting
    {
        Setting setting = Setting::DeckOriginalTempo;
        double cents = 0.0;          // the stored offset (Host) or speed (Deck)
        double hostBpm = 120.0;      // Bh: the host's tempo, or the manual value
        double declaredBpm = 120.0;  // Bs (Host, TEMPO), SOURCE (Deck, original tempo), Bo (Deck, new tempo)
        double tuningCents = 0.0;    // d0, the source's tuning offset
    };

    [[nodiscard]] double totalRatio(const SpeedSetting& s) noexcept;

    // What the setting needs for its total to land exactly on the key n semitones away: SOURCE in BPM
    // (HostTempoLock), the offset in cents (HostFixed), RESULT in BPM (DeckOriginalTempo) or the
    // project tempo in BPM (DeckNewTempo).
    [[nodiscard]] double landingValue(const SpeedSetting& s, int semitones) noexcept;

    // ---- text ----

    enum class Notation : unsigned char
    {
        NoteNames,     // "Bb min (3A)"
        CamelotFirst,  // "3A (Bb min)", as in rekordbox
    };

    // "C", "Db", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B": the spellings of 9.1's wheel.
    [[nodiscard]] std::string_view pitchClassName(int pitchClass) noexcept;

    [[nodiscard]] std::string keyName(Key key);           // "Bb min", "C maj"
    [[nodiscard]] std::string camelotText(Camelot code);  // "3A"
    [[nodiscard]] std::string keyText(Key key, Notation notation = Notation::NoteNames);  // "Bb min (3A)"

    // Key plus cents (9.1, 8.3): "Bb min (3A) +19.4 c", or "Bb min (3A) exactly". With both neighbours,
    // lower key first: "between F# min (11A) +45.0 c and G min (6A) -55.0 c". "-" for a reading whose
    // total is not finite (a ratio of 0 or NaN).
    [[nodiscard]] std::string readingText(const KeyReading& reading, bool bothNeighbours,
                                          Notation notation = Notation::NoteNames);

    // The equivalent A4 beside the reading: "A4 = 445.0".
    [[nodiscard]] std::string a4Text(double a4Hz);

    // The nearest exact landing and what it needs, phrased for the setting [rev-pu PU21]:
    //   HostTempoLock       "exact +2 st at SOURCE 124.726"
    //   HostFixed           "exact +2 st at offset +200.00 c"
    //   DeckOriginalTempo   "exact -1 st at RESULT 120.816"
    //   DeckNewTempo        "F# min exactly with the project at 120.816; G min at 128.000" (the nearest
    //                       key, then its other neighbour; "-1 st" and "0 st" without a source key)
    // Empty when the reading is already exact, and when the setting gives no finite ratio (a BPM of 0).
    [[nodiscard]] std::string landingAdvice(const SpeedSetting& s, std::optional<Key> source);

    // The honest options when the project tempo is to be kept (DeckNewTempo only):
    // "keep 124.000: shift the vocal -45.04 c (no longer pure varispeed), or retune the beat +45.04 c
    // (the Hosts' offset)". Empty for the other settings, when the reading is exact, and when the setting
    // gives no finite ratio.
    [[nodiscard]] std::string keepTempoAdvice(const SpeedSetting& s);

    // A typed key (9.2): a note name with an optional accidental and mode ("A min", "Am", "a minor",
    // "Bb", "F#m", "C# major", "Ebmin"), or a Camelot code ("8A", "12b", "3 A"). Sharps and flats map to
    // the wheel's spellings ("A#m" is Bb min). Case is ignored; no mode means major. Nothing when the
    // text is not a key.
    [[nodiscard]] std::optional<Key> parseKey(std::string_view text);
}
