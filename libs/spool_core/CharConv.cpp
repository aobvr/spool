#include "spool_core/CharConv.h"

#if defined(_WIN32) || defined(__cpp_lib_to_chars)

namespace spool
{
    std::from_chars_result fromChars(const char* first, const char* last, double& value, std::chars_format format) noexcept
    {
        return std::from_chars(first, last, value, format);
    }
}

#else

#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string>
#include <system_error>

#include <locale.h>
#if defined(__APPLE__)
#include <xlocale.h>
#endif

namespace spool
{
    namespace
    {
        bool isDigit(char c) noexcept
        {
            return c >= '0' && c <= '9';
        }

        char lower(char c) noexcept
        {
            return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
        }

        bool startsWithWord(const char* p, const char* last, const char* word) noexcept
        {
            const std::size_t n = std::strlen(word);
            if (static_cast<std::size_t>(last - p) < n)
                return false;
            for (std::size_t i = 0; i < n; ++i)
                if (lower(p[i]) != word[i])
                    return false;
            return true;
        }

        // The C locale for strtod_l, made once (thread-safe static) and kept for the life of the process.
        locale_t cLocale() noexcept
        {
            static const locale_t locale = newlocale(LC_ALL_MASK, "C", static_cast<locale_t>(nullptr));
            return locale;
        }
    }

    std::from_chars_result fromChars(const char* first, const char* last, double& value, std::chars_format format) noexcept
    {
        const char* p = first;
        const bool negative = p != last && *p == '-';
        if (negative)
            ++p;

        // inf, infinity, nan and nan(n-char-sequence), as std::from_chars reads them.
        if (startsWithWord(p, last, "inf"))
        {
            p += startsWithWord(p, last, "infinity") ? 8 : 3;
            value = negative ? -std::numeric_limits<double>::infinity() : std::numeric_limits<double>::infinity();
            return {p, std::errc{}};
        }
        if (startsWithWord(p, last, "nan"))
        {
            p += 3;
            if (p != last && *p == '(')
            {
                const char* q = p + 1;
                while (q != last && (isDigit(*q) || (lower(*q) >= 'a' && lower(*q) <= 'z') || *q == '_'))
                    ++q;
                if (q != last && *q == ')')
                    p = q + 1;
            }
            value = negative ? -std::numeric_limits<double>::quiet_NaN() : std::numeric_limits<double>::quiet_NaN();
            return {p, std::errc{}};
        }

        // Digits with at most one '.', at least one digit.
        std::size_t digits = 0;
        while (p != last && isDigit(*p))
        {
            ++p;
            ++digits;
        }
        if (p != last && *p == '.')
        {
            ++p;
            while (p != last && isDigit(*p))
            {
                ++p;
                ++digits;
            }
        }
        if (digits == 0)
            return {first, std::errc::invalid_argument};

        // The exponent, for general (scientific is not used by Spool and is read like general here), only when
        // it is complete: "1e" and "1e+" end before the e.
        if (format != std::chars_format::fixed && p != last && (*p == 'e' || *p == 'E'))
        {
            const char* q = p + 1;
            if (q != last && (*q == '+' || *q == '-'))
                ++q;
            if (q != last && isDigit(*q))
            {
                while (q != last && isDigit(*q))
                    ++q;
                p = q;
            }
        }

        // strtod_l reads exactly the pattern above (it would read more, such as hex or a '+', but it is only given
        // this much), correctly rounded, in the C locale.
        const std::size_t length = static_cast<std::size_t>(p - first);
        char small[128];
        std::string large;
        const char* text = nullptr;
        if (length < sizeof(small))
        {
            std::memcpy(small, first, length);
            small[length] = '\0';
            text = small;
        }
        else
        {
            try
            {
                large.assign(first, length);
            }
            catch (...)
            {
                return {first, std::errc::not_enough_memory};
            }
            text = large.c_str();
        }

        const locale_t locale = cLocale();
        if (locale == static_cast<locale_t>(nullptr))
            return {first, std::errc::not_enough_memory};
        char* end = nullptr;
        const int savedErrno = errno;
        errno = 0;
        const double parsed = strtod_l(text, &end, locale);
        const int error = errno;
        errno = savedErrno;
        if (end != text + length)
            return {first, std::errc::invalid_argument};
        // Overflow gives HUGE_VAL and underflow a result of 0 or a subnormal, each with ERANGE; std::from_chars
        // calls both out of range. A subnormal that is the correctly rounded value is kept, as MSVC's STL does.
        if (error == ERANGE && (std::isinf(parsed) || parsed == 0.0))
            return {p, std::errc::result_out_of_range};
        value = parsed;
        return {p, std::errc{}};
    }
}

#endif
