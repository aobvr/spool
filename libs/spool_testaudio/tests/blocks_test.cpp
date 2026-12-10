// Blocks.h: block partitions, including the DSP review's FL-like pattern.

#include "spool_testaudio/Blocks.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <numeric>
#include <vector>

namespace ta = spool::testaudio;

namespace
{
    std::size_t sum(const std::vector<std::size_t>& blocks)
    {
        return std::accumulate(blocks.begin(), blocks.end(), std::size_t{0});
    }

    // The review's host tempo: 140 BPM, a ramp to 150 from 0.5 s to 1.5 s at 48 kHz.
    double reviewTempo(std::size_t n)
    {
        if (n <= 24000)
            return 140.0;
        if (n >= 72000)
            return 150.0;
        return 140.0 + 10.0 * static_cast<double>(n - 24000) / 48000.0;
    }
}

TEST_CASE("fixed blocks", "[blocks]")
{
    const auto blocks = ta::fixedBlocks(124800, 214);
    CHECK(blocks.size() == 584);
    CHECK(blocks.front() == 214);
    CHECK(blocks.back() == 38);
    CHECK(sum(blocks) == 124800);
    CHECK(ta::fixedBlocks(1024, 512) == std::vector<std::size_t>{512, 512});
    CHECK(ta::fixedBlocks(0, 512).empty());
}

TEST_CASE("FL-like blocks match the DSP review's pattern", "[blocks]")
{
    // c_pipeline_lp15.py: fl_blocks(T_TOTAL, 96, 512) -> n=851, min 1, max 215.
    const auto blocks = ta::flLikeBlocks(124800, 48000.0, reviewTempo, 96, 512);
    CHECK(blocks.size() == 851);
    CHECK(*std::min_element(blocks.begin(), blocks.end()) == 1);
    CHECK(*std::max_element(blocks.begin(), blocks.end()) == 215);
    CHECK(sum(blocks) == 124800);
    const std::vector<std::size_t> first{215, 214, 83, 131, 215, 166, 48, 214, 215, 35, 179, 214};
    CHECK(std::vector<std::size_t>(blocks.begin(), blocks.begin() + 12) == first);

    // Ticks only: 214 or 215 samples at 140 BPM.
    const auto ticks = ta::flLikeBlocks(48000, 48000.0, [](std::size_t) { return 140.0; }, 96, 0);
    for (std::size_t i = 0; i + 1 < ticks.size(); ++i)
        REQUIRE((ticks[i] == 214 || ticks[i] == 215));
}

TEST_CASE("random splits keep the total and split about the asked share", "[blocks]")
{
    const auto base = ta::fixedBlocks(512000, 512);
    const auto split = ta::withRandomSplits(base, 0.25, 7);
    CHECK(sum(split) == 512000);
    const double extra = static_cast<double>(split.size() - base.size());
    CHECK(std::abs(extra - 250.0) < 5.0 * std::sqrt(1000.0 * 0.25 * 0.75));
    CHECK(ta::withRandomSplits(base, 0.25, 7) == split);
    CHECK(*std::min_element(split.begin(), split.end()) >= 1);

    const std::vector<std::size_t> small{1, 2, 8};
    CHECK(ta::withRandomSplits(small, 1.0, 3) == small); // shorter than minLength: never split
}

TEST_CASE("random blocks stay in their bounds", "[blocks]")
{
    const auto blocks = ta::randomBlocks(100000, 1, 2048, 11);
    CHECK(sum(blocks) == 100000);
    for (std::size_t i = 0; i + 1 < blocks.size(); ++i)
    {
        REQUIRE(blocks[i] >= 1);
        REQUIRE(blocks[i] <= 2048);
    }
    CHECK(ta::randomBlocks(100000, 1, 2048, 11) == blocks);
}
