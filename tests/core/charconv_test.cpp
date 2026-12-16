// spool::fromChars (spool_core/CharConv.h): std::from_chars for double where the C++ library has it, and the
// stand-in with the same contract where it does not (Apple's libc++). The same cases pass on both, so the
// stand-in reads every text the four callers give it as std::from_chars does on Windows.

#include "spool_core/CharConv.h"

#include <catch2/catch_test_macros.hpp>

#include <bit>
#include <cmath>
#include <cstdint>
#include <string_view>
#include <system_error>

namespace
{
    struct Read
    {
        std::errc ec;
        std::size_t used;  // characters read
        double value;
    };

    Read read(std::string_view text, std::chars_format format = std::chars_format::general)
    {
        double value = -12345.0;
        const auto [ptr, ec] = spool::fromChars(text.data(), text.data() + text.size(), value, format);
        return {ec, static_cast<std::size_t>(ptr - text.data()), value};
    }

    std::uint64_t bits(double x)
    {
        return std::bit_cast<std::uint64_t>(x);
    }
}

TEST_CASE("fromChars reads plain decimals exactly", "[charconv]")
{
    const auto r = read("128.5");
    CHECK(r.ec == std::errc{});
    CHECK(r.used == 5);
    CHECK(r.value == 128.5);

    CHECK(read("-0.25").value == -0.25);
    CHECK(read(".5").value == 0.5);
    CHECK(read("5.").value == 5.0);
    CHECK(read("007").value == 7.0);
    // Correctly rounded: 0.1 and 2/3 are the nearest doubles, bit for bit.
    CHECK(bits(read("0.1").value) == bits(0.1));
    CHECK(bits(read("0.6666666666666666").value) == bits(0.6666666666666666));
    CHECK(bits(read("123.456789012345678901234567890").value) == bits(123.456789012345678901234567890));
    CHECK(std::signbit(read("-0").value));
}

TEST_CASE("fromChars stops where the number ends", "[charconv]")
{
    CHECK(read("140bpm").used == 3);
    CHECK(read("1.5.2").used == 3);
    CHECK(read("12 ").used == 2);
    // An exponent is read by general only, and only when it is complete.
    CHECK(read("1e3").value == 1000.0);
    CHECK(read("1E-2").value == 0.01);
    CHECK(read("2e+1").value == 20.0);
    CHECK(read("1e").used == 1);
    CHECK(read("1e+").used == 1);
    CHECK(read("1e3", std::chars_format::fixed).used == 1);
    CHECK(read("1e3", std::chars_format::fixed).value == 1.0);
}

TEST_CASE("fromChars refuses what std::from_chars refuses", "[charconv]")
{
    for (std::string_view text : {"", "+1", " 1", ".", "-", "-.", "e5", "x1", "0x10p0"})
    {
        CAPTURE(text);
        const auto r = read(text);
        if (text == "0x10p0")
        {
            // Not hex: the leading 0 is the number.
            CHECK(r.ec == std::errc{});
            CHECK(r.used == 1);
            CHECK(r.value == 0.0);
            continue;
        }
        CHECK(r.ec == std::errc::invalid_argument);
        CHECK(r.used == 0);
        CHECK(r.value == -12345.0);
    }
}

TEST_CASE("fromChars reads infinities and NaN, and reports out of range", "[charconv]")
{
    CHECK(std::isinf(read("inf").value));
    CHECK(read("INFINITY").used == 8);
    CHECK(read("-Inf").value < 0.0);
    CHECK(std::isnan(read("nan").value));
    CHECK(read("nan(123)").used == 8);

    // What lands in the value then differs: the standard says unchanged, MSVC's STL writes infinity. Every caller
    // checks ec first and drops the value.
    const auto big = read("1e400");
    CHECK(big.ec == std::errc::result_out_of_range);
    CHECK(big.used == 5);
}
