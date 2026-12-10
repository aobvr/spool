#pragma once

// Helpers for the spool_testaudio tests.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <filesystem>
#include <span>
#include <string_view>
#include <system_error>
#include <vector>

namespace spool::testaudio::test
{
    // A scratch directory for tests that write files: <working directory>/testaudio-scratch/<name>,
    // emptied first. ctest runs the tests in the build tree, so the files stay there.
    inline std::filesystem::path scratchDirectory(std::string_view name)
    {
        const auto dir = std::filesystem::current_path() / "testaudio-scratch" / std::filesystem::path(name);
        std::error_code ignored;
        std::filesystem::remove_all(dir, ignored);
        std::filesystem::create_directories(dir);
        return dir;
    }

    inline std::vector<double> add(std::span<const double> a, std::span<const double> b)
    {
        std::vector<double> out(std::max(a.size(), b.size()), 0.0);
        for (std::size_t i = 0; i < a.size(); ++i)
            out[i] += a[i];
        for (std::size_t i = 0; i < b.size(); ++i)
            out[i] += b[i];
        return out;
    }

    inline std::vector<double> scaled(std::span<const double> a, double gain)
    {
        std::vector<double> out(a.begin(), a.end());
        for (double& v : out)
            v *= gain;
        return out;
    }

    inline double maxAbsDifference(std::span<const double> a, std::span<const double> b)
    {
        double worst = 0.0;
        for (std::size_t i = 0; i < std::min(a.size(), b.size()); ++i)
            worst = std::max(worst, std::abs(a[i] - b[i]));
        return worst;
    }
}
