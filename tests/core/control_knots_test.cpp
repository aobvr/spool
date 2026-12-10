// ControlKnots (T1.06, DESIGN 7.3): block-rate control values as knots at their true times, read back as the
// straight line between the two knots around the time asked for.

#include "spool_core/ControlKnots.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

using spool::ControlKnots;

namespace
{
    // numpy's interp between two knots, the form the review's model used.
    double line(std::int64_t t0, double v0, std::int64_t t1, double v1, std::int64_t t)
    {
        const double slope = (v1 - v0) / static_cast<double>(t1 - t0);
        return slope * static_cast<double>(t - t0) + v0;
    }
}

TEST_CASE("ControlKnots: the value is the straight line between the knots around it", "[knots]")
{
    ControlKnots knots;
    knots.prepare(512);
    knots.add(0, 10.0);
    knots.add(100, 30.0);
    knots.add(300, -10.0);
    knots.add(301, 5.0);
    REQUIRE(knots.size() == 4);

    CHECK(knots.valueAt(-5) == 10.0); // before the first knot: the first value
    CHECK(knots.valueAt(0) == 10.0);  // at a knot: its value exactly
    CHECK(knots.valueAt(50) == 20.0);
    CHECK(knots.valueAt(99) == line(0, 10.0, 100, 30.0, 99));
    CHECK(knots.valueAt(100) == 30.0);
    CHECK(knots.valueAt(200) == 10.0);
    CHECK(knots.valueAt(299) == line(100, 30.0, 300, -10.0, 299));
    CHECK(knots.valueAt(300) == -10.0);
    CHECK(knots.valueAt(301) == 5.0);  // the newest knot
    CHECK(knots.valueAt(1000) == 5.0); // after it: held
    CHECK(knots.size() == 1);          // the queries dropped the knots behind them
}

TEST_CASE("ControlKnots: equal knots read back bit for bit at every time between them", "[knots]")
{
    // A constant control must not wobble: v + 0 * anything is v.
    ControlKnots knots;
    knots.prepare(512);
    const double v = 119.44;
    const std::int64_t times[] = {0, 1, 7, 214, 215, 512, 513, 700};
    for (const std::int64_t t : times)
        knots.add(t, v);
    bool allExact = true;
    for (std::int64_t t = -10; t < 800; ++t)
        allExact = allExact && knots.valueAt(t) == v;
    CHECK(allExact);
}

TEST_CASE("ControlKnots: a knot at the time of the newest one replaces its value", "[knots]")
{
    // An empty block and the block after it start at the same sample; the later values win.
    ControlKnots knots;
    knots.prepare(64);
    knots.add(0, 0.0);
    knots.add(100, 50.0);
    knots.add(100, 80.0);
    REQUIRE(knots.size() == 2);
    CHECK(knots.back().t == 100);
    CHECK(knots.back().v == 80.0);
    CHECK(knots.valueAt(50) == 40.0);
}

TEST_CASE("ControlKnots: clear drops the earlier knots so the next value is a step", "[knots]")
{
    ControlKnots knots;
    knots.prepare(64);
    knots.add(0, 0.0);
    knots.add(100, 100.0);
    knots.add(200, 200.0);
    CHECK(knots.valueAt(120) == 120.0);
    knots.clear();
    CHECK(knots.empty());
    CHECK(knots.valueAt(121) == 0.0); // no knots: 0
    knots.add(200, -50.0);
    CHECK(knots.valueAt(122) == -50.0); // not a line from 122 c: the new value, at once
    CHECK(knots.valueAt(400) == -50.0);
}

TEST_CASE("ControlKnots: a clock that goes back restarts the knots at the new time", "[knots]")
{
    ControlKnots knots;
    knots.prepare(64);
    knots.add(100, 1.0);
    knots.add(200, 2.0);
    knots.add(50, 3.0);
    REQUIRE(knots.size() == 1);
    CHECK(knots.front().t == 50);
    CHECK(knots.valueAt(60) == 3.0);
}

TEST_CASE("ControlKnots: room for one-sample blocks read the prepared delay behind", "[knots]")
{
    // The worst case for the room: a knot on every sample, read D samples late. Every value read at a knot's
    // own time must be that knot's value; a knot dropped too early would read as its successor's.
    for (const std::int64_t delay : {1, 2, 64, 512, 8192})
    {
        ControlKnots knots;
        knots.prepare(delay);
        CHECK(knots.capacity() == static_cast<std::size_t>(delay + 2));
        auto value = [](std::int64_t t) {
            return std::sin(0.37 * static_cast<double>(t)) * 100.0 + static_cast<double>(t % 7);
        };
        bool allExact = true;
        std::size_t most = 0;
        for (std::int64_t t = 0; t < 3 * delay + 100; ++t)
        {
            knots.add(t, value(t));
            most = std::max(most, knots.size());
            const std::int64_t asked = t - delay;
            allExact = allExact && knots.valueAt(asked) == value(std::max<std::int64_t>(asked, 0));
        }
        CHECK(allExact);
        CHECK(most <= knots.capacity());
    }
}

TEST_CASE("ControlKnots: knots that are never read drop the oldest and stay within their room", "[knots]")
{
    ControlKnots knots;
    knots.prepare(16);
    for (std::int64_t t = 0; t < 100; ++t)
        knots.add(t, static_cast<double>(t));
    CHECK(knots.size() == knots.capacity());
    CHECK(knots.front().t == 100 - static_cast<std::int64_t>(knots.capacity()));
    CHECK(knots.back().t == 99);
    CHECK(knots.valueAt(90) == 90.0);
}

TEST_CASE("ControlKnots: before prepare there is no room and the value is 0", "[knots]")
{
    ControlKnots knots;
    knots.add(0, 5.0);
    CHECK(knots.empty());
    CHECK(knots.valueAt(0) == 0.0);
}
