// main() of the fake host's program, built as spool_fakehost.exe (the CLI), FLFakeHost.exe (the same
// under a name JUCE takes for FL Studio) and spool_fakehost_tests.exe (the same again, for ctest).
// The scenarios are Catch2 test cases; this main adds the fake host's own options and passes the rest
// to Catch2.

#include "Scenario.h"

#include <catch2/catch_session.hpp>

#if defined(_WIN32)
#include <windows.h>
#include <ole2.h>
#endif

#include <cstdio>
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace
{
    constexpr const char* kUsage =
        "Spool fake host: a raw VST3 host that runs scripted scenarios (DESIGN 13.1, tests\\fakehost\\README.md).\n"
        "One program under three names: spool_fakehost (by hand), FLFakeHost (a host name that starts\n"
        "with FL, so JUCE plugins take their FL Studio paths) and spool_fakehost_tests (for ctest).\n"
        "\n"
        "  --plugin <bundle>          the .vst3 bundle under test, for every scenario of this run\n"
        "  --bundle <name>=<bundle>   a named bundle a scenario asks for (deck, host)\n"
        "  --scenario <name>          run this scenario: a test name, a wildcard or a [tag] expression\n"
        "  --out <dir>                with --scenario: where the scenarios write their files\n"
        "  --out-dir <dir>            the same, with or without --scenario\n"
        "  --list                     list the scenarios and their tags\n"
        "\n"
        "Without --scenario every other option is Catch2's, and --out is Catch2's report file.\n"
        "The development plugins log to SPOOL_LOG_DIR. When it is unset or empty, it is set to <out>\\logs\n"
        "(default <out>: <build>\\tests\\fakehost\\out) before a plugin loads; a relative value is made\n"
        "absolute against the current folder, and an absolute one is kept.\n"
        "Example: spool_fakehost --plugin \"build\\dev\\...\\Spool Deck (dev).vst3\" --scenario smoke --out build\\dev\\fakehost-out\n"
        "\n";

    // "--name value" or "--name=value" at argv[i]; advances i past a separate value.
    std::optional<std::string> optionValue(int argc, char* argv[], int& i, std::string_view name)
    {
        const std::string_view arg = argv[i];
        if (arg == name)
        {
            if (i + 1 >= argc)
            {
                std::fprintf(stderr, "%.*s needs a value\n", static_cast<int>(name.size()), name.data());
                std::exit(2);
            }
            return std::string(argv[++i]);
        }
        if (arg.size() > name.size() && arg.substr(0, name.size()) == name && arg[name.size()] == '=')
            return std::string(arg.substr(name.size() + 1));
        return std::nullopt;
    }

    bool isOption(std::string_view arg, std::string_view name)
    {
        return arg == name || (arg.size() > name.size() && arg.substr(0, name.size()) == name && arg[name.size()] == '=');
    }
}

int main(int argc, char* argv[])
{
    using spool::fakehost::scenario::options;

    // --out belongs to the fake host only when --scenario is given; Catch2 needs its own --out for
    // ctest's test discovery.
    bool scenarioMode = false;
    bool help = false;
    for (int i = 1; i < argc; ++i)
    {
        const std::string_view arg = argv[i];
        scenarioMode = scenarioMode || isOption(arg, "--scenario");
        help = help || arg == "-h" || arg == "--help" || arg == "-?";
    }

    std::vector<char*> catchArgs{argv[0]};
    std::optional<std::string> scenario;
    bool list = false;
    for (int i = 1; i < argc; ++i)
    {
        if (auto v = optionValue(argc, argv, i, "--plugin"))
        {
            options().plugin = *v;
        }
        else if (auto b = optionValue(argc, argv, i, "--bundle"))
        {
            const auto equals = b->find('=');
            if (equals == std::string::npos || equals == 0)
            {
                std::fprintf(stderr, "--bundle needs <name>=<bundle>\n");
                return 2;
            }
            options().bundles[b->substr(0, equals)] = b->substr(equals + 1);
        }
        else if (auto s = optionValue(argc, argv, i, "--scenario"))
        {
            scenario = *s;
        }
        else if (auto d = optionValue(argc, argv, i, "--out-dir"))
        {
            options().outDir = std::filesystem::path(std::u8string(d->begin(), d->end()));
        }
        else if (scenarioMode && isOption(argv[i], "--out"))
        {
            const auto o = optionValue(argc, argv, i, "--out");
            options().outDir = std::filesystem::path(std::u8string(o->begin(), o->end()));
        }
        else if (std::string_view(argv[i]) == "--list")
        {
            list = true;
        }
        else
        {
            catchArgs.push_back(argv[i]);
        }
    }

    if (help)
        std::fputs(kUsage, stdout);

    // The plugins' logs stay in the build tree on a run by hand, instead of going to %LOCALAPPDATA%\Spool\logs.
    // Before any scenario loads a plugin; ctest sets its own folder, which is kept.
    spool::fakehost::scenario::setLogFolder();

    // The main thread is a GUI host's main thread: a single-threaded apartment that pumps messages. On macOS it is the
    // thread whose run loop JUCE posts to (CFRunLoopGetMain), with nothing to initialise first.
#if defined(_WIN32)
    const HRESULT ole = OleInitialize(nullptr);
#endif

    Catch::Session session;
    int result = session.applyCommandLine(static_cast<int>(catchArgs.size()), catchArgs.data());
    if (result == 0)
    {
        if (scenario)
            session.configData().testsOrTags.push_back(*scenario);
        if (list)
            session.configData().listTests = true;
        result = session.run();
    }

#if defined(_WIN32)
    if (SUCCEEDED(ole))
        OleUninitialize();
#endif
    return result;
}
