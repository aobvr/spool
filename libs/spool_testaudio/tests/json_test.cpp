// Json.h: the report writer.

#include "spool_testaudio/Json.h"

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <limits>
#include <string>

namespace ta = spool::testaudio;

TEST_CASE("the JSON writer nests and indents", "[json]")
{
    ta::JsonWriter json;
    json.beginObject();
    json.member("name", "compare");
    json.member("count", 3);
    json.key("list");
    json.beginArray();
    json.value(1.5);
    json.value(true);
    json.null();
    json.beginObject();
    json.endObject();
    json.endArray();
    json.key("empty");
    json.beginArray();
    json.endArray();
    json.endObject();

    const std::string expected = "{\n"
                                 "  \"name\": \"compare\",\n"
                                 "  \"count\": 3,\n"
                                 "  \"list\": [\n"
                                 "    1.5,\n"
                                 "    true,\n"
                                 "    null,\n"
                                 "    {}\n"
                                 "  ],\n"
                                 "  \"empty\": []\n"
                                 "}\n";
    CHECK(json.str() == expected);
}

TEST_CASE("JSON strings are escaped", "[json]")
{
    CHECK(ta::JsonWriter::quote("a\"b\\c") == "\"a\\\"b\\\\c\"");
    CHECK(ta::JsonWriter::quote("line\nnext\ttab") == "\"line\\nnext\\ttab\"");
    CHECK(ta::JsonWriter::quote(std::string("\x01", 1)) == "\"\\u0001\"");
    CHECK(ta::JsonWriter::quote("C:\\VST\\caf\xC3\xA9.wav") == "\"C:\\\\VST\\\\caf\xC3\xA9.wav\"");
}

TEST_CASE("JSON numbers read back exactly, and what JSON cannot hold is null", "[json]")
{
    auto one = [](auto v) {
        ta::JsonWriter json;
        json.beginArray();
        json.value(v);
        json.endArray();
        return json.str();
    };
    CHECK(one(0.1) == "[\n  0.1\n]\n");
    CHECK(one(1e-300) == "[\n  1e-300\n]\n");
    CHECK(one(123456789.0) == "[\n  123456789\n]\n");
    CHECK(one(-0.0) == "[\n  -0\n]\n");
    CHECK(one(std::numeric_limits<double>::quiet_NaN()) == "[\n  null\n]\n");
    CHECK(one(-std::numeric_limits<double>::infinity()) == "[\n  null\n]\n");
    CHECK(one(std::numeric_limits<std::int64_t>::min()) == "[\n  -9223372036854775808\n]\n");
    CHECK(one(std::numeric_limits<std::uint64_t>::max()) == "[\n  18446744073709551615\n]\n");
    CHECK(one(false) == "[\n  false\n]\n");
}
