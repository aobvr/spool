#include "spool_core/PrintNames.h"

#include "spool_core/Units.h"

#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <format>

namespace spool::print
{
    namespace
    {
        // The length of the UTF-8 sequence that starts at s[i], or 0 if it is not a valid one (overlong forms,
        // surrogates and values above U+10FFFF included).
        std::size_t utf8Length(std::string_view s, std::size_t i) noexcept
        {
            const auto b0 = static_cast<unsigned char>(s[i]);
            if (b0 < 0x80)
                return 1;
            std::size_t n = 0;
            std::uint32_t cp = 0;
            std::uint32_t min = 0;
            if ((b0 & 0xE0) == 0xC0)
            {
                n = 2;
                cp = b0 & 0x1Fu;
                min = 0x80;
            }
            else if ((b0 & 0xF0) == 0xE0)
            {
                n = 3;
                cp = b0 & 0x0Fu;
                min = 0x800;
            }
            else if ((b0 & 0xF8) == 0xF0)
            {
                n = 4;
                cp = b0 & 0x07u;
                min = 0x10000;
            }
            else
                return 0;
            if (i + n > s.size())
                return 0;
            for (std::size_t k = 1; k < n; ++k)
            {
                const auto b = static_cast<unsigned char>(s[i + k]);
                if ((b & 0xC0) != 0x80)
                    return 0;
                cp = (cp << 6) | (b & 0x3Fu);
            }
            if (cp < min || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF))
                return 0;
            return n;
        }

        bool forbidden(unsigned char c) noexcept
        {
            switch (c)
            {
            case '<': case '>': case ':': case '"': case '/': case '\\': case '|': case '?': case '*':
                return true;
            default:
                return c < 0x20 || c == 0x7F;
            }
        }

        void trimEnd(std::string& s)
        {
            while (!s.empty() && (s.back() == ' ' || s.back() == '.'))
                s.pop_back();
        }

        bool equalsIgnoringCase(std::string_view a, std::string_view b) noexcept
        {
            if (a.size() != b.size())
                return false;
            for (std::size_t i = 0; i < a.size(); ++i)
                if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i])))
                    return false;
            return true;
        }

        // CON, PRN, AUX, NUL, COM0 .. COM9, LPT0 .. LPT9: Windows reads these as devices, with any extension.
        bool reservedDeviceName(std::string_view base) noexcept
        {
            for (const std::string_view name : {"CON", "PRN", "AUX", "NUL"})
                if (equalsIgnoringCase(base, name))
                    return true;
            if (base.size() == 4 && std::isdigit(static_cast<unsigned char>(base[3])))
                return equalsIgnoringCase(base.substr(0, 3), "COM") || equalsIgnoringCase(base.substr(0, 3), "LPT");
            return false;
        }
    }

    std::string safeName(std::string_view utf8)
    {
        // Characters first: forbidden ones and invalid UTF-8 become "_".
        std::string s;
        s.reserve(utf8.size());
        for (std::size_t i = 0; i < utf8.size();)
        {
            const std::size_t n = utf8Length(utf8, i);
            if (n == 0)
            {
                s += '_';
                ++i;
                continue;
            }
            if (n == 1 && forbidden(static_cast<unsigned char>(utf8[i])))
                s += '_';
            else
                s.append(utf8.substr(i, n));
            i += n;
        }

        // Spaces at the start; spaces and dots at the end, which Windows drops from names.
        const auto first = s.find_first_not_of(' ');
        s.erase(0, first == std::string::npos ? s.size() : first);
        trimEnd(s);

        // At most kMaxProjectBytes, cut at a character boundary.
        if (s.size() > kMaxProjectBytes)
        {
            std::size_t cut = 0;
            for (std::size_t i = 0; i < s.size();)
            {
                const std::size_t n = utf8Length(s, i);
                if (i + n > kMaxProjectBytes)
                    break;
                i += n;
                cut = i;
            }
            s.resize(cut);
            trimEnd(s);
        }

        if (s.empty())
            return "untitled";

        const auto dot = s.find('.');
        const std::string_view base = std::string_view(s).substr(0, dot);
        if (reservedDeviceName(base))
            s.insert(base.size(), "_");
        return s;
    }

    std::string bpmTag(double bpm)
    {
        std::string text = units::formatFixed(bpm, 3, false);
        if (text.find('.') != std::string::npos)
        {
            while (!text.empty() && text.back() == '0')
                text.pop_back();
            if (!text.empty() && text.back() == '.')
                text.pop_back();
        }
        return text;
    }

    std::string centsTag(double cents)
    {
        const int decimals = std::abs(cents) < 9.5 ? 1 : 0;
        return units::formatFixed(cents, decimals, true) + "c";
    }

    std::string keyTag(keys::Key key)
    {
        std::string text(keys::pitchClassName(key.pitchClass));
        if (key.mode == keys::Mode::Minor)
            text += 'm';
        return text + " " + keys::camelotText(keys::camelotOf(key));
    }

    std::string trimTag(int trimTenthsDb)
    {
        return std::format("24b -{}.{}dB", trimTenthsDb / 10, trimTenthsDb % 10);
    }

    std::string timeTag(const LocalTime& time)
    {
        return std::format("{:04}-{:02}-{:02} {:02}{:02}", time.year, time.month, time.day, time.hour, time.minute);
    }

    std::string fileStem(const NameFields& fields)
    {
        const double ratio = units::ratioFromCents(fields.speedCents);

        std::string bracket;
        if (std::isfinite(fields.sourceBpm) && fields.sourceBpm > 0.0)
            bracket += bpmTag(fields.sourceBpm) + "-" + bpmTag(units::bpmOut(fields.sourceBpm, ratio)) + "bpm ";
        bracket += centsTag(fields.speedCents);
        if (fields.sourceKey)
        {
            const keys::KeyReading reading = keys::readKey(*fields.sourceKey, ratio, fields.tuningCents);
            bracket += " " + keyTag(reading.key);
        }

        std::string stem = safeName(fields.project) + " " + timeTag(fields.time) + " [" + bracket + "]";
        if (fields.trimTenthsDb > 0)
            stem += " [" + trimTag(fields.trimTenthsDb) + "]";
        return stem;
    }
}
