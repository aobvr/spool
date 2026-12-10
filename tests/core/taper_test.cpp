// DESIGN 13.3 "Units, key maths", the taper's figures (6.14, T1.04): +/-6, 8, 10 and 16 % fill 41, 46, 51
// and 59 % of an automation lane; a 7-bit controller step near the centre is 2.00 c; the ends reach
// +/-2400 c; the inverse round-trips to 1e-12. The reference values were computed with 60-digit decimals
// (Python), not with this code.

#include "spool_core/Taper.h"
#include "spool_core/Units.h"

#include "decimal_text.h"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <limits>

namespace
{
    namespace taper = spool::taper;
    namespace units = spool::units;
    using spool::test::closeTo;
    using spool::test::decimalText;

    // The fraction of the lane between the normalised values of -p % and +p %.
    double laneCoverage(double percent)
    {
        const double up = units::centsFromRatio(units::ratioFromPercent(percent));
        const double down = units::centsFromRatio(units::ratioFromPercent(-percent));
        return taper::normalisedFromCents(up) - taper::normalisedFromCents(down);
    }
}

TEST_CASE("Taper: the ends reach +/-2400 c and the centre is 0 c", "[taper]")
{
    CHECK(taper::kK == 5.3);
    CHECK(taper::kRangeCents == 2400.0);
    CHECK(taper::centsFromNormalised(0.0) == -2400.0);
    CHECK(taper::centsFromNormalised(1.0) == 2400.0);
    CHECK(taper::centsFromNormalised(0.5) == 0.0);
    CHECK(taper::normalisedFromCents(-2400.0) == 0.0);
    CHECK(taper::normalisedFromCents(2400.0) == 1.0);
    CHECK(taper::normalisedFromCents(0.0) == 0.5);
}

TEST_CASE("Taper: +/-6 8 10 and 16 percent fill 41 46 51 and 59 percent of an automation lane", "[taper]")
{
    struct Case
    {
        double percent;
        const char* design;  // 6.14, whole percent
        double reference;    // 60-digit reference, percent of the lane
    };
    const Case cases[] = {
        {6.0, "41", 41.0137381051},
        {8.0, "46", 46.3462662390},
        {10.0, "51", 50.5208683699},
        {16.0, "59", 59.3966013113},
    };
    for (const Case& c : cases)
    {
        CAPTURE(c.percent);
        const double coverage = 100.0 * laneCoverage(c.percent);
        CHECK(decimalText(coverage, 0, false) == c.design);
        CHECK(std::abs(coverage - c.reference) < 1e-9);
    }

    // The linear v1 parameter gave +/-8 % only 5.78 % of the lane (6.14).
    const double linear = (units::centsFromRatio(1.08) - units::centsFromRatio(0.92)) / 4800.0;
    CHECK(decimalText(100.0 * linear, 2, false) == "5.78");
}

TEST_CASE("Taper: a 7-bit controller step near the centre is 2.00 c", "[taper]")
{
    // MIDI CC 63 and 64 of 0 .. 127 sit either side of the centre.
    const double step = taper::centsFromNormalised(64.0 / 127.0) - taper::centsFromNormalised(63.0 / 127.0);
    CHECK(decimalText(step, 2, false) == "2.00");
    CHECK(std::abs(step - 2.0004122312) < 1e-9);

    // The nine steps around the centre (CC 59 .. 68) are 2.00 to 2.12 c (reference: 2.000412 at the
    // centre, 2.112936 at the edges); the linear v1 parameter stepped 4800 / 127 = 37.80 c everywhere.
    for (int cc = 59; cc <= 67; ++cc)
    {
        const double each = taper::centsFromNormalised((cc + 1) / 127.0) - taper::centsFromNormalised(cc / 127.0);
        CAPTURE(cc, each);
        CHECK(each >= 2.0);
        CHECK(each < 2.12);
    }
}

TEST_CASE("Taper: matches the formula at reference points and round-trips to 1e-12", "[taper]")
{
    CHECK(closeTo(taper::centsFromNormalised(0.25), -168.720725997174046));
    CHECK(closeTo(taper::centsFromNormalised(0.75), 168.720725997174046));
    CHECK(closeTo(taper::normalisedFromCents(100.0), 0.70150699094101040));
    CHECK(closeTo(taper::normalisedFromCents(-100.0), 0.29849300905898960));
    CHECK(closeTo(taper::normalisedFromCents(1200.0), 0.93461580728565280));
    CHECK(closeTo(taper::normalisedFromCents(-1200.0), 0.06538419271434720));

    int misses = 0;
    double previous = -1e300;
    for (int k = 0; k <= 100000; ++k)
    {
        const double x = k / 100000.0;
        const double cents = taper::centsFromNormalised(x);
        const double back = taper::normalisedFromCents(cents);
        if (std::abs(back - x) > 1e-12 || ! (cents > previous))
        {
            if (++misses <= 3)
            {
                CAPTURE(x, cents, back, previous);
                FAIL_CHECK("normalised -> cents -> normalised missed, or the taper is not increasing");
            }
        }
        previous = cents;
    }
    for (int k = -240000; k <= 240000; ++k)
    {
        const double cents = k / 100.0;
        const double back = taper::centsFromNormalised(taper::normalisedFromCents(cents));
        if (! closeTo(back, cents, 1e-12) && ++misses <= 6)
        {
            CAPTURE(cents, back);
            FAIL_CHECK("cents -> normalised -> cents missed");
        }
    }
    CHECK(misses == 0);
}

TEST_CASE("Taper: clamps outside its range and maps NaN to the centre", "[taper]")
{
    CHECK(taper::centsFromNormalised(-0.5) == -2400.0);
    CHECK(taper::centsFromNormalised(1.5) == 2400.0);
    CHECK(taper::normalisedFromCents(-5000.0) == 0.0);
    CHECK(taper::normalisedFromCents(5000.0) == 1.0);
    CHECK(taper::centsFromNormalised(std::numeric_limits<double>::quiet_NaN()) == 0.0);
    CHECK(taper::normalisedFromCents(std::numeric_limits<double>::quiet_NaN()) == 0.5);
    CHECK(taper::normalisedFromCents(-std::numeric_limits<double>::infinity()) == 0.0);
}
