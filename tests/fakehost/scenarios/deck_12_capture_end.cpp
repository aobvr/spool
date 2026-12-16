// DESIGN 13.4 #12 (PLAN T3.05): capture end and lifetime.
// Pass: a 3 s pause in offline calls does not end the capture; a forced length mismatch gives PRINT INCOMPLETE; the Deck
// destroyed 10 ms after a render and during a file print leaves complete prints and joined threads; the Spool module
// unloaded with the process kept alive for 10 s (nothing of it runs on).
//
// "Complete" (decided 2026-12-11): the destroyed Deck finishes the print being written, then joins its threads, so no
// .partial.wav is left. A pause provisionally finalises the print after 2 s (6.8.3 step 6), and the print is written
// again, longer, when the render goes on. The length check compares each playing block's PPQ with the one before it:
// a transport that jumps a bar during the render leaves the print a bar short, PRINT INCOMPLETE, with a notification.

#include "deck_export_support.h"

#if defined(_WIN32)
#include <tlhelp32.h>
#else
#include <mach/mach.h>
#endif

#include <format>
#include <thread>

using namespace deckscenario;

namespace
{
    constexpr std::int64_t kHead = 4800;
    const double kCents = 1200.0 * std::log2(150.0 / 140.0);
    constexpr double kRate = 15.0 / 14.0;

#if !defined(_WIN32)
    // macOS: what is checked is the module's own threads, not a count of all of them. The task's threads include
    // libdispatch's pool, which grows and shrinks by itself: a pool thread that went away during the wait could hide a
    // Deck thread that stayed. Every thread the module starts carries a name it gave it, "Spool ..." for the Deck's own
    // (spool_core's ring worker names itself on macOS for this) and "JUCE v..." for JUCE's inside the module; the fake
    // host starts none of either. A thread is known by its 64-bit id, which the kernel never gives to another thread,
    // so a thread that was there before (the main thread, which JUCE may name) is never taken for a new one.
    struct TaskThread
    {
        std::uint64_t id = 0;
        std::string name;
    };

    // Every thread of this process now, with its name ("" for none).
    std::vector<TaskThread> taskThreads()
    {
        std::vector<TaskThread> found;
        thread_act_array_t threads = nullptr;
        mach_msg_type_number_t count = 0;
        if (task_threads(mach_task_self(), &threads, &count) != KERN_SUCCESS)
            return found;
        for (mach_msg_type_number_t i = 0; i < count; ++i)
        {
            thread_identifier_info_data_t identity{};
            mach_msg_type_number_t identityCount = THREAD_IDENTIFIER_INFO_COUNT;
            thread_extended_info_data_t extended{};
            mach_msg_type_number_t extendedCount = THREAD_EXTENDED_INFO_COUNT;
            if (thread_info(threads[i], THREAD_IDENTIFIER_INFO, reinterpret_cast<thread_info_t>(&identity), &identityCount)
                    == KERN_SUCCESS
                && thread_info(threads[i], THREAD_EXTENDED_INFO, reinterpret_cast<thread_info_t>(&extended), &extendedCount)
                       == KERN_SUCCESS)
                found.push_back({identity.thread_id, std::string(extended.pth_name, strnlen(extended.pth_name, sizeof(extended.pth_name)))});
            mach_port_deallocate(mach_task_self(), threads[i]);
        }
        vm_deallocate(mach_task_self(), reinterpret_cast<vm_address_t>(threads), count * sizeof(thread_act_t));
        return found;
    }

    // The names of the module's threads there are now that were not there in `before` (taskThreads()).
    std::vector<std::string> moduleThreadsSince(const std::vector<TaskThread>& before)
    {
        std::vector<std::string> started;
        for (const TaskThread& t : taskThreads())
        {
            const bool module = t.name.starts_with("Spool ") || t.name.starts_with("JUCE v");
            const bool wasThere = std::any_of(before.begin(), before.end(), [&t](const TaskThread& b) { return b.id == t.id; });
            if (module && !wasThere)
                started.push_back(t.name);
        }
        return started;
    }

    bool contains(const std::vector<std::string>& names, const std::string& name)
    {
        return std::find(names.begin(), names.end(), name) != names.end();
    }
#else
    // The threads this process has now.
    int processThreads()
    {
        const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
        if (snapshot == INVALID_HANDLE_VALUE)
            return -1;
        THREADENTRY32 entry{};
        entry.dwSize = sizeof(entry);
        int count = 0;
        for (BOOL more = Thread32First(snapshot, &entry); more; more = Thread32Next(snapshot, &entry))
            count += entry.th32OwnerProcessID == GetCurrentProcessId() ? 1 : 0;
        CloseHandle(snapshot);
        return count;
    }

    // Whether a module of this name is loaded in the process.
    bool moduleLoaded(const wchar_t* name)
    {
        return GetModuleHandleW(name) != nullptr;
    }
#endif

    // An armed Deck in TAPE at +119.44 c with its ring, released, ready for a render's offline prepare.
    void armed(FakeHost& host, const Channel& channel, const ExportPlace& place, const std::string& project)
    {
        channel.settings(place.armedSettings(project));
        channel.command(TestCommand::SetSpeedCents, kCents);
        channel.command(TestCommand::SetMode, 1.0);
        REQUIRE(host.prepare({.sampleRate = kFs, .maxBlock = 512}));
        REQUIRE(channel.waitForRing(host));
        REQUIRE(host.release());
    }

    Channels partials(const Partials& p, std::int64_t total)
    {
        Channels out(2, std::vector<float>(static_cast<std::size_t>(total)));
        for (int c = 0; c < 2; ++c)
            for (std::int64_t n = 0; n < total; ++n)
                out[static_cast<std::size_t>(c)][static_cast<std::size_t>(n)] = static_cast<float>(p.at(c, static_cast<double>(n)));
        return out;
    }

    std::size_t partialsIn(const std::vector<std::filesystem::path>& files)
    {
        std::size_t n = 0;
        for (const auto& f : files)
            n += ExportPlace::utf8(f.filename()).find(".partial.wav") != std::string::npos ? 1u : 0u;
        return n;
    }

    // Measured on 2026-12-12: rms -134.9 and -136.6 dB against the exact signal (deck.10.print: -137.6 dB); the worst
    // plus 1 dB, to the tenth above.
    constexpr double kMaxPrintRmsDb = -133.9;
}

TEST_CASE("deck.12", "[fakehost-deck]")
{
    useLogFolder("deck.12");
    const ExportPlace place("deck.12");
    const auto transport = flRender(kHead);

    SECTION("a 3 s pause in offline calls does not end the capture")
    {
        const std::string project = "pause";
        const std::int64_t total = kHead + 15 * 48000;
        const Partials signal = makePartials(static_cast<double>(total), 0.2, 1201, static_cast<double>(kHead) + 4800.0);
        const Channels in = partials(signal, total);
        const std::int64_t first = kHead + 11 * 48000;

        FakeHost host;
        REQUIRE(host.load(scenario::requireBundle("deck")));
        const Channel channel(host);
        armed(host, channel, place, project);
        REQUIRE(presentationLatency(host, static_cast<std::uint32_t>(kHead)));
        REQUIRE(host.prepare({.sampleRate = kFs, .maxBlock = 512, .offline = true}));
        const BlockPlan all = BlockPlan::flLike(transport, total);
        // The first 11 s of the song, cut at a block edge.
        std::int64_t cut = 0;
        for (const auto size : all.audioBlockSizes())
        {
            if (cut >= first)
                break;
            cut += static_cast<std::int64_t>(size);
        }
        const auto before = host.run({.transport = &transport, .blocks = BlockPlan::flLike(transport, cut),
                                      .input = InputSource::buffer(in)});
        INFO(host.report());
        REQUIRE(before.ok());

        // 3 s without a call (a slow plugin elsewhere in the render): the render goes on, and after 2 s the print so far
        // is there, provisionally, complete as a file.
        host.idle(std::chrono::milliseconds(3000));
        DeckStatus s = channel.status();
        CHECK(s.block.rendering == 1);
        CHECK(s.exportStatus == static_cast<int>(spool::deck::ExportPrintStatus::Capturing));
        CHECK(s.exportProvisional == 1);
        CHECK(s.exportFrames == printFrames(cut - kHead, kRate));
        auto files = place.files(project);
        CHECK(files.size() == 2);  // the provisional print and the stream it is written from
        CHECK(partialsIn(files) == 1);

        // The render goes on to its end: the print is written again, whole.
        const auto after = host.run({.transport = &transport, .blocks = BlockPlan::flLike(transport, total - cut),
                                     .input = InputSource::buffer(in), .startSample = cut});
        REQUIRE(after.ok());
        REQUIRE(host.release());
        s = waitForExport(host, channel);
        CHECK(s.exportStatus == static_cast<int>(spool::deck::ExportPrintStatus::Done));
        CHECK(s.exportProvisional == 0);
        CHECK(s.exportSourceFrames == total - kHead);
        CHECK(s.exportFrames == printFrames(total - kHead, kRate));
        files = place.files(project);
        REQUIRE(files.size() == 1);
        const PrintCheck print = againstExact(files[0], signal, kRate, kHead);
        CAPTURE(print.residual.rmsDbRelative());
        CHECK(static_cast<std::int64_t>(print.frames) == s.exportFrames);
        CHECK(print.residual.rmsDbRelative() <= kMaxPrintRmsDb);
        host.idle(std::chrono::milliseconds(100));
        CHECK(logged(host, "provisional print"));
        host.unload();
        CHECK(host.errors().empty());
    }

    SECTION("a forced length mismatch gives PRINT INCOMPLETE")
    {
        // The host's PPQ jumps a bar ahead at bar 9 (the audio of that bar never comes): the print is a bar short.
        const std::string project = "jump";
        const double beat = 60.0 * kFs / 140.0;
        const auto jumped = flRender(kHead).seek(kHead + static_cast<std::int64_t>(std::llround(32.0 * beat)), 36.0);
        const std::int64_t total = kHead + 20 * 48000;
        const Channels in = noise(static_cast<std::size_t>(total), 0.3, 1202);

        FakeHost host;
        REQUIRE(host.load(scenario::requireBundle("deck")));
        const Channel channel(host);
        armed(host, channel, place, project);
        REQUIRE(presentationLatency(host, static_cast<std::uint32_t>(kHead)));
        REQUIRE(host.prepare({.sampleRate = kFs, .maxBlock = 512, .offline = true}));
        const auto run = host.run({.transport = &jumped, .blocks = BlockPlan::flLike(jumped, total), .input = InputSource::buffer(in)});
        INFO(host.report());
        CHECK(run.ok());
        REQUIRE(host.release());
        const DeckStatus s = waitForExport(host, channel);
        CHECK(s.exportStatus == static_cast<int>(spool::deck::ExportPrintStatus::Incomplete));
        CAPTURE(s.exportMissingFrames);
        CHECK(std::abs(s.exportMissingFrames - 82286) <= 1);
        host.idle(std::chrono::milliseconds(200));
        CHECK(logged(host, "PRINT INCOMPLETE: 1.71 s missing at bar 9 (a jump in the PPQ)"));
        CHECK(logged(host, "notification"));
        // The print is there, complete as a file.
        const auto files = place.files(project);
        REQUIRE(files.size() == 1);
        CHECK(spool::testaudio::readWav(files[0]).headerComplete);
        host.unload();
        CHECK(host.errors().empty());
    }

    SECTION("destroyed 10 ms after a render, then the module unloaded with the process alive for 10 s")
    {
        const std::string project = "destroy";
        const std::int64_t total = kHead + 60 * 48000;
        const Partials signal = makePartials(static_cast<double>(total), 0.2, 1203, static_cast<double>(kHead) + 4800.0);
        const Channels in = partials(signal, total);
#if defined(_WIN32)
        const int threadsBefore = processThreads();
#else
        const std::vector<TaskThread> threadsBefore = taskThreads();
#endif
        {
            FakeHost host;
            REQUIRE(host.load(scenario::requireBundle("deck")));
            const Channel channel(host);
            armed(host, channel, place, project);
#if !defined(_WIN32)
            // The module's threads are seen: the Deck's ring worker runs while the Deck exists.
            CAPTURE(moduleThreadsSince(threadsBefore));
            CHECK(contains(moduleThreadsSince(threadsBefore), "Spool ring"));
#endif
            REQUIRE(presentationLatency(host, static_cast<std::uint32_t>(kHead)));
            REQUIRE(host.prepare({.sampleRate = kFs, .maxBlock = 512, .offline = true}));
            const auto run = host.run({.transport = &transport, .blocks = BlockPlan::flLike(transport, total), .input = InputSource::buffer(in)});
            INFO(host.report());
            REQUIRE(run.ok());
            REQUIRE(host.release());
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            host.unload();  // the Deck is destroyed and the module unloaded: the print being written is finished first
            CHECK(host.errors().empty());
        }
        // The print is complete right after the unload: nothing was left to finish later.
        auto files = place.files(project);
        REQUIRE(files.size() == 1);
        CHECK(partialsIn(files) == 0);
        const auto bytes = std::filesystem::file_size(files[0]);
        const PrintCheck print = againstExact(files[0], signal, kRate, kHead);
        CAPTURE(print.residual.rmsDbRelative());
        CHECK(print.headerComplete);
        CHECK(static_cast<std::int64_t>(print.frames) == printFrames(total - kHead, kRate));
        CHECK(print.residual.rmsDbRelative() <= kMaxPrintRmsDb);

        // 10 s with the module gone: no thread of it runs on (one would crash this process), none is left, and the print
        // does not change.
        std::this_thread::sleep_for(std::chrono::seconds(10));
#if defined(_WIN32)
        const int threadsAfter = processThreads();
        CAPTURE(threadsBefore, threadsAfter);
        CHECK(threadsAfter <= threadsBefore);
#else
        const std::vector<std::string> left = moduleThreadsSince(threadsBefore);
        CAPTURE(left);
        CHECK(left.empty());
#endif
        files = place.files(project);
        REQUIRE(files.size() == 1);
        CHECK(std::filesystem::file_size(files[0]) == bytes);
    }

    SECTION("destroyed during a file print")
    {
        // The development builds' file-print hook (deck.13's): a 3:00 source printed at 15/14 from prepareToPlay.
        const auto dir = place.dir / "file print";
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
        std::filesystem::create_directories(dir);
        const auto source = dir / "export 3m00.wav";
        {
            spool::testaudio::Audio audio;
            audio.sampleRate = kFs;
            const Channels x = noise(180 * 48000, 0.25, 1204);
            for (const auto& c : x)
                audio.channels.emplace_back(c.begin(), c.end());
            spool::testaudio::writeWav(source, audio, spool::testaudio::SampleFormat::Float32);
        }
        const auto request = dir / "request.txt";
        const auto prints = dir / "prints";
        {
            std::ofstream out(request, std::ios::binary);
            out << "source=" << ExportPlace::utf8(source) << "\nfolder=" << ExportPlace::utf8(prints)
                << "\nproject=file\nsourceBpm=140\nformat=float32\novers=trim\n"
                << std::format("speeds={},{}", kCents, -kCents) << "\nresult=" << ExportPlace::utf8(dir / "result.txt") << "\n";
        }
        REQUIRE(scenario::setEnvironment("SPOOL_TEST_PRINT", request));
#if defined(_WIN32)
        const int threadsBefore = processThreads();
#else
        const std::vector<TaskThread> threadsBefore = taskThreads();
#endif
        {
            FakeHost host;
            REQUIRE(host.load(scenario::requireBundle("deck")));
            REQUIRE(host.prepare({}));
            // Wait until the first speed is being written (its partial is there), then destroy the Deck.
            bool writing = false;
            for (int i = 0; i < 2000 && !writing; ++i)
            {
                host.idle(std::chrono::milliseconds(5));
                std::error_code e;
                for (const auto& entry : std::filesystem::directory_iterator(prints / "file", e))
                    writing = writing || ExportPlace::utf8(entry.path().filename()).find(".partial.wav") != std::string::npos;
            }
            scenario::setEnvironment("SPOOL_TEST_PRINT", std::nullopt);
            REQUIRE(writing);
#if !defined(_WIN32)
            // The print thread, which JUCE names (on macOS through NSThread), is seen while it writes.
            CAPTURE(moduleThreadsSince(threadsBefore));
            CHECK(contains(moduleThreadsSince(threadsBefore), "Spool print"));
#endif
            REQUIRE(host.release());
            host.unload();
            CHECK(host.errors().empty());
        }
        // The print being written was finished; the second speed never started; no partial is left.
        std::vector<std::filesystem::path> files;
        for (const auto& entry : std::filesystem::directory_iterator(prints / "file"))
            files.push_back(entry.path());
        REQUIRE(files.size() == 1);
        CHECK(partialsIn(files) == 0);
        CHECK(ExportPlace::utf8(files[0].filename()).find("[140-150bpm +119c]") != std::string::npos);
        const auto wav = spool::testaudio::readWav(files[0]);
        CHECK(wav.headerComplete);
        CHECK(wav.audio.frames() == 8064000u);
        std::this_thread::sleep_for(std::chrono::seconds(2));
#if defined(_WIN32)
        CHECK(processThreads() <= threadsBefore);
#else
        CAPTURE(moduleThreadsSince(threadsBefore));
        CHECK(moduleThreadsSince(threadsBefore).empty());
#endif
        CHECK_FALSE(std::filesystem::exists(dir / "result.txt"));  // the hook's last job was dropped with the Deck
    }

#if defined(_WIN32)
    CHECK_FALSE(moduleLoaded(L"Spool Deck (dev).vst3"));
#else
    // dyld never unloads an image that holds Objective-C classes, which every JUCE plugin does, so on macOS the module
    // stays mapped after the host lets it go; what is checked above (no thread of it runs on) is what matters.
    WARN("macOS keeps a JUCE plugin's module mapped after it is released (dyld does not unload Objective-C images); "
         "its unload is checked on Windows only");
#endif
}
