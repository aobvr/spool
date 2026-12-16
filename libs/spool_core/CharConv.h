#pragma once

#include <charconv>

// std::from_chars for double, on every platform Spool builds on.
//
// The C++ library of Apple's toolchain (libc++ 19, Command Line Tools 16) has std::to_chars for double but no
// std::from_chars for it. spool::fromChars is std::from_chars where the library has it (MSVC's STL, so Windows
// calls exactly what it always has), and elsewhere a stand-in with the same contract for the formats Spool uses,
// fixed and general (no hex):
//   - the pattern: an optional '-', then digits with at most one '.', at least one digit; general also takes an
//     exponent (e or E, an optional sign, digits) when one is complete; or inf, infinity, nan, nan(...) in any case.
//     No leading '+', no white space. The longest such prefix is read.
//   - ptr is just past it; ec is std::errc::invalid_argument (ptr = first) when there is none, and
//     std::errc::result_out_of_range when the value does not fit a double. The value is then left unchanged, as the
//     standard says (MSVC's STL writes infinity or zero there instead); callers check ec and do not read it.
//   - the value is the correctly rounded double, the same std::from_chars gives, read in the C locale whatever the
//     process's locale is.
// Not for the audio thread (a long input allocates; the C locale is created once, on first use).

namespace spool
{
    std::from_chars_result fromChars(const char* first, const char* last, double& value,
                                     std::chars_format format = std::chars_format::general) noexcept;
}
