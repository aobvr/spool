// tests/validation/fake_pluginval.cpp - a stand-in for pluginval.exe, built as spool_fake_pluginval
// for validation_selftest.ps1. The self-test puts it into a copy of tools\pluginval.ps1 whose
// tools.lock pins it, so the script is run end to end with no pluginval, no plugin and no window.
// It is never installed and never takes the real pluginval's place.
//
// It reads the command line tools\pluginval.ps1 gives pluginval and behaves as pluginval 2.0 does
// where the script depends on it:
//   - an option missing from the command line is read from its environment variable: the strictness
//     from STRICTNESS_LEVEL, --skip-gui-tests from SKIP_GUI_TESTS;
//   - the editor tests (Editor, Open editor whilst processing, Background thread state) run only
//     when the GUI tests are not skipped.
// It prints what it saw of the option variables the self-test sets ("fake pluginval: env
// NAME=<value or <unset>>"), the lines pluginval prints around each test, and writes the
// --json-results report in pluginval's layout, every test passed. Exit code 0, or 1 when it has no
// --json-results or cannot write it.
//
// SPOOL_FAKE_PLUGINVAL_NO_GUI_TESTS=1 (not an option variable, so tools\pluginval.ps1 passes it
// through) leaves the editor tests out even then: a GUI run whose report lacks them, which
// tools\pluginval.ps1 -WithGui must fail.

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <vector>

namespace
{
std::optional<std::wstring> environmentVariable (const wchar_t* name)
{
    wchar_t* buffer = nullptr;
    size_t length = 0;
    if (_wdupenv_s (&buffer, &length, name) != 0 || buffer == nullptr)
        return std::nullopt;
    std::wstring value (buffer);
    std::free (buffer);
    return value;
}

// pluginval reads a flag's variable as set unless it is empty, 0 or false.
bool isSet (const std::optional<std::wstring>& value)
{
    return value.has_value() && ! value->empty() && *value != L"0" && *value != L"false";
}

// The text as ASCII for the console and the report: anything else becomes '?'.
std::string ascii (const std::wstring& text)
{
    std::string out;
    for (const wchar_t c : text)
        out += (c >= 0x20 && c < 0x7f) ? static_cast<char> (c) : '?';
    return out;
}

std::string jsonString (const std::string& text)
{
    std::string out = "\"";
    for (const char c : text)
    {
        if (c == '"' || c == '\\')
            out += '\\';
        out += c;
    }
    return out + "\"";
}
} // namespace

int wmain (int argc, wchar_t* argv[])
{
    std::wstring jsonPath;
    std::optional<std::wstring> strictness;
    bool skipGui = false;
    for (int i = 1; i < argc; ++i)
    {
        const std::wstring arg = argv[i];
        if (arg == L"--json-results" && i + 1 < argc)
            jsonPath = argv[++i];
        else if (arg == L"--strictness-level" && i + 1 < argc)
            strictness = argv[++i];
        else if (arg == L"--skip-gui-tests")
            skipGui = true;
    }

    for (const wchar_t* name : { L"SKIP_GUI_TESTS", L"DISABLED_TESTS", L"STRICTNESS_LEVEL" })
    {
        const auto value = environmentVariable (name);
        std::printf ("fake pluginval: env %s=%s\n", ascii (name).c_str(), value ? ascii (*value).c_str() : "<unset>");
    }

    // As pluginval 2.0: the command line first, then the option's environment variable.
    if (! strictness)
        strictness = environmentVariable (L"STRICTNESS_LEVEL");
    if (! strictness)
        strictness = L"5";
    if (! skipGui)
        skipGui = isSet (environmentVariable (L"SKIP_GUI_TESTS"));
    const bool editorTests = ! skipGui && ! isSet (environmentVariable (L"SPOOL_FAKE_PLUGINVAL_NO_GUI_TESTS"));

    std::vector<std::string> tests { "Plugin info", "Plugin state" };
    if (editorTests)
        tests.insert (tests.end(), { "Editor", "Open editor whilst processing", "Background thread state" });

    std::printf ("Random seed: 0x5eed\n");
    for (const auto& test : tests)
        std::printf ("Starting tests in: pluginval / %s...\nCompleted tests in pluginval / %s\n", test.c_str(), test.c_str());

    if (jsonPath.empty())
    {
        std::printf ("fake pluginval: no --json-results was given\n");
        return 1;
    }

    std::string report = "{\n  \"pluginval_version\": \"fake\",\n  \"properties\": { \"strictness_level\": "
                         + jsonString (ascii (*strictness)) + " },\n  \"summary\": { \"tests\": "
                         + std::to_string (tests.size()) + ", \"passed\": " + std::to_string (tests.size())
                         + ", \"failed\": 0, \"errors\": 0 },\n  \"tests\": [";
    for (size_t i = 0; i < tests.size(); ++i)
        report += std::string (i == 0 ? "\n" : ",\n") + "    { \"name\": " + jsonString (tests[i])
                  + ", \"status\": \"passed\", \"messages\": [] }";
    report += "\n  ]\n}\n";

    std::ofstream out (std::filesystem::path (jsonPath), std::ios::binary);
    out << report;
    out.close();
    if (! out)
    {
        std::printf ("fake pluginval: cannot write %s\n", ascii (jsonPath).c_str());
        return 1;
    }
    std::printf ("SUCCESS\n");
    return 0;
}
