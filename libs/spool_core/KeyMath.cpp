#include "spool_core/KeyMath.h"

#include "spool_core/Units.h"

#include <array>
#include <cmath>
#include <format>
#include <limits>

namespace spool::keys
{
    namespace
    {
        constexpr std::array<std::string_view, 12> kPitchClassNames{"C", "Db", "D", "Eb", "E", "F",
                                                                    "F#", "G", "Ab", "A", "Bb", "B"};

        constexpr int mod12(int value) noexcept
        {
            const int m = value % 12;
            return m < 0 ? m + 12 : m;
        }

        // "+2", "-1", "0".
        std::string signedSemitones(int n)
        {
            return n == 0 ? std::string("0") : std::format("{:+d}", n);
        }

        constexpr char lowerAscii(char c) noexcept
        {
            return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
        }

        constexpr bool isSpace(char c) noexcept
        {
            return c == ' ' || c == '\t';
        }

        constexpr bool isDigit(char c) noexcept
        {
            return c >= '0' && c <= '9';
        }

        bool equalsIgnoringCase(std::string_view text, std::string_view lowerWord) noexcept
        {
            if (text.size() != lowerWord.size())
                return false;
            for (std::size_t k = 0; k < text.size(); ++k)
                if (lowerAscii(text[k]) != lowerWord[k])
                    return false;
            return true;
        }

        std::string_view trim(std::string_view text) noexcept
        {
            while (! text.empty() && isSpace(text.front()))
                text.remove_prefix(1);
            while (! text.empty() && isSpace(text.back()))
                text.remove_suffix(1);
            return text;
        }

        // The total of a setting and its nearest semitone and residual.
        struct Split
        {
            double total;
            int n;
            double residual;
        };

        Split split(const SpeedSetting& s) noexcept
        {
            const double total = totalCentsFor(totalRatio(s), s.tuningCents);
            const int n = nearestSemitone(total);
            return {total, n, total - 100.0 * n};
        }
    }

    // ---- keys and the Camelot wheel ----

    Key transpose(Key key, int semitones) noexcept
    {
        return {mod12(mod12(key.pitchClass) + mod12(semitones)), key.mode};
    }

    Camelot camelotOf(Key key) noexcept
    {
        // A minor (pitch class 9) is 8A and C major (0) is 8B; each fifth up (7 semitones) is one step on.
        const int pc = mod12(key.pitchClass);
        const bool minor = key.mode == Mode::Minor;
        const int number = minor ? mod12(8 + 7 * (pc - 9)) : mod12(8 + 7 * pc);
        return {number == 0 ? 12 : number, minor ? 'A' : 'B'};
    }

    std::optional<Key> keyFromCamelot(Camelot code) noexcept
    {
        if (code.number < 1 || code.number > 12)
            return std::nullopt;
        // 7 is its own inverse modulo 12, so the step count back to the pitch class is 7 * (number - 8).
        const char letter = lowerAscii(code.letter);
        if (letter == 'a')
            return Key{mod12(9 + 7 * (code.number - 8)), Mode::Minor};
        if (letter == 'b')
            return Key{mod12(7 * (code.number - 8)), Mode::Major};
        return std::nullopt;
    }

    Camelot shiftCamelot(Camelot code, int semitones) noexcept
    {
        const int number = mod12(code.number + 7 * mod12(semitones));
        return {number == 0 ? 12 : number, code.letter};
    }

    // ---- 9.1 ----

    double totalCentsFor(double ratio, double tuningCents) noexcept
    {
        return tuningCents + units::centsFromRatio(ratio);
    }

    int nearestSemitone(double cents) noexcept
    {
        if (! (std::abs(cents) <= 1e8))  // NaN, infinities, absurd totals
            return 0;
        double n = std::floor(cents / 100.0 + 0.5);
        // cents / 100 can round across a boundary; keep the residual in [-50, +50).
        const double residual = cents - 100.0 * n;
        if (residual < -50.0)
            n -= 1.0;
        else if (residual >= 50.0)
            n += 1.0;
        return static_cast<int>(n);
    }

    double residualOf(double cents) noexcept
    {
        return cents - 100.0 * nearestSemitone(cents);
    }

    bool KeyReading::exact() const noexcept
    {
        return std::abs(residualCents) < kExactCents;
    }

    int KeyReading::otherSemitones() const noexcept
    {
        return residualCents >= 0.0 ? semitones + 1 : semitones - 1;
    }

    double KeyReading::otherResidualCents() const noexcept
    {
        return totalCents - 100.0 * otherSemitones();
    }

    Key KeyReading::otherKey() const noexcept
    {
        return transpose(key, otherSemitones() - semitones);
    }

    KeyReading readKey(Key source, double ratio, double tuningCents) noexcept
    {
        KeyReading reading;
        reading.totalCents = totalCentsFor(ratio, tuningCents);
        reading.semitones = nearestSemitone(reading.totalCents);
        reading.residualCents = reading.totalCents - 100.0 * reading.semitones;
        reading.a4EquivalentHz = units::equivalentA4Hz(reading.residualCents);
        reading.key = transpose(source, reading.semitones);
        return reading;
    }

    bool showBothNeighbours(double residual, bool showingBoth) noexcept
    {
        const double distance = std::abs(residual);
        if (distance > kBothNeighboursAboveCents)
            return true;
        if (distance < kOneKeyBelowCents)
            return false;
        return showingBoth;
    }

    // ---- snaps and landings ----

    double landingRatio(int semitones, double tuningCents) noexcept
    {
        return units::ratioFromCents(100.0 * semitones - tuningCents);
    }

    double semitoneSnapRatio(double ratio) noexcept
    {
        return units::ratioFromCents(100.0 * nearestSemitone(units::centsFromRatio(ratio)));
    }

    double keySnapRatio(double ratio, double tuningCents) noexcept
    {
        return landingRatio(nearestSemitone(totalCentsFor(ratio, tuningCents)), tuningCents);
    }

    double nextLandingCents(double totalCents, double tuningCents, int direction) noexcept
    {
        const double x = totalCents + tuningCents;
        if (! std::isfinite(x) || direction == 0)
            return std::numeric_limits<double>::quiet_NaN();
        // In semitones of d0 + total, where the landings are the whole numbers; within kExactCents of one is on it.
        const double n = direction > 0 ? std::floor((x + kExactCents) / 100.0) + 1.0
                                       : std::ceil((x - kExactCents) / 100.0) - 1.0;
        return 100.0 * n - tuningCents;
    }

    double totalRatio(const SpeedSetting& s) noexcept
    {
        switch (s.setting)
        {
        case Setting::HostTempoLock:
        case Setting::DeckNewTempo:
            return units::totalRatio(s.hostBpm / s.declaredBpm, s.cents);
        case Setting::HostFixed:
        case Setting::DeckOriginalTempo:
            return units::totalRatio(1.0, s.cents);
        }
        return units::totalRatio(1.0, s.cents);
    }

    double landingValue(const SpeedSetting& s, int semitones) noexcept
    {
        const double landing = landingRatio(semitones, s.tuningCents);
        switch (s.setting)
        {
        case Setting::HostTempoLock:  // (Bh / Bs) * 2^(offset / 1200) = landing
            return s.hostBpm * units::ratioFromCents(s.cents) / landing;
        case Setting::HostFixed:  // 2^(offset / 1200) = landing
            return 100.0 * semitones - s.tuningCents;
        case Setting::DeckOriginalTempo:  // RESULT = SOURCE * landing
            return s.declaredBpm * landing;
        case Setting::DeckNewTempo:  // (Bh / Bo) * 2^(speed / 1200) = landing
            return s.declaredBpm * landing / units::ratioFromCents(s.cents);
        }
        return 0.0;
    }

    // ---- text ----

    std::string_view pitchClassName(int pitchClass) noexcept
    {
        return kPitchClassNames[static_cast<std::size_t>(mod12(pitchClass))];
    }

    std::string keyName(Key key)
    {
        return std::string(pitchClassName(key.pitchClass)) + (key.mode == Mode::Minor ? " min" : " maj");
    }

    std::string camelotText(Camelot code)
    {
        return std::format("{}{}", code.number, code.letter);
    }

    std::string keyText(Key key, Notation notation)
    {
        if (notation == Notation::CamelotFirst)
            return camelotText(camelotOf(key)) + " (" + keyName(key) + ")";
        return keyName(key) + " (" + camelotText(camelotOf(key)) + ")";
    }

    std::string readingText(const KeyReading& reading, bool bothNeighbours, Notation notation)
    {
        if (! std::isfinite(reading.totalCents))
            return "-";
        if (reading.exact())
            return keyText(reading.key, notation) + " exactly";

        const auto part = [notation](Key key, double residual)
        { return keyText(key, notation) + " " + units::formatFixed(residual, 1, true) + " c"; };

        if (! bothNeighbours)
            return part(reading.key, reading.residualCents);

        // Lower key first, so the order does not swap when the total crosses a half semitone.
        const std::string nearest = part(reading.key, reading.residualCents);
        const std::string other = part(reading.otherKey(), reading.otherResidualCents());
        if (reading.otherSemitones() < reading.semitones)
            return "between " + other + " and " + nearest;
        return "between " + nearest + " and " + other;
    }

    std::string a4Text(double a4Hz)
    {
        return "A4 = " + units::formatFixed(a4Hz, 1, false);
    }

    std::string landingAdvice(const SpeedSetting& s, std::optional<Key> source)
    {
        const Split now = split(s);
        if (! std::isfinite(now.total) || std::abs(now.residual) < kExactCents)
            return {};

        switch (s.setting)
        {
        case Setting::HostTempoLock:
            return std::format("exact {} st at SOURCE {}", signedSemitones(now.n), units::formatBpm(landingValue(s, now.n)));
        case Setting::HostFixed:
            return std::format("exact {} st at offset {} c", signedSemitones(now.n),
                               units::formatCents(landingValue(s, now.n)));
        case Setting::DeckOriginalTempo:
            return std::format("exact {} st at RESULT {}", signedSemitones(now.n), units::formatBpm(landingValue(s, now.n)));
        case Setting::DeckNewTempo:
        {
            const int other = now.residual >= 0.0 ? now.n + 1 : now.n - 1;
            const auto name = [&source](int n)
            { return source.has_value() ? keyName(transpose(*source, n)) : signedSemitones(n) + " st"; };
            return std::format("{} exactly with the project at {}; {} at {}", name(now.n),
                               units::formatBpm(landingValue(s, now.n)), name(other),
                               units::formatBpm(landingValue(s, other)));
        }
        }
        return {};
    }

    std::string keepTempoAdvice(const SpeedSetting& s)
    {
        if (s.setting != Setting::DeckNewTempo)
            return {};
        const Split now = split(s);
        if (! std::isfinite(now.total) || std::abs(now.residual) < kExactCents)
            return {};
        return std::format("keep {}: shift the vocal {} c (no longer pure varispeed), or retune the beat {} c "
                           "(the Hosts' offset)",
                           units::formatBpm(s.hostBpm), units::formatCents(-now.residual),
                           units::formatCents(now.residual));
    }

    std::optional<Key> parseKey(std::string_view text)
    {
        text = trim(text);
        if (text.empty())
            return std::nullopt;

        // A Camelot code: one or two digits, optional spaces, A or B.
        if (isDigit(text.front()))
        {
            int number = 0;
            std::size_t pos = 0;
            while (pos < text.size() && isDigit(text[pos]) && pos < 2)
                number = number * 10 + (text[pos++] - '0');
            while (pos < text.size() && isSpace(text[pos]))
                ++pos;
            if (pos + 1 != text.size())
                return std::nullopt;
            return keyFromCamelot(Camelot{number, text[pos]});
        }

        // A note name: a letter, an optional sharp or flat, optional spaces, an optional mode.
        static constexpr int kLetterPitch[7] = {9, 11, 0, 2, 4, 5, 7};  // a .. g
        const char letter = lowerAscii(text.front());
        if (letter < 'a' || letter > 'g')
            return std::nullopt;
        int pitchClass = kLetterPitch[letter - 'a'];
        std::string_view rest = text.substr(1);

        constexpr std::string_view kSharpSign = "\xE2\x99\xAF";  // U+266F
        constexpr std::string_view kFlatSign = "\xE2\x99\xAD";   // U+266D
        if (rest.starts_with('#'))
        {
            ++pitchClass;
            rest.remove_prefix(1);
        }
        else if (rest.starts_with(kSharpSign))
        {
            ++pitchClass;
            rest.remove_prefix(kSharpSign.size());
        }
        else if (rest.starts_with('b'))
        {
            --pitchClass;
            rest.remove_prefix(1);
        }
        else if (rest.starts_with(kFlatSign))
        {
            --pitchClass;
            rest.remove_prefix(kFlatSign.size());
        }

        rest = trim(rest);
        Mode mode = Mode::Major;
        if (rest.empty() || equalsIgnoringCase(rest, "maj") || equalsIgnoringCase(rest, "major"))
            mode = Mode::Major;
        else if (equalsIgnoringCase(rest, "m") || equalsIgnoringCase(rest, "min") || equalsIgnoringCase(rest, "minor"))
            mode = Mode::Minor;
        else
            return std::nullopt;

        return Key{mod12(pitchClass), mode};
    }
}
