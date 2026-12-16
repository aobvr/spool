// The settings store (T1.08; DESIGN 6.11 "Files", 11.3): settings.json is written to a temporary file and moved
// over the original, under the named mutex Local\Spool.Settings, re-reading and merging first. These tests use
// their own file and their own mutex name, so the user's settings and any running Spool are never touched; one
// test checks the real names without opening them. On macOS the mutex is a lock file the store takes with flock,
// and "a file another program holds" is a file this user may not read (POSIX has no sharing modes).

#include "deck_test_support.h"

#include "common/SettingsStore.h"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include <atomic>
#include <chrono>
#include <thread>
#include <vector>

#if !defined(_WIN32)
#include <sys/stat.h>
#endif

using spool::common::SettingsStore;
using namespace spool::test::deck;

namespace
{
    juce::String testMutex(const char* name)
    {
        return juce::String("Local\\Spool.Settings.test-") + juce::String((int) GetCurrentProcessId()) + "-" + name;
    }
}

TEST_CASE("Settings store: the real file and mutex names", "[settings]")
{
    const juce::File file = SettingsStore::defaultFile();
    CHECK(file.getFileName() == "settings.json");
    CHECK(file.getParentDirectory().getFileName() == "Spool");
#if JUCE_MAC
    // ~/Library/Application Support/Spool/settings.json: JUCE's user application data folder is ~/Library there.
    CHECK(file.getParentDirectory().getParentDirectory()
          == juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory).getChildFile("Application Support"));
#else
    CHECK(file.getParentDirectory().getParentDirectory()
          == juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory));
#endif
    CHECK(juce::String(SettingsStore::kMutexName) == "Local\\Spool.Settings");
}

TEST_CASE("Settings store: constructing and reading write nothing", "[settings]")
{
    const juce::File dir = freshDirectory("settings-nothing");
    const juce::File file = dir.getChildFile("Spool").getChildFile("settings.json");
    {
        SettingsStore store(file, testMutex("nothing"));
        CHECK(store.read().getDynamicObject() != nullptr);
        CHECK(store.get("printFormat").isVoid());
    }
    CHECK(filesIn(dir).empty());
    CHECK_FALSE(dir.getChildFile("Spool").exists());
}

TEST_CASE("Settings store: a change is written whole, with nothing left beside it", "[settings]")
{
    const juce::File dir = freshDirectory("settings-write");
    const juce::File file = dir.getChildFile("Spool").getChildFile("settings.json");
    SettingsStore store(file, testMutex("write"));
    REQUIRE(store.set("printFormat", "int24"));
    REQUIRE(store.set("printOvers", "trim"));
    CHECK(store.get("printFormat").toString() == "int24");
    CHECK(store.get("printOvers").toString() == "trim");

    juce::var parsed;
    REQUIRE(juce::JSON::parse(file.loadFileAsString(), parsed).wasOk());
    CHECK(parsed.getProperty("printFormat", {}).toString() == "int24");
    CHECK(filesIn(file.getParentDirectory()).size() == 1);

    REQUIRE(store.remove("printOvers"));
    CHECK(store.get("printOvers").isVoid());
    CHECK(store.get("printFormat").toString() == "int24");
}

TEST_CASE("Settings store: instances merge, so another writer's keys survive", "[settings]")
{
    const juce::File dir = freshDirectory("settings-merge");
    const juce::File file = dir.getChildFile("settings.json");
    SettingsStore a(file, testMutex("merge"));
    SettingsStore b(file, testMutex("merge"));
    REQUIRE(a.set("printFormat", "float32"));
    REQUIRE(b.set("printFolder", "D:\\Prints"));

    // Another program edits the file in between: its key is kept too.
    juce::var outside = juce::JSON::parse(file.loadFileAsString());
    outside.getDynamicObject()->setProperty("recentPlugins", juce::Array<juce::var>{"Serum 2"});
    REQUIRE(file.replaceWithText(juce::JSON::toString(outside)));
    REQUIRE(a.set("printOvers", "float"));

    const juce::var all = b.read();
    CHECK(all.getProperty("printFormat", {}).toString() == "float32");
    CHECK(all.getProperty("printFolder", {}).toString() == "D:\\Prints");
    CHECK(all.getProperty("printOvers", {}).toString() == "float");
    CHECK(all.getProperty("recentPlugins", {}).size() == 1);
}

TEST_CASE("Settings store: a change waits for the mutex, and gives up after its timeout", "[settings]")
{
    const juce::File dir = freshDirectory("settings-mutex");
    const juce::File file = dir.getChildFile("settings.json");
    const juce::String name = testMutex("held");
    SettingsStore store(file, name);
    REQUIRE(store.set("printFormat", "int24"));

    // Another instance holds the mutex (here a thread with its own handle, which a mutex treats the same).
    std::atomic<bool> held{false};
    std::atomic<bool> release{false};
#if defined(_WIN32)
    std::thread holder([&] {
        const HANDLE m = CreateMutexW(nullptr, FALSE, name.toWideCharPointer());
        WaitForSingleObject(m, INFINITE);
        held = true;
        while (!release)
            Sleep(1);
        ReleaseMutex(m);
        CloseHandle(m);
    });
#else
    // On macOS another store holds the lock: its change waits inside the lock until it is let go. Its own open file,
    // so the lock excludes this one as another process's would.
    std::thread holder([&] {
        SettingsStore other(file, name);
        other.setLockTimeoutMs(-1);
        other.update([&](juce::DynamicObject&) {
            held = true;
            while (!release)
                Sleep(1);
        });
    });
#endif
    while (!held)
        Sleep(1);

    store.setLockTimeoutMs(200);
    const auto start = std::chrono::steady_clock::now();
    CHECK_FALSE(store.set("printFormat", "float32"));
    CHECK(std::chrono::steady_clock::now() - start >= std::chrono::milliseconds(190));
    CHECK(store.lastError().contains("held by another Spool instance"));

    // With time to wait, the change goes through once the holder lets go.
    store.setLockTimeoutMs(10000);
    std::thread releaser([&] {
        Sleep(150);
        release = true;
    });
    const auto waited = std::chrono::steady_clock::now();
    CHECK(store.set("printFormat", "float32"));
    CHECK(std::chrono::steady_clock::now() - waited >= std::chrono::milliseconds(100));
    releaser.join();
    holder.join();
    CHECK(store.get("printFormat").toString() == "float32");
}

TEST_CASE("Settings store: an unreadable file is moved aside, not lost", "[settings]")
{
    const juce::File dir = freshDirectory("settings-unreadable");
    const juce::File file = dir.getChildFile("settings.json");
    REQUIRE(file.replaceWithText("{ this is not JSON"));
    SettingsStore store(file, testMutex("unreadable"));
    CHECK(store.get("printFormat").isVoid());
    REQUIRE(store.set("printFormat", "int24"));
    CHECK(store.get("printFormat").toString() == "int24");
    CHECK(dir.getChildFile("settings.json.unreadable").loadFileAsString() == "{ this is not JSON");

    // A byte-order mark from an editor is read through.
    const char withBom[] = "\xEF\xBB\xBF{\"printFolder\": \"E:\\\\Prints\"}";
    REQUIRE(file.replaceWithData(withBom, sizeof(withBom) - 1));
    CHECK(store.get("printFolder").toString() == "E:\\Prints");
}

TEST_CASE("Settings store: a file another program holds is not replaced", "[settings]")
{
    const juce::File dir = freshDirectory("settings-held");
    const juce::File file = dir.getChildFile("settings.json");
    SettingsStore store(file, testMutex("held-file"));
    REQUIRE(store.set("printFormat", "int24"));
    const juce::String before = file.loadFileAsString();

#if defined(_WIN32)
    // Opened with no sharing at all: the store can neither read it nor move a new one over it.
    const HANDLE h = CreateFileW(file.getFullPathName().toWideCharPointer(), GENERIC_READ, 0, nullptr, OPEN_EXISTING,
                                 FILE_ATTRIBUTE_NORMAL, nullptr);
    REQUIRE(h != INVALID_HANDLE_VALUE);
    CHECK_FALSE(store.set("printOvers", "trim"));
    CHECK(store.lastError().contains("could not open"));
    CloseHandle(h);
#else
    // POSIX has no sharing modes: the store cannot read a file without read permission, so it must not replace it.
    REQUIRE(chmod(file.getFullPathName().toRawUTF8(), 0) == 0);
    CHECK_FALSE(store.set("printOvers", "trim"));
    CHECK(store.lastError().contains("could not open"));
    REQUIRE(chmod(file.getFullPathName().toRawUTF8(), 0644) == 0);
#endif

    CHECK(file.loadFileAsString() == before);
    CHECK(store.get("printFormat").toString() == "int24");
    CHECK(filesIn(dir).size() == 1);
}

TEST_CASE("Settings store: writers and readers at once never see a torn file", "[settings]")
{
    const juce::File dir = freshDirectory("settings-race");
    const juce::File file = dir.getChildFile("settings.json");
    const juce::String name = testMutex("race");

    std::atomic<bool> writing{true};
    std::atomic<int> torn{0};
    std::atomic<int> reads{0};
    std::thread reader([&] {
        SettingsStore store(file, name);
        while (writing)
        {
            if (store.read().getDynamicObject() == nullptr)
                ++torn;
            // A reader outside the mutex, as another program would read: the file is old or new, never half.
            const juce::String text = file.loadFileAsString();
            if (text.isNotEmpty() && juce::JSON::parse(text).getDynamicObject() == nullptr)
                ++torn;
            ++reads;
        }
    });
    std::vector<std::thread> writers;
    std::atomic<int> failed{0};
    for (int w = 0; w < 4; ++w)
        writers.emplace_back([&, w] {
            SettingsStore store(file, name);
            for (int i = 0; i < 40; ++i)
                if (!store.set(juce::Identifier("writer" + juce::String(w)), i))
                    ++failed;
        });
    for (auto& t : writers)
        t.join();
    writing = false;
    reader.join();

    CHECK(failed == 0);
    CHECK(torn == 0);
    CHECK(reads > 0);
    SettingsStore store(file, name);
    const juce::var all = store.read();
    for (int w = 0; w < 4; ++w)
        CHECK(static_cast<int>(all.getProperty(juce::Identifier("writer" + juce::String(w)), -1)) == 39);
    CHECK(filesIn(dir).size() == 1);
}
