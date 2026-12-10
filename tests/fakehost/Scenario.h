#pragma once

// Scenario support for the fake host's programs (spool_fakehost.exe, FLFakeHost.exe and
// spool_fakehost_tests.exe, one program under three names). Scenarios are Catch2 test cases in
// scenarios/*.cpp; see README.md for how to write one.

#include "fakehost/FakeHost.h"

#include <filesystem>
#include <map>
#include <string>
#include <string_view>

namespace spool::fakehost::scenario
{
    // The command line's own options (main.cpp fills them in).
    struct Options
    {
        std::string plugin;                          // --plugin: the bundle under test, for every name
        std::map<std::string, std::string> bundles;  // --bundle <name>=<bundle>
        std::filesystem::path outDir;                // --out (with --scenario) or --out-dir
    };

    [[nodiscard]] Options& options();

    // The bundle a scenario asks for by name ("deck", "host"): --bundle <name>=, else --plugin, else the
    // environment variable SPOOL_FAKEHOST_<NAME>, else this build tree's own bundle. Empty if none.
    [[nodiscard]] std::filesystem::path bundle(std::string_view name);

    // The same, or a failed test that says how to give one (and a failed test if it does not exist).
    [[nodiscard]] std::filesystem::path requireBundle(std::string_view name);

    // <out>/<program name>/<scenario>, made if needed. <out> defaults to <build>/tests/fakehost/out.
    [[nodiscard]] std::filesystem::path outputDir(std::string_view scenario);

    // This program's file name without its extension, and whether it starts with "FL": JUCE then takes
    // its FL Studio paths (DESIGN 13.1).
    [[nodiscard]] std::string programName();
    [[nodiscard]] bool runningAsFl();

    // The run's output as a 32-bit float WAV, and the host's report as text.
    void saveOutput(const RunResult& run, double sampleRate, const std::filesystem::path& file);
    void saveReport(const FakeHost& host, const std::filesystem::path& file);
}
