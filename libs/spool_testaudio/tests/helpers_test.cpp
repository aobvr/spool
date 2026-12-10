// TestHelpers.h: the scratch directory of the file-writing tests.

#include "TestHelpers.h"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>

namespace fs = std::filesystem;

namespace
{
    // Restores the working directory when it goes out of scope, also if a check throws.
    class WorkingDirectory
    {
    public:
        explicit WorkingDirectory(const fs::path& path) : saved_(fs::current_path()) { fs::current_path(path); }
        ~WorkingDirectory()
        {
            std::error_code ignored;
            fs::current_path(saved_, ignored);
        }
        WorkingDirectory(const WorkingDirectory&) = delete;
        WorkingDirectory& operator=(const WorkingDirectory&) = delete;

    private:
        fs::path saved_;
    };
}

TEST_CASE("T1.02 #4: the scratch directory is in the build tree wherever the tests run from", "[helpers]")
{
    // SPOOL_TESTAUDIO_SCRATCH is set by CMake to <build>/libs/spool_testaudio/testaudio-scratch.
    const fs::path root(SPOOL_TESTAUDIO_SCRATCH);
    REQUIRE(root.is_absolute());
    fs::create_directories(root);
    std::error_code ignored;
    fs::remove_all(root / "testaudio-scratch", ignored); // left by a run of the old helper

    fs::path dir;
    {
        // Run from somewhere else: inside the scratch root itself, so a directory made relative to
        // the working directory would show up as root/testaudio-scratch.
        const WorkingDirectory elsewhere(root);
        dir = spool::testaudio::test::scratchDirectory("working-directory-check");
    }
    CHECK(dir == root / "working-directory-check");
    CHECK(fs::is_directory(dir));
    CHECK_FALSE(fs::exists(root / "testaudio-scratch"));
}
