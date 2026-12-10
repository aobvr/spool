// Windows.h: the window functions, against numpy's definitions.

#include "spool_testaudio/Filters.h"
#include "spool_testaudio/Windows.h"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <vector>

namespace ta = spool::testaudio;

TEST_CASE("Hann is numpy.hanning", "[windows]")
{
    const auto w = ta::windowHann(5);
    REQUIRE(w.size() == 5);
    CHECK(w[0] == 0.0);
    CHECK(std::abs(w[1] - 0.5) < 1e-15);
    CHECK(w[2] == 1.0);
    CHECK(std::abs(w[3] - 0.5) < 1e-15);
    CHECK(std::abs(w[4]) < 1e-15);
    CHECK(ta::windowHann(1) == std::vector<double>{1.0});
    CHECK(ta::windowHann(0).empty());
}

TEST_CASE("Kaiser is numpy.kaiser", "[windows]")
{
    CHECK(ta::windowKaiser(5, 0.0) == std::vector<double>(5, 1.0));
    const auto w = ta::windowKaiser(9, 8.6);
    REQUIRE(w.size() == 9);
    CHECK(std::abs(w[4] - 1.0) < 1e-15);
    CHECK(std::abs(w[0] - 1.0 / ta::besselI0(8.6)) < 1e-15);
    for (std::size_t i = 0; i < w.size(); ++i)
        CHECK(std::abs(w[i] - w[w.size() - 1 - i]) < 1e-15);
    CHECK(std::abs(ta::besselI0(0.0) - 1.0) < 1e-15);
    CHECK(std::abs(ta::besselI0(1.0) - 1.2660658777520082) < 1e-15);
}

TEST_CASE("Blackman-Harris has its four terms", "[windows]")
{
    const auto w = ta::windowBlackmanHarris(101);
    CHECK(std::abs(w[0] - (0.35875 - 0.48829 + 0.14128 - 0.01168)) < 1e-15);
    CHECK(std::abs(w[50] - 1.0) < 1e-15);
    CHECK(ta::windowBlackmanHarris(1) == std::vector<double>{1.0});
}
