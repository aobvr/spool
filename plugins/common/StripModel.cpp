#include "common/StripModel.h"

#include "spool_core/CharConv.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <format>
#include <limits>
#include <system_error>

namespace spool::common::strip
{
    namespace
    {
        constexpr bool isSpace(char c) noexcept
        {
            return c == ' ' || c == '\t' || c == '\n' || c == '\r';
        }

        constexpr char lowerAscii(char c) noexcept
        {
            return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
        }

        std::string_view trim(std::string_view t) noexcept
        {
            while (!t.empty() && isSpace(t.front()))
                t.remove_prefix(1);
            while (!t.empty() && isSpace(t.back()))
                t.remove_suffix(1);
            return t;
        }

        std::string lower(std::string_view t)
        {
            std::string out(t);
            for (char& c : out)
                c = lowerAscii(c);
            return out;
        }

        // A plain decimal number and nothing else: an optional sign, digits with an optional fraction and exponent.
        std::optional<double> plainNumber(std::string_view t)
        {
            t = trim(t);
            bool negative = false;
            if (!t.empty() && (t.front() == '+' || t.front() == '-'))
            {
                negative = t.front() == '-';
                t.remove_prefix(1);
            }
            else if (t.starts_with("\xE2\x88\x92"))  // U+2212, the minus sign
            {
                negative = true;
                t.remove_prefix(3);
            }
            if (t.empty() || !((t.front() >= '0' && t.front() <= '9') || t.front() == '.'))
                return std::nullopt;
            double value = 0.0;
            const auto [end, error] = spool::fromChars(t.data(), t.data() + t.size(), value, std::chars_format::general);
            if (error != std::errc{} || end != t.data() + t.size() || !std::isfinite(value))
                return std::nullopt;
            return negative ? -value : value;
        }

        // Removes one of the units (lower case, longest first) from the end of the lower-cased text.
        bool dropUnit(std::string& t, std::initializer_list<std::string_view> units)
        {
            for (const auto unit : units)
            {
                if (t.size() >= unit.size() && std::string_view(t).substr(t.size() - unit.size()) == unit)
                {
                    t.erase(t.size() - unit.size());
                    while (!t.empty() && isSpace(t.back()))
                        t.pop_back();
                    return true;
                }
            }
            return false;
        }

        // optional::transform, which is C++23.
        template <typename F>
        std::optional<double> mapped(const std::optional<double>& value, F&& f)
        {
            if (!value)
                return std::nullopt;
            return f(*value);
        }

        double roundTo(double value, int decimals) noexcept
        {
            if (decimals < 0)
                return value;
            const double scale = std::pow(10.0, decimals);
            const double rounded = std::round(value * scale) / scale;
            return rounded == 0.0 ? 0.0 : rounded;  // no -0
        }

        // "+1 st +19.4 c", "1.194 st", "-1": semitones.
        std::optional<double> semitonesFrom(std::string text)
        {
            for (const std::string_view word : {"semitones", "semitone", "semis", "semi", "st"})
            {
                const auto at = text.find(word);
                if (at == std::string::npos)
                    continue;
                const auto whole = plainNumber(std::string_view(text).substr(0, at));
                if (!whole)
                    return std::nullopt;
                std::string rest(trim(std::string_view(text).substr(at + word.size())));
                if (rest.empty())
                    return *whole;
                dropUnit(rest, {"cents", "cent", "ct", "c"});
                const auto cents = plainNumber(rest);
                if (!cents)
                    return std::nullopt;
                return *whole + *cents / 100.0;
            }
            return plainNumber(text);
        }

        std::optional<double> ratioFrom(std::string text)
        {
            if (!text.empty() && (text.front() == 'x' || text.front() == '*'))
                text.erase(0, 1);
            else if (text.starts_with("\xC3\x97"))  // U+00D7, the multiplication sign
                text.erase(0, 2);
            else
                dropUnit(text, {"x", "\xC3\x97"});
            for (const char separator : {'/', ':'})
            {
                if (const auto at = text.find(separator); at != std::string::npos)
                {
                    const auto top = plainNumber(std::string_view(text).substr(0, at));
                    const auto bottom = plainNumber(std::string_view(text).substr(at + 1));
                    if (!top || !bottom || !(*bottom > 0.0) || !(*top > 0.0))
                        return std::nullopt;
                    return *top / *bottom;
                }
            }
            return plainNumber(text);
        }
    }

    // ---- 8.4: typed numbers ----

    int acceptedDecimals(Field field) noexcept
    {
        switch (field)
        {
        case Field::Percent: return 4;
        case Field::Semitones: return 3;
        case Field::Cents: return 2;
        case Field::Hz: return 2;
        case Field::Ratio:
        case Field::Bpm:
        case Field::Ms: return -1;
        }
        return -1;
    }

    std::optional<double> parseNumber(Field field, std::string_view text)
    {
        std::string t = lower(trim(text));
        if (t.empty())
            return std::nullopt;

        std::optional<double> value;
        switch (field)
        {
        case Field::Percent:
            dropUnit(t, {"percent", "pct", "%"});
            value = plainNumber(t);
            break;
        case Field::Semitones:
            value = semitonesFrom(t);
            break;
        case Field::Cents:
            dropUnit(t, {"cents", "cent", "ct", "c"});
            value = plainNumber(t);
            break;
        case Field::Ratio:
            value = ratioFrom(t);
            break;
        case Field::Hz:
            if (dropUnit(t, {"khz", "k"}))
                value = mapped(plainNumber(t), [](double v) { return v * 1000.0; });
            else
            {
                dropUnit(t, {"hz"});
                value = plainNumber(t);
            }
            break;
        case Field::Bpm:
            dropUnit(t, {"bpm"});
            value = plainNumber(t);
            break;
        case Field::Ms:
            dropUnit(t, {"ms"});
            value = plainNumber(t);
            break;
        }
        if (!value || !std::isfinite(*value))
            return std::nullopt;
        return roundTo(*value, acceptedDecimals(field));
    }

    std::optional<double> parseTuningCents(std::string_view text)
    {
        std::string t = lower(trim(text));
        if (t.empty())
            return std::nullopt;

        bool hz = false;
        if (t.starts_with("a4"))
        {
            t.erase(0, 2);
            while (!t.empty() && (isSpace(t.front()) || t.front() == '='))
                t.erase(0, 1);
            hz = true;
        }
        if (dropUnit(t, {"hz"}))
            hz = true;
        else if (!hz)
            dropUnit(t, {"cents", "cent", "ct", "c"});

        auto value = plainNumber(t);
        if (!value)
            return std::nullopt;
        if (!hz && std::abs(*value) > 100.0)  // cannot be cents: an A4 typed without its unit
            hz = true;
        double cents = *value;
        if (hz)
        {
            if (!(*value > 0.0))
                return std::nullopt;
            cents = units::tuningCentsFromA4Hz(*value);
        }
        return std::clamp(cents, -50.0, 50.0);
    }

    // ---- 8.1 ----

    double tempoRatio(const Strip& strip) noexcept
    {
        switch (strip.setting)
        {
        case keys::Setting::HostTempoLock:
        case keys::Setting::DeckNewTempo:
            if (strip.declaredBpm.has_value() && *strip.declaredBpm > 0.0 && strip.hostBpm > 0.0)
                return strip.hostBpm / *strip.declaredBpm;
            return 1.0;
        case keys::Setting::HostFixed:
        case keys::Setting::DeckOriginalTempo:
            return 1.0;
        }
        return 1.0;
    }

    double totalRatio(const Strip& strip) noexcept
    {
        return units::totalRatio(tempoRatio(strip), strip.cents);
    }

    double totalCents(const Strip& strip) noexcept
    {
        return units::centsFromRatio(tempoRatio(strip)) + strip.cents;
    }

    double declaredOrHostBpm(const Strip& strip) noexcept
    {
        return strip.declaredBpm.value_or(strip.hostBpm);
    }

    bool landingKnown(const Strip& strip) noexcept
    {
        switch (strip.setting)
        {
        case keys::Setting::HostTempoLock:
        case keys::Setting::DeckNewTempo:
            return strip.declaredBpm.has_value() && *strip.declaredBpm > 0.0 && strip.hostBpm > 0.0;
        case keys::Setting::HostFixed:
            return true;
        case keys::Setting::DeckOriginalTempo:
            return declaredOrHostBpm(strip) > 0.0;
        }
        return false;
    }

    keys::SpeedSetting speedSetting(const Strip& strip) noexcept
    {
        keys::SpeedSetting s;
        s.setting = strip.setting;
        s.cents = strip.cents;
        s.hostBpm = strip.hostBpm;
        s.declaredBpm = declaredOrHostBpm(strip);
        s.tuningCents = strip.tuningCents;
        return s;
    }

    double centsForTotal(const Strip& strip, double typedRatio, double minCents, double maxCents) noexcept
    {
        const double cents = units::offsetForTotal(typedRatio, tempoRatio(strip));
        if (std::isnan(cents))
            return 0.0;
        return std::clamp(cents, minCents, maxCents);
    }

    Totals totals(double ratio)
    {
        const double cents = units::centsFromRatio(ratio);
        return {units::formatPercent(units::percentFromRatio(ratio)), units::formatSemitones(units::semitonesFromRatio(ratio)),
                units::formatCents(cents), units::formatRatio(ratio), units::formatSemitonesAndCents(cents)};
    }

    std::optional<double> ratioFromHzPair(double fromHz, double toHz) noexcept
    {
        if (!(fromHz > 0.0) || !(toHz > 0.0) || !std::isfinite(fromHz) || !std::isfinite(toHz))
            return std::nullopt;
        return units::ratioFromHzPair(fromHz, toHz);
    }

    // ---- 8.5: the fader ----

    units::FaderRange rangeFromName(std::string_view name) noexcept
    {
        const std::string n = lower(trim(name));
        if (n == "6") return units::FaderRange::Pct6;
        if (n == "8") return units::FaderRange::Pct8;
        if (n == "10") return units::FaderRange::Pct10;
        if (n == "16") return units::FaderRange::Pct16;
        if (n == "wide") return units::FaderRange::Wide;
        if (n == "custom") return units::FaderRange::Custom;
        return units::kDefaultFaderRange;
    }

    std::string_view rangeName(units::FaderRange range) noexcept
    {
        switch (range)
        {
        case units::FaderRange::Pct6: return "6";
        case units::FaderRange::Pct8: return "8";
        case units::FaderRange::Pct10: return "10";
        case units::FaderRange::Pct16: return "16";
        case units::FaderRange::Wide: return "WIDE";
        case units::FaderRange::Custom: return "custom";
        }
        return "10";
    }

    double percentForCents(double cents) noexcept
    {
        return units::percentFromRatio(units::ratioFromCents(cents));
    }

    double centsForPercent(double percent, double minCents, double maxCents) noexcept
    {
        if (!(percent > -100.0))  // also NaN
            return minCents;
        return std::clamp(units::centsFromRatio(units::ratioFromPercent(percent)), minCents, maxCents);
    }

    double onGrid(double percent, double step) noexcept
    {
        if (!(step > 0.0) || !std::isfinite(percent))
            return percent;
        const double steps = std::round(percent / step);
        // Through the step's decimals, so 140 * 0.05 reads 7 and not 7.000000000000001.
        return roundTo(steps * step, 9);
    }

    double faderPosition(double percent, const units::FaderSpan& span) noexcept
    {
        const double inside = std::clamp(std::isnan(percent) ? 0.0 : percent, span.lowPercent, span.highPercent);
        return std::clamp(onGrid(inside, span.fineStepPercent), span.lowPercent, span.highPercent);
    }

    std::string spanEndText(double percent)
    {
        // Whole percents bare ("+10"), others with the decimals they need ("-12.5").
        std::string text = units::formatFixed(percent, 2, true);
        if (const auto dot = text.find('.'); dot != std::string::npos)
        {
            while (text.back() == '0')
                text.pop_back();
            if (text.back() == '.')
                text.pop_back();
        }
        return text;
    }

    // ---- 8.5: snap ----

    double snappedCents(Snap snap, const Strip& strip, double enteredCents) noexcept
    {
        if (snap == Snap::Off || !std::isfinite(enteredCents))
            return enteredCents;
        // In cents, so a tempo ratio of 1 (log 0) gives exact multiples of 100.
        const double tempoCents = units::centsFromRatio(tempoRatio(strip));
        const double total = tempoCents + enteredCents;
        double target = 0.0;
        if (snap == Snap::Semitone)
            target = 100.0 * keys::nearestSemitone(total);
        else
            target = 100.0 * keys::nearestSemitone(total + strip.tuningCents) - strip.tuningCents;
        return target - tempoCents;
    }

    // ---- 8.5: steps ----

    std::optional<double> steppedCents(Snap snap, const Strip& strip, int direction, double minCents, double maxCents) noexcept
    {
        if (direction == 0 || !std::isfinite(strip.cents))
            return std::nullopt;
        // In cents of the total, as the snap: a tempo ratio of 1 (log 0) gives the grid's points exactly.
        const double tempoCents = units::centsFromRatio(tempoRatio(strip));
        const double total = tempoCents + strip.cents;
        double target = 0.0;
        switch (snap)
        {
        case Snap::Off: target = units::nextWholePercentCents(total, direction); break;
        case Snap::Semitone: target = keys::nextLandingCents(total, 0.0, direction); break;
        case Snap::Key: target = keys::nextLandingCents(total, strip.tuningCents, direction); break;
        }
        const double cents = target - tempoCents;
        if (!std::isfinite(cents))
            return std::nullopt;
        // Past a limit the way it goes: not taken. Within kExactCents of a limit: the limit itself.
        if ((direction > 0 && cents > maxCents + keys::kExactCents) || (direction < 0 && cents < minCents - keys::kExactCents))
            return std::nullopt;
        if (std::abs(cents - maxCents) < keys::kExactCents)
            return maxCents;
        if (std::abs(cents - minCents) < keys::kExactCents)
            return minCents;
        return cents;
    }

    // ---- speed lists ----

    std::optional<std::vector<double>> parseSpeedList(std::string_view text, double sourceBpm)
    {
        // Split into words; a word that is only a unit belongs to the number before it.
        std::vector<std::string> words;
        std::string word;
        const auto flush = [&] {
            if (!word.empty())
                words.push_back(std::move(word));
            word.clear();
        };
        for (const char c : text)
        {
            if (isSpace(c) || c == ',' || c == ';')
                flush();
            else
                word += lowerAscii(c);
        }
        flush();

        const auto isUnitOnly = [](const std::string& w) {
            return w == "%" || w == "st" || w == "c" || w == "ct" || w == "cents" || w == "cent" || w == "x" || w == "bpm"
                   || w == "semitones" || w == "semitone";
        };
        std::vector<std::string> items;
        for (auto& w : words)
        {
            if (w == "and")
                continue;
            if (isUnitOnly(w) && !items.empty())
                items.back() += w;
            else
                items.push_back(w);
        }

        std::vector<double> cents;
        for (const auto& item : items)
        {
            std::optional<double> c;
            if (item.ends_with("%"))
                c = mapped(parseNumber(Field::Percent, item), [](double p) {
                    return p > -100.0 ? units::centsFromRatio(units::ratioFromPercent(p)) : std::numeric_limits<double>::quiet_NaN();
                });
            else if (item.ends_with("st") || item.find("semi") != std::string::npos)
                c = mapped(parseNumber(Field::Semitones, item), [](double s) { return 100.0 * s; });
            else if (item.ends_with("c") || item.ends_with("ct") || item.ends_with("cents") || item.ends_with("cent"))
                c = parseNumber(Field::Cents, item);
            else if (item.starts_with("x") || item.ends_with("x") || item.find('/') != std::string::npos)
                c = mapped(parseNumber(Field::Ratio, item), [](double r) {
                    return r > 0.0 ? units::centsFromRatio(r) : std::numeric_limits<double>::quiet_NaN();
                });
            else if (sourceBpm > 0.0 && std::isfinite(sourceBpm))
                c = mapped(parseNumber(Field::Bpm, item), [sourceBpm](double bpm) {
                    return bpm > 0.0 ? units::speedForResultBpm(bpm, sourceBpm) : std::numeric_limits<double>::quiet_NaN();
                });
            if (!c || !std::isfinite(*c))
                return std::nullopt;
            cents.push_back(*c);
        }
        return cents;
    }

    std::string speedListText(const std::vector<double>& cents, double sourceBpm)
    {
        std::string out;
        for (const double c : cents)
        {
            if (!out.empty())
                out += ", ";
            if (sourceBpm > 0.0 && std::isfinite(sourceBpm))
                out += units::formatBpm(sourceBpm * units::ratioFromCents(c));
            else
                out += units::formatCents(c) + " c";
        }
        return out;
    }
}
