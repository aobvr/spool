// The Windows notifications of 8.8 (PLAN T3.07; plugins/common/Notifications.*), label "deck":
//   - where show() goes: a Windows notification in a host, the log only in Spool's own test programs and validators,
//     and as SPOOL_NOTIFICATIONS says;
//   - shown with Shell_NotifyIcon from a hidden message-only window the module owns: an icon with a balloon (the title,
//     the text, the warning icon, no sound), removed once Windows says it was shown, or after a time limit at the latest;
//   - the window goes, with any icon left, at JUCE's shutdown (the last plugin instance going);
//   - the Deck raises PRINT INCOMPLETE after an export whose print is incomplete.
// The shell call is replaced in these tests (development builds), so nothing reaches the taskbar of the user's desktop.
// On macOS, which has no notifications of Spool's yet, the Windows window and icon cases are skipped (and say so); the
// routes and the Deck's PRINT INCOMPLETE are checked there through the log line a notification is.

#include "Processor.h"
#include "deck_test_support.h"

#include "common/Notifications.h"

#include "spool_core/Units.h"

#include <catch2/catch_test_macros.hpp>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#endif

#include <algorithm>
#include <chrono>
#include <cmath>
#include <string>
#include <thread>
#include <vector>

namespace notifications = spool::common::notifications;
using Route = notifications::Route;

TEST_CASE("notifications: a host gets Windows notifications and Spool's own test programs the log", "[deck][notify]")
{
    CHECK(notifications::routeFor("FL64.exe", {}) == Route::Shell);
    CHECK(notifications::routeFor("C:\\Program Files\\Image-Line\\FL Studio 2026\\FL64.exe", {}) == Route::Shell);
    CHECK(notifications::routeFor("Ableton Live 12 Suite.exe", {}) == Route::Shell);
    for (const char* tool : {"spool_deck_tests.exe", "spool_fakehost.exe", "FLFakeHost.exe", "validator.exe", "pluginval.exe",
                             "spool_deckprint.exe", "OsxFLFakeHost", "spool_deck_tests"})
    {
        INFO(tool);
        CHECK(notifications::routeFor(tool, {}) == Route::Log);
    }
    CHECK(notifications::routeFor("FL64.exe", "log") == Route::Log);
    CHECK(notifications::routeFor("spool_fakehost.exe", " Shell ") == Route::Shell);
    // This program is one of Spool's own: a test run never puts a notification on the desktop.
    CHECK(notifications::route() == Route::Log);
#if SPOOL_TEST_FEATURES
    {
        // So show() logs only: no window is made and no icon added.
        const juce::ScopedJuceInitialiser_GUI juce;
        notifications::show("PRINT INCOMPLETE", "from a test program");
        CHECK(notifications::windowForTest() == nullptr);
        CHECK(notifications::iconsShownForTest() == 0);
    }
#endif
}

#if SPOOL_TEST_FEATURES && defined(_WIN32)
namespace
{
    struct ShellCallRecord
    {
        DWORD message = 0;
        NOTIFYICONDATAW data{};
    };

    std::vector<ShellCallRecord> shellCalls;

    int fakeShell(unsigned long message, void* data)
    {
        shellCalls.push_back({static_cast<DWORD>(message), *static_cast<NOTIFYICONDATAW*>(data)});
        return 1;
    }

    // The fake shell, for one test, and the real one back after it.
    struct FakeShell
    {
        FakeShell()
        {
            shellCalls.clear();
            notifications::setShellForTest(&fakeShell);
        }
        ~FakeShell()
        {
            notifications::setShellForTest(nullptr);
            notifications::setRemoveAfterForTest(0);
        }
        FakeShell(const FakeShell&) = delete;
        FakeShell& operator=(const FakeShell&) = delete;
    };

    int countOf(DWORD message)
    {
        int n = 0;
        for (const auto& call : shellCalls)
            n += call.message == message ? 1 : 0;
        return n;
    }

    // The message thread's queue, as the host's loop would run it.
    void pumpMessages(int milliseconds)
    {
        const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(milliseconds);
        while (std::chrono::steady_clock::now() < until)
        {
            MSG message;
            while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
            {
                TranslateMessage(&message);
                DispatchMessageW(&message);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    }
}

TEST_CASE("notifications: shown from a hidden message-only window and removed after display", "[deck][notify]")
{
    FakeShell shell;
    HWND window = nullptr;
    {
        const juce::ScopedJuceInitialiser_GUI juce;
        notifications::show("PRINT INCOMPLETE", "PRINT INCOMPLETE: 1.71 s missing at bar 9 (a jump in the PPQ)");

        REQUIRE(countOf(NIM_ADD) == 1);
        const ShellCallRecord added = shellCalls.front();
        window = static_cast<HWND>(notifications::windowForTest());
        REQUIRE(window != nullptr);
        CHECK(added.data.hWnd == window);
        // A message-only window: found among HWND_MESSAGE's children by its class, never on screen, never focused.
        wchar_t className[256] = {};
        REQUIRE(GetClassNameW(window, className, 256) > 0);
        CHECK(FindWindowExW(HWND_MESSAGE, nullptr, className, nullptr) == window);
        CHECK(GetAncestor(window, GA_PARENT) != GetDesktopWindow());
        CHECK_FALSE(IsWindowVisible(window));
        CHECK((added.data.uFlags & NIF_INFO) != 0);
        CHECK((added.data.uFlags & NIF_MESSAGE) != 0);
        CHECK(added.data.uCallbackMessage == notifications::callbackMessageForTest());
        CHECK(std::wstring(added.data.szInfoTitle) == L"Spool Deck: PRINT INCOMPLETE");
        CHECK(std::wstring(added.data.szInfo) == L"PRINT INCOMPLETE: 1.71 s missing at bar 9 (a jump in the PPQ)");
        CHECK((added.data.dwInfoFlags & NIIF_WARNING) != 0);
        CHECK((added.data.dwInfoFlags & NIIF_NOSOUND) != 0);
        CHECK(countOf(NIM_SETVERSION) == 1);
        CHECK(notifications::iconsShownForTest() == 1);

        // Windows says the balloon timed out: the icon goes (NOTIFYICON_VERSION_4: the event and the icon's ID in lParam).
        SendMessageW(window, notifications::callbackMessageForTest(), 0, MAKELPARAM(NIN_BALLOONTIMEOUT, added.data.uID));
        REQUIRE(countOf(NIM_DELETE) == 1);
        CHECK(shellCalls.back().data.uID == added.data.uID);
        CHECK(shellCalls.back().data.hWnd == window);
        CHECK(notifications::iconsShownForTest() == 0);

        // A click on it, too.
        notifications::show("PRINT INCOMPLETE", "second");
        const UINT second = shellCalls[shellCalls.size() - 2].data.uID;
        CHECK(second != added.data.uID);
        SendMessageW(window, notifications::callbackMessageForTest(), 0, MAKELPARAM(NIN_BALLOONUSERCLICK, second));
        CHECK(countOf(NIM_DELETE) == 2);

        // If Windows never says, the icon goes after the time limit, as the host's message loop runs.
        notifications::setRemoveAfterForTest(60);
        notifications::show("PRINT INCOMPLETE", "third");
        CHECK(notifications::iconsShownForTest() == 1);
        pumpMessages(400);
        CHECK(countOf(NIM_DELETE) == 3);
        CHECK(notifications::iconsShownForTest() == 0);

        // A long text is cut to the shell's field, with an ellipsis.
        notifications::setRemoveAfterForTest(0);
        notifications::show("PRINT INCOMPLETE", juce::String::repeatedString("x", 400));
        const std::wstring info = shellCalls[shellCalls.size() - 2].data.szInfo;
        CHECK(info.size() == 255);
        INFO("last character " << static_cast<int>(info.back()));
        CHECK(info.back() == static_cast<wchar_t>(0x2026));
        CHECK(notifications::iconsShownForTest() == 1);
        CHECK(IsWindow(window));
    }
    // JUCE's shutdown (the last plugin instance going): the icon still shown is removed and the window destroyed, so
    // nothing of the module's outlives it.
    CHECK(countOf(NIM_DELETE) == 4);
    CHECK_FALSE(IsWindow(window));
    CHECK(notifications::windowForTest() == nullptr);
}

TEST_CASE("notifications: from a thread other than the message thread the text is only logged", "[deck][notify]")
{
    FakeShell shell;
    const juce::ScopedJuceInitialiser_GUI juce;
    std::thread other([] { notifications::show("PRINT INCOMPLETE", "from a worker"); });
    other.join();
    CHECK(shellCalls.empty());
}

#elif SPOOL_TEST_FEATURES
TEST_CASE("notifications: shown from a hidden message-only window and removed after display", "[deck][notify]")
{
    SKIP("Windows notifications (Shell_NotifyIcon): not on macOS, where a notification is a log line for now");
}

TEST_CASE("notifications: from a thread other than the message thread the text is only logged", "[deck][notify]")
{
    SKIP("Windows notifications (Shell_NotifyIcon): not on macOS, where a notification is a log line for now");
}
#endif

#if SPOOL_TEST_FEATURES
TEST_CASE("notifications: the Deck raises PRINT INCOMPLETE after an export whose print is incomplete", "[deck][notify][export]")
{
    // An armed MASTER render, found at once (process() on the message thread), with a jump in the PPQ: the length check
    // finds frames missing, and the processor's timer raises the notification (6.8.3 step 6, 8.8).
    using namespace spool::deck;
    using namespace spool::test::deck;
    constexpr double kFs = 48000.0;
    constexpr int kBlock = 480;

#if defined(_WIN32)
    FakeShell shell;
#else
    // The notification is the log line "notification: PRINT INCOMPLETE: ...".
    LogFolder logs("notify-incomplete-logs");
#endif
    const juce::ScopedJuceInitialiser_GUI juce;
    const juce::File work = freshDirectory("notify-incomplete");
    const juce::File settings = work.getChildFile("settings.json");
    REQUIRE(settings.replaceWithText(R"({"printFormat":"float32"})"));
    spool::test::deck::setTestEnvironment("SPOOL_TEST_SETTINGS", settings.getFullPathName());

    struct Head final : juce::AudioPlayHead
    {
        bool playing = false;
        double ppq = 0.0;
        juce::Optional<PositionInfo> getPosition() const override
        {
            PositionInfo info;
            info.setIsPlaying(playing);
            info.setPpqPosition(ppq);
            info.setBpm(140.0);
            return info;
        }
    } head;

    {
        Processor p;
        p.setPlayHead(&head);
        p.prepareToPlay(kFs, kBlock);
        juce::DynamicObject::Ptr patch = new juce::DynamicObject();
        patch->setProperty("printArmed", true);
        patch->setProperty("printFolder", work.getChildFile("prints").getFullPathName());
        patch->setProperty("projectName", "beat");
        REQUIRE(p.applySettings(juce::var(patch.get())));
        p.setSpeedCents(spool::units::centsFromRatio(15.0 / 14.0));

        head.playing = true;
        juce::AudioBuffer<float> buffer(2, kBlock);
        juce::MidiBuffer midi;
        const int blocks = static_cast<int>(12.0 * kFs / kBlock);
        for (int i = 0; i < blocks; ++i)
        {
            for (int c = 0; c < 2; ++c)
                for (int n = 0; n < kBlock; ++n)
                    buffer.setSample(c, n, 0.25f * std::sin(0.013f * static_cast<float>(i * kBlock + n)));
            {
                const juce::ScopedLock lock(p.getCallbackLock());
                p.processBlock(buffer, midi);
            }
            head.ppq += kBlock * 140.0 / 60.0 / kFs;
            if (i == blocks / 2)
                head.ppq += 4.0;  // a bar is missing
        }
        p.releaseResources();  // the render ends: the capture is finalised

        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        while (p.printService().exportResult().status != PrintService::ExportResult::Status::Incomplete
               && std::chrono::steady_clock::now() < until)
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        REQUIRE(p.printService().exportResult().status == PrintService::ExportResult::Status::Incomplete);
#if defined(_WIN32)
        CHECK(shellCalls.empty());
#endif
        p.runTimerForTest();
    }
    spool::test::deck::setTestEnvironment("SPOOL_TEST_SETTINGS", {});

#if !defined(_WIN32)
    juce::String logged;
    for (const auto& file : filesIn(logs.folder))
        logged << file.loadFileAsString();
    CHECK(logged.contains("notification: PRINT INCOMPLETE: "));
    CHECK(logged.fromFirstOccurrenceOf("notification: PRINT INCOMPLETE: ", false, false).upToFirstOccurrenceOf("\n", false, false)
              .contains("missing at bar"));
#else
    REQUIRE(countOf(NIM_ADD) == 1);
    const auto& added = *std::find_if(shellCalls.begin(), shellCalls.end(), [](const auto& c) { return c.message == NIM_ADD; });
    CHECK(std::wstring(added.data.szInfoTitle) == L"Spool Deck: PRINT INCOMPLETE");
    CHECK(std::wstring(added.data.szInfo).find(L"missing at bar") != std::wstring::npos);
#endif
}
#endif
