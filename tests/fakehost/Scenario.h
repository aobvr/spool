#pragma once

// Scenario support for the fake host's programs (spool_fakehost.exe, FLFakeHost.exe and
// spool_fakehost_tests.exe, one program under three names). Scenarios are Catch2 test cases in
// scenarios/*.cpp; see README.md for how to write one.

#include "fakehost/FakeHost.h"

#include <filesystem>
#include <map>
#include <optional>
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

    // The same, or a failed test that says what is missing and how to give one. A bundle folder counts only
    // with its module binary in it (<bundle>\Contents\x86_64-win\<bundle file name>, what the SDK loads; on
    // macOS <bundle>/Contents/MacOS/<bundle name without .vst3>): JUCE's configure makes the folder long before
    // a build puts the module there.
    [[nodiscard]] std::filesystem::path requireBundle(std::string_view name);

    // Why the SDK could not load a module from this path, or empty if it could try: a bundle folder with its
    // module binary, or a module file on its own. A trailing separator is ignored.
    [[nodiscard]] std::string bundleProblem(const std::filesystem::path& bundle);

    // Where scenarios write their files, always absolute: --out (with --scenario) or --out-dir, made absolute
    // against the current folder, else <build>/tests/fakehost/out.
    [[nodiscard]] std::filesystem::path outRoot();

    // <out>/<program name>/<scenario>, made if needed.
    [[nodiscard]] std::filesystem::path outputDir(std::string_view scenario);

    // The development plugins log to %SPOOL_LOG_DIR%, else to %LOCALAPPDATA%\Spool\logs (plugins/common/Log.h).
    // main() calls this before any scenario loads a plugin, so a run by hand keeps the logs in the build tree:
    // an unset or empty SPOOL_LOG_DIR becomes <out>\logs, and a relative one is made absolute (the plugins
    // ignore a relative folder). An absolute one, such as ctest's, is kept. Returns the folder in force.
    std::filesystem::path setLogFolder();

    // This program's file name without its extension, and whether it starts with "FL": JUCE then takes
    // its FL Studio paths (DESIGN 13.1). On macOS JUCE knows FL by "OsxFL" in the name (OsxFLFakeHost).
    [[nodiscard]] std::string programName();
    [[nodiscard]] bool runningAsFl();

    // An environment variable of this process as a path (empty when it is unset), and setting one, or removing it
    // with nullopt, so a plugin in this process sees it: SetEnvironmentVariableW on Windows, setenv elsewhere.
    // setEnvironment returns whether it worked.
    [[nodiscard]] std::filesystem::path environmentPath(const std::string& variable);
    bool setEnvironment(const std::string& variable, const std::optional<std::filesystem::path>& value);

    // The run's output as a 32-bit float WAV, and the host's report as text.
    void saveOutput(const RunResult& run, double sampleRate, const std::filesystem::path& file);
    void saveReport(const FakeHost& host, const std::filesystem::path& file);
}
