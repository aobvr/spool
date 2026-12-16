// spool_deckprint: the Deck's own file print (DESIGN 6.8.2), run outside FL through the fake host (tests/fakehost),
// for tools\fl-checks.ps1 and the flchecks tests (PLAN T3.09).
//
//   spool_deckprint --bundle <Spool Deck (dev).vst3> --source <in.wav> --folder <print folder>
//                   --speeds <cents>[,<cents>...] [--project <name>] [--format float32|int24] [--overs trim|float]
//                   [--source-bpm <bpm>] [--key <key>] [--result <file>] [--log-dir <dir>] [--timeout <s>]
//
// A file print starts from the Deck's window, which no command line has, so development builds of the Deck
// (SPOOL_TEST_FEATURES) carry a hook, the one fake-host scenario deck.13 uses: PrintService reads a request file named
// by the environment variable SPOOL_TEST_PRINT when the processor is first prepared, prints every speed on its own
// print thread, and writes a result file whose last line is "end" (PrintService.h, startTestRequest). This program
// writes the request, sets the variable, loads and prepares the Deck in the fake host, pumps messages until the
// result is complete, then releases and unloads the Deck and shows the result.
//
// The request names the format, so the Deck neither reads nor writes the user's settings.json. The speeds go into the
// request as the text given, so the Deck parses exactly that text. The prints go to <folder>\<project>\ (an empty
// project prints to "untitled"), named as in 6.8.5. The development Deck logs to SPOOL_LOG_DIR: --log-dir, else the
// variable as set, else <the result file's folder>\logs, never %LOCALAPPDATA%.
//
// Exit codes: 0 every speed was printed ("done"); 1 a speed was refused, failed or cancelled; 2 a usage error;
// 3 the Deck did not run the request (it would not load or prepare, the result never came, or the host saw errors
// or JUCE assertions). The release build of the Deck has no hook: the result never comes (3).

#include "fakehost/FakeHost.h"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <ole2.h>
#else
#include <cstdlib>
#endif

#include <chrono>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace
{
    constexpr int kExitDone = 0;
    constexpr int kExitNotDone = 1;
    constexpr int kExitUsage = 2;
    constexpr int kExitNoResult = 3;

#if defined(_WIN32)
    constexpr const wchar_t* kRequestVariableW = L"SPOOL_TEST_PRINT";  // PrintService::kTestRequestVariable
    constexpr const wchar_t* kLogVariableW = L"SPOOL_LOG_DIR";  // plugins/common/Log.h
#else
    // Off Windows the same names hold the narrow strings POSIX takes; wide(), environment() and
    // SetEnvironmentVariableW below are their POSIX counterparts, so run() reads the same on both.
    constexpr const char* kRequestVariableW = "SPOOL_TEST_PRINT";  // PrintService::kTestRequestVariable
    constexpr const char* kLogVariableW = "SPOOL_LOG_DIR";  // plugins/common/Log.h
#endif

    constexpr std::string_view kUsage =
        "spool_deckprint: the Deck's own file print, outside FL, through the fake host (PLAN T3.09).\n"
        "\n"
        "  spool_deckprint --bundle <Spool Deck (dev).vst3> --source <in.wav> --folder <print folder>\n"
        "                  --speeds <cents>[,<cents>...] [--project <name>] [--format float32|int24]\n"
        "                  [--overs trim|float] [--source-bpm <bpm>] [--key <key>] [--result <file>]\n"
        "                  [--log-dir <dir>] [--timeout <seconds>]\n"
        "\n"
        "  The prints go to <folder>\\<project>\\ (\"untitled\" without --project), named as the Deck names them.\n"
        "  --format float32 (the default) or int24 with --overs trim (the default) or float: the answer the\n"
        "  Deck would otherwise take from settings.json, which is neither read nor written.\n"
        "  --result: the Deck's result file (default <folder>\\spool-deckprint-result.txt); the request file is\n"
        "  written beside it. --timeout: how long to wait for the result (300 s).\n"
        "  Needs a development build of the Deck (its SPOOL_TEST_PRINT hook).\n"
        "\n"
        "  Exit codes: 0 every speed printed; 1 a speed refused or failed; 2 usage; 3 no result.\n";

    struct UsageError : std::runtime_error
    {
        using std::runtime_error::runtime_error;
    };

    std::filesystem::path fromUtf8(const std::string& text)
    {
        return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(text.data()), text.size()));
    }

    std::string toUtf8(const std::filesystem::path& path)
    {
        const std::u8string text = path.u8string();
        return std::string(reinterpret_cast<const char*>(text.data()), text.size());
    }

#if defined(_WIN32)
    std::wstring wide(const std::filesystem::path& path)
    {
        return path.wstring();
    }

    std::optional<std::wstring> environment(const wchar_t* name)
    {
        const DWORD size = GetEnvironmentVariableW(name, nullptr, 0);
        if (size == 0)
            return std::nullopt;
        std::wstring value(size, L'\0');
        const DWORD written = GetEnvironmentVariableW(name, value.data(), size);
        value.resize(written);
        return value;
    }
#else
    std::string wide(const std::filesystem::path& path)
    {
        return path.string();
    }

    std::optional<std::string> environment(const char* name)
    {
        const char* value = std::getenv(name);
        return value == nullptr ? std::nullopt : std::optional<std::string>(value);
    }

    bool SetEnvironmentVariableW(const char* name, const char* value)
    {
        return (value != nullptr ? setenv(name, value, 1) : unsetenv(name)) == 0;
    }
#endif

    struct Options
    {
        std::filesystem::path bundle;
        std::filesystem::path source;
        std::filesystem::path folder;
        std::string speeds;
        std::string project;
        std::string format = "float32";
        std::string overs = "trim";
        std::string sourceBpm;
        std::string key;
        std::filesystem::path result;
        std::filesystem::path logDir;
        double timeoutSeconds = 300.0;
    };

    Options parse(const std::vector<std::string>& args)
    {
        Options o;
        std::map<std::string, std::string> values;
        for (std::size_t i = 0; i < args.size(); ++i)
        {
            const std::string& a = args[i];
            if (!a.starts_with("--"))
                throw UsageError("unexpected argument '" + a + "'");
            if (i + 1 >= args.size())
                throw UsageError(a + " needs a value");
            if (!values.emplace(a.substr(2), args[++i]).second)
                throw UsageError(a + " is given more than once");
        }
        auto take = [&](const char* name) -> std::optional<std::string> {
            const auto it = values.find(name);
            if (it == values.end())
                return std::nullopt;
            std::string v = it->second;
            values.erase(it);
            return v;
        };
        auto require = [&](const char* name) {
            auto v = take(name);
            if (!v || v->empty())
                throw UsageError(std::string("--") + name + " is required");
            return *v;
        };
        auto absolute = [](const std::string& text) {
            std::error_code ec;
            const auto path = std::filesystem::absolute(fromUtf8(text), ec);
            return (ec ? fromUtf8(text) : path).lexically_normal();
        };

        o.bundle = absolute(require("bundle"));
        o.source = absolute(require("source"));
        o.folder = absolute(require("folder"));
        o.speeds = require("speeds");
        o.project = take("project").value_or("");
        o.format = take("format").value_or("float32");
        o.overs = take("overs").value_or("trim");
        o.sourceBpm = take("source-bpm").value_or("");
        o.key = take("key").value_or("");
        if (auto r = take("result"))
            o.result = absolute(*r);
        else
            o.result = o.folder / "spool-deckprint-result.txt";
        if (auto l = take("log-dir"))
            o.logDir = absolute(*l);
        if (auto t = take("timeout"))
        {
            try
            {
                o.timeoutSeconds = std::stod(*t);
            }
            catch (const std::exception&)
            {
                throw UsageError("--timeout " + *t + ": not a number of seconds");
            }
            if (!(o.timeoutSeconds > 0.0))
                throw UsageError("--timeout must be above 0");
        }
        if (!values.empty())
            throw UsageError("unknown option --" + values.begin()->first);
        if (o.format != "float32" && o.format != "int24")
            throw UsageError("--format " + o.format + ": use float32 or int24");
        if (o.overs != "trim" && o.overs != "float")
            throw UsageError("--overs " + o.overs + ": use trim or float");
        for (const char c : o.speeds + o.project + o.sourceBpm + o.key)
            if (c == '\n' || c == '\r')
                throw UsageError("the values cannot hold line breaks");
        return o;
    }

    using Fields = std::map<std::string, std::string>;

    struct Result
    {
        bool complete = false;
        Fields source;
        std::vector<Fields> jobs;
        std::vector<std::string> lines;
    };

    Fields parseFields(const std::string& line)
    {
        Fields fields;
        std::stringstream in(line);
        std::string token;
        std::getline(in, token, '\t');  // the record's kind
        while (std::getline(in, token, '\t'))
        {
            const auto equals = token.find('=');
            if (equals != std::string::npos)
                fields[token.substr(0, equals)] = token.substr(equals + 1);
        }
        return fields;
    }

    // PrintService::writeResult's format: "spool-print-result 1", a "source" line, one "job" line per speed and an
    // "end" line, written beside the file and moved over it.
    Result readResult(const std::filesystem::path& file)
    {
        Result result;
        std::ifstream in(file, std::ios::binary);
        std::string line;
        if (!std::getline(in, line) || line != "spool-print-result 1")
            return result;
        result.lines.push_back(line);
        while (std::getline(in, line))
        {
            result.lines.push_back(line);
            if (line.rfind("source\t", 0) == 0)
                result.source = parseFields(line);
            else if (line.rfind("job\t", 0) == 0)
                result.jobs.push_back(parseFields(line));
            else if (line.rfind("end\t", 0) == 0)
                result.complete = true;
        }
        return result;
    }

    int run(const Options& o)
    {
        using namespace spool::fakehost;

        std::error_code ec;
        if (!std::filesystem::is_regular_file(o.source, ec))
            throw std::runtime_error("there is no source file " + toUtf8(o.source));
        std::filesystem::create_directories(o.folder, ec);
        std::filesystem::create_directories(o.result.parent_path(), ec);
        std::filesystem::remove(o.result, ec);

        // The Deck's log stays out of %LOCALAPPDATA%.
        std::filesystem::path logDir = o.logDir;
        if (logDir.empty())
        {
            const auto set = environment(kLogVariableW);
            if (!set || set->empty() || !std::filesystem::path(*set).is_absolute())
                logDir = o.result.parent_path() / "logs";
        }
        if (!logDir.empty())
        {
            std::filesystem::create_directories(logDir, ec);
            SetEnvironmentVariableW(kLogVariableW, wide(logDir).c_str());
        }

        // The request (PrintService::startTestRequest), beside the result.
        const auto request = o.result.parent_path() / (o.result.stem().wstring() + L".request.txt");
        {
            std::ofstream out(request, std::ios::binary | std::ios::trunc);
            out << "source=" << toUtf8(o.source) << "\n"
                << "folder=" << toUtf8(o.folder) << "\n"
                << "project=" << o.project << "\n"
                << "sourceBpm=" << o.sourceBpm << "\n"
                << "key=" << o.key << "\n"
                << "tuning=0\n"
                << "format=" << o.format << "\n"
                << "overs=" << o.overs << "\n"
                << "speeds=" << o.speeds << "\n"
                << "result=" << toUtf8(o.result) << "\n";
            out.close();
            if (!out)
                throw std::runtime_error("cannot write the request " + toUtf8(request));
        }

        std::printf("bundle     %s\nsource     %s\nfolder     %s\nspeeds     %s c, %s%s\n", toUtf8(o.bundle).c_str(),
                    toUtf8(o.source).c_str(), toUtf8(o.folder).c_str(), o.speeds.c_str(), o.format.c_str(),
                    o.format == "int24" ? (", overs " + o.overs).c_str() : "");

        SetEnvironmentVariableW(kRequestVariableW, wide(request).c_str());
        Result result;
        bool loaded = false;
        bool prepared = false;
        std::vector<std::string> errors;
        std::size_t assertions = 0;
        std::string report;
        {
            FakeHost host;
            loaded = host.load(o.bundle);
            prepared = loaded && host.prepare({});
            const auto deadline = std::chrono::steady_clock::now()
                                  + std::chrono::milliseconds(static_cast<long long>(o.timeoutSeconds * 1000.0));
            while (prepared && std::chrono::steady_clock::now() < deadline)
            {
                host.idle(std::chrono::milliseconds(50));
                if (std::filesystem::exists(o.result, ec))
                {
                    result = readResult(o.result);
                    if (result.complete)
                        break;
                }
            }
            // The variable goes before the Deck does: nothing else in this process starts a request.
            SetEnvironmentVariableW(kRequestVariableW, nullptr);
            if (prepared)
                host.release();
            host.unload();
            errors = host.errors();
            assertions = host.juceAssertions();
            if (!loaded || !prepared || !result.complete || !errors.empty() || assertions > 0)
                report = host.report();
        }

        for (const auto& line : result.lines)
            std::printf("result     %s\n", line.c_str());
        if (!loaded || !prepared)
        {
            std::fprintf(stderr, "spool_deckprint: the Deck could not be %s\n%s\n", loaded ? "prepared" : "loaded", report.c_str());
            return kExitNoResult;
        }
        if (!result.complete)
        {
            std::fprintf(stderr, "spool_deckprint: no complete result in %s after %.0f s (a release build has no "
                                 "SPOOL_TEST_PRINT hook)\n%s\n",
                         toUtf8(o.result).c_str(), o.timeoutSeconds, report.c_str());
            return kExitNoResult;
        }
        if (!errors.empty() || assertions > 0)
        {
            for (const auto& e : errors)
                std::fprintf(stderr, "spool_deckprint: host error: %s\n", e.c_str());
            std::fprintf(stderr, "spool_deckprint: %zu JUCE assertion(s)\n%s\n", assertions, report.c_str());
            return kExitNoResult;
        }
        bool allDone = !result.jobs.empty() && result.source["state"] == "ready";
        for (auto& job : result.jobs)
        {
            std::printf("print      %s %s c: %s%s%s\n", job["status"].c_str(), job["cents"].c_str(), job["file"].c_str(),
                        job["message"].empty() ? "" : " - ", job["message"].c_str());
            allDone = allDone && job["status"] == "done";
        }
        return allDone ? kExitDone : kExitNotDone;
    }
}

#if defined(_WIN32)
int wmain(int argc, wchar_t** argv)
{
    std::vector<std::string> args;
    for (int i = 1; i < argc; ++i)
        args.push_back(toUtf8(std::filesystem::path(argv[i])));
#else
int main(int argc, char** argv)
{
    std::vector<std::string> args;
    for (int i = 1; i < argc; ++i)
        args.emplace_back(argv[i]);  // UTF-8 already
#endif
    if (args.empty() || args.front() == "--help" || args.front() == "-h" || args.front() == "help")
    {
        std::fputs(kUsage.data(), stdout);
        return args.empty() ? kExitUsage : kExitDone;
    }

    // The main thread is a GUI host's main thread, as in the fake host's own program: a single-threaded apartment
    // that pumps messages (on macOS the thread whose run loop JUCE posts to, with nothing to initialise).
#if defined(_WIN32)
    const HRESULT ole = OleInitialize(nullptr);
#endif
    int code = kExitNoResult;
    try
    {
        code = run(parse(args));
    }
    catch (const UsageError& e)
    {
        std::fprintf(stderr, "spool_deckprint: %s (run 'spool_deckprint --help' for usage)\n", e.what());
        code = kExitUsage;
    }
    catch (const std::exception& e)
    {
        std::fprintf(stderr, "spool_deckprint: error: %s\n", e.what());
        code = kExitNoResult;
    }
#if defined(_WIN32)
    if (SUCCEEDED(ole))
        OleUninitialize();
#endif
    return code;
}
