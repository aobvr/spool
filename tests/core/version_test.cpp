#include "spool_core/Version.h"

#include <catch2/catch_test_macros.hpp>

#include <string_view>

TEST_CASE("spool::version() reports the project version", "[version]")
{
    // SPOOL_EXPECTED_VERSION is the project() version, passed in by tests/core/CMakeLists.txt.
    REQUIRE(std::string_view(spool::version()) == SPOOL_EXPECTED_VERSION);
}
