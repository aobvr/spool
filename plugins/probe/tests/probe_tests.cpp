// Unit tests of the probe's JUCE-free support code (plugins/probe/support): the lock-free queues,
// the click grid and detector, and the writer's log and capture files. Label "probe".

#include <catch2/catch_test_macros.hpp>

#include "support/Clicks.h"
#include "support/EventQueue.h"
#include "support/ProbeEvent.h"
#include "support/ProbeWriter.h"

#include <atomic>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <thread>
#include <vector>

using namespace spool::probe;

namespace
{
    std::filesystem::path freshDirectory (const char* name)
    {
        const auto dir = std::filesystem::path (SPOOL_PROBE_TEST_DIR) / name;
        std::error_code ec;
        std::filesystem::remove_all (dir, ec);
        std::filesystem::create_directories (dir, ec);
        return dir;
    }

    std::vector<std::filesystem::path> filesWithExtension (const std::filesystem::path& dir, const char* extension)
    {
        std::vector<std::filesystem::path> found;

        for (const auto& entry : std::filesystem::directory_iterator (dir))
            if (entry.path().extension() == extension)
                found.push_back (entry.path());

        return found;
    }

    std::vector<std::string> readLines (const std::filesystem::path& path)
    {
        std::vector<std::string> lines;
        std::ifstream in (path);

        for (std::string line; std::getline (in, line);)
            lines.push_back (line);

        return lines;
    }

    int countLines (const std::vector<std::string>& lines, const std::string& needle)
    {
        int count = 0;

        for (const auto& line : lines)
            if (line.find (needle) != std::string::npos)
                ++count;

        return count;
    }

    // The index of the first line containing needle, or -1.
    int firstLine (const std::vector<std::string>& lines, const std::string& needle)
    {
        for (std::size_t i = 0; i < lines.size(); ++i)
            if (lines[i].find (needle) != std::string::npos)
                return (int) i;

        return -1;
    }

    ProbeIdentity testIdentity()
    {
        ProbeIdentity identity;
        identity.isInstrument = false;
        identity.instance = 7;
        identity.pluginName = "Spool Probe Effect (test)";
        identity.pluginVersion = "0.1.0";
        identity.juceVersion = "test";
        identity.hostDescription = "unit test";
        identity.params.push_back ({ "latency", "Latency", 12345u, 9 });
        return identity;
    }

    Event blockEvent (std::uint32_t tid, std::int64_t sample, int n, std::uint32_t snrSeq = 0)
    {
        auto e = makeEvent (EventType::block, false);
        e.tid = tid;
        e.u.block.sample = sample;
        e.u.block.numSamples = n;
        e.u.block.snrSeq = snrSeq;
        e.u.block.flags = flagHasPosition | flagPlaying | flagBpmValid | flagPpqValid;
        e.u.block.bpm = 140.0;
        e.u.block.ppq = 1.25;
        return e;
    }

    Event nonRealtimeEvent (std::uint32_t tid, std::uint32_t seq, bool value, bool previous)
    {
        auto e = makeEvent (EventType::nonRealtime, false);
        e.tid = tid;
        e.u.nonRealtime.seq = seq;
        e.u.nonRealtime.value = value ? 1 : 0;
        e.u.nonRealtime.previous = previous ? 1 : 0;
        return e;
    }
}

TEST_CASE ("event queue keeps order and reports full", "[probe]")
{
    EventQueue<int> queue (8);
    REQUIRE (queue.capacity() == 8);

    for (int i = 0; i < 8; ++i)
        REQUIRE (queue.push (i));

    REQUIRE_FALSE (queue.push (99));

    int value = -1;

    for (int i = 0; i < 8; ++i)
    {
        REQUIRE (queue.pop (value));
        REQUIRE (value == i);
    }

    REQUIRE_FALSE (queue.pop (value));

    // It wraps around many times.
    for (int i = 0; i < 1000; ++i)
    {
        REQUIRE (queue.push (i));
        REQUIRE (queue.pop (value));
        REQUIRE (value == i);
    }
}

TEST_CASE ("event queue with four producers loses nothing and keeps each producer's order", "[probe]")
{
    struct Item
    {
        int producer;
        int index;
    };

    EventQueue<Item> queue (1024);
    constexpr int producers = 4;
    constexpr int perProducer = 50000;
    std::atomic<int> started { 0 };
    std::vector<std::thread> threads;

    for (int p = 0; p < producers; ++p)
    {
        threads.emplace_back ([&, p]
        {
            ++started;

            while (started.load() < producers)
                std::this_thread::yield();

            for (int i = 0; i < perProducer; ++i)
                while (! queue.push ({ p, i }))
                    std::this_thread::yield();
        });
    }

    std::vector<int> next (producers, 0);
    int received = 0;
    Item item {};

    while (received < producers * perProducer)
    {
        if (queue.pop (item))
        {
            REQUIRE (item.index == next[(size_t) item.producer]);
            ++next[(size_t) item.producer];
            ++received;
        }
        else
        {
            std::this_thread::yield();
        }
    }

    for (auto& t : threads)
        t.join();

    for (const auto n : next)
        REQUIRE (n == perProducer);
}

TEST_CASE ("audio fifo writes whole blocks or nothing", "[probe]")
{
    AudioFifo fifo (16);
    const float values[12] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12 };

    REQUIRE (fifo.push (values, 12));
    REQUIRE_FALSE (fifo.push (values, 8)); // 4 free
    REQUIRE (fifo.available() == 12);

    float out[16] {};
    REQUIRE (fifo.pop (out, 5) == 5);
    REQUIRE (out[4] == 5.0f);
    REQUIRE (fifo.pushWith (8, [] (std::size_t i) { return 100.0f + (float) i; }));
    REQUIRE (fifo.pop (out, 16) == 15);
    REQUIRE (out[0] == 6.0f);
    REQUIRE (out[6] == 12.0f);
    REQUIRE (out[7] == 100.0f);
    REQUIRE (out[14] == 107.0f);
}

TEST_CASE ("click grid puts one click on the first sample at or after each line", "[probe]")
{
    constexpr double rate = 48000.0;
    constexpr double bpm = 140.0;
    const auto perSample = bpm / (60.0 * rate);
    const auto samplesPerBeat = 60.0 * rate / bpm; // 20571.43

    ClickGrid grid;
    std::vector<std::int64_t> clicks;
    std::int64_t position = 0;
    const int sizes[] = { 214, 1, 0, 512, 37, 214, 213, 1024, 5 };

    for (int b = 0; position < (std::int64_t) (16.5 * samplesPerBeat); ++b)
    {
        const auto n = sizes[b % 9];
        const auto ppq = (double) position * perSample;
        grid.process (ppq, bpm, rate, n, 1.0, 0.0, [&] (int offset, double) { clicks.push_back (position + offset); });
        position += n;
    }

    REQUIRE (clicks.size() == 17); // beats 0 .. 16

    for (std::size_t k = 0; k < clicks.size(); ++k)
        REQUIRE (clicks[k] == (std::int64_t) std::ceil ((double) k * samplesPerBeat - 1.0e-6));
}

TEST_CASE ("click grid skips a line already clicked when the PPQ jitters back, and restarts on a wrap", "[probe]")
{
    constexpr double rate = 48000.0;
    constexpr double bpm = 120.0; // 24000 samples per beat
    ClickGrid grid;
    std::vector<double> lines;
    const auto record = [&] (int, double line) { lines.push_back (line); };

    grid.process (0.98, bpm, rate, 1200, 1.0, 0.0, record);      // 0.98 .. 1.03: line 1
    grid.process (0.999, bpm, rate, 1200, 1.0, 0.0, record);     // jitter back: line 1 again, skipped
    REQUIRE (lines.size() == 1);

    grid.process (0.0, bpm, rate, 1200, 1.0, 0.0, record);       // a wrap to 0: line 0 is clicked
    REQUIRE (lines.size() == 2);
    REQUIRE (lines[1] == 0.0);

    // Bars of 3/4 from a bar origin of 1.5.
    lines.clear();
    grid.reset();
    grid.process (4.4, bpm, rate, 24000, 3.0, 1.5, record);      // 4.4 .. 5.4: the bar line at 4.5
    REQUIRE (lines.size() == 1);
    REQUIRE (lines[0] == 4.5);
}

TEST_CASE ("click detector finds impulses across block edges with their neighbours", "[probe]")
{
    ClickDetector detector;
    std::vector<ClickPayload> found;
    const auto emit = [&] (const ClickPayload& c) { found.push_back (c); };

    std::vector<float> signal (4000, 0.0f);
    signal[100] = 0.5f;                       // a whole-sample impulse
    signal[1999] = 0.2f;                      // an interpolated one, peak at 2000, across a block edge
    signal[2000] = 0.4f;
    signal[2001] = 0.2f;
    signal[2100] = 0.45f;                     // inside the refractory period: ignored
    signal[3000] = -0.6f;                     // negative

    ClickDetector::Context context;
    std::int64_t start = 0;

    for (const int n : { 1000, 1000, 1, 999, 1000 })
    {
        context.blockSample = start;
        context.ppq = (double) start;
        detector.process (signal.data() + start, n, start, context, emit);
        start += n;
    }

    REQUIRE (found.size() == 3);

    REQUIRE (found[0].sample == 100);
    REQUIRE (found[0].peak == 0.5f);
    REQUIRE (found[0].before == 0.0f);
    REQUIRE (found[0].after == 0.0f);
    REQUIRE (found[0].blockSample == 0);

    REQUIRE (found[1].sample == 2000);
    REQUIRE (found[1].before == 0.2f);
    REQUIRE (found[1].after == 0.2f);
    REQUIRE (found[1].blockSample == 2000); // the block of the peak, not of the first sample over the threshold

    REQUIRE (found[2].sample == 3000);
    REQUIRE (found[2].peak == -0.6f);
}

TEST_CASE ("click detector waits for the neighbour when the window closes on its peak", "[probe]")
{
    // Window 2 from sample 1: the larger samples at 2 and 3 move the peak, and the window ends on
    // sample 3, the peak itself, so the click waits for sample 4.
    ClickDetector detector;
    detector.window = 2;
    std::vector<ClickPayload> found;
    std::vector<float> signal { 0.0f, 0.3f, 0.35f, 0.4f, 0.1f, 0.0f, 0.0f };
    ClickDetector::Context context;
    detector.process (signal.data(), (int) signal.size(), 0, context, [&] (const ClickPayload& c) { found.push_back (c); });

    REQUIRE (found.size() == 1);
    REQUIRE (found[0].sample == 3);
    REQUIRE (found[0].before == 0.35f);
    REQUIRE (found[0].after == 0.1f);
}

TEST_CASE ("writer formats numbers and strings as JSON", "[probe]")
{
    std::string s;
    ProbeWriter::appendJsonString (s, "a \"b\" \\ c\n\x01");
    REQUIRE (s == "\"a \\\"b\\\" \\\\ c\\n\\u0001\"");

    s.clear();
    ProbeWriter::appendNumber (s, 0.1);
    REQUIRE (s == "0.1");

    s.clear();
    ProbeWriter::appendNumber (s, std::numeric_limits<double>::infinity());
    REQUIRE (s == "\"inf\"");

    s.clear();
    ProbeWriter::appendNumber (s, 12.345678901234567);
    REQUIRE (std::stod (s) == 12.345678901234567); // shortest round-trip text
}

TEST_CASE ("writer creates no file for an instance that is only constructed", "[probe]")
{
    const auto dir = freshDirectory ("scan-only");

    {
        ProbeWriter writer (testIdentity(), dir);
        writer.push (makeEvent (EventType::construct, true));
        writer.push (makeEvent (EventType::destruct, true));
    }

    REQUIRE (filesWithExtension (dir, ".jsonl").empty());
}

TEST_CASE ("writer drops JUCE's per-block setNonRealtime calls and keeps setupProcessing and switches", "[probe]")
{
    const auto dir = freshDirectory ("nonrealtime");

    {
        ProbeWriter writer (testIdentity(), dir);
        writer.push (makeEvent (EventType::construct, true));

        auto prepare = makeEvent (EventType::prepare, true);
        prepare.u.prepare.sampleRate = 48000.0;
        writer.push (prepare);

        writer.push (nonRealtimeEvent (1, 1, false, false));   // setupProcessing on the message thread
        writer.push (nonRealtimeEvent (2, 2, false, false));   // per-block, same mode: dropped
        writer.push (blockEvent (2, 0, 512, 2));
        writer.push (nonRealtimeEvent (2, 3, true, false));    // per-block switch to offline: kept
        writer.push (blockEvent (2, 512, 512, 3));
        writer.push (nonRealtimeEvent (2, 4, true, true));     // per-block: dropped
        writer.push (blockEvent (2, 1024, 512, 4));
        writer.push (makeEvent (EventType::destruct, true));
    }

    const auto files = filesWithExtension (dir, ".jsonl");
    REQUIRE (files.size() == 1);

    const auto lines = readLines (files[0]);
    REQUIRE (countLines (lines, "\"e\":\"open\"") == 1);
    REQUIRE (countLines (lines, "\"e\":\"ptab\"") == 1);
    REQUIRE (countLines (lines, "\"e\":\"construct\"") == 1);
    REQUIRE (countLines (lines, "\"e\":\"block\"") == 3);
    REQUIRE (countLines (lines, "\"e\":\"nonrt\"") == 2);
    REQUIRE (countLines (lines, "\"seq\":1,\"pb\":0") == 1);
    REQUIRE (countLines (lines, "\"seq\":3,\"pb\":1") == 1);
    REQUIRE (countLines (lines, "\"perBlockNonrt\":2") == 1);
    REQUIRE (countLines (lines, "\"e\":\"close\"") == 1);
}

TEST_CASE ("writer keeps a per-block setNonRealtime call with its block when a pass stops at its budget far behind", "[probe]")
{
    // A per-block call is held until its block claims it; calls no block claims (setupProcessing)
    // are written alone once they are 200 ms old. When the writer runs more than 200 ms behind and
    // a pass stops at its budget between a per-block call and its block, the call must stay held:
    // written alone, it would read as a setupProcessing call (pb 0) in M1, M25 and M26.
    const auto dir = freshDirectory ("nonrealtime-backlog");

    {
        ProbeWriter writer (testIdentity(), dir, ProbeWriter::WithoutThread {});
        const auto behind = nowNs() - std::int64_t { 10'000'000'000 };   // records 10 s old

        // drainBudget records, the last of which is a per-block call; its block waits behind it.
        REQUIRE (writer.push (makeEvent (EventType::construct, true)));
        int pushed = 0;

        for (int i = 1; i < ProbeWriter::drainBudget - 1; ++i)
        {
            auto filler = makeEvent (EventType::program, true);
            filler.u.program.index = i;
            pushed += writer.push (filler) ? 1 : 0;
        }

        REQUIRE (pushed == ProbeWriter::drainBudget - 2);

        auto call = nonRealtimeEvent (2, 1, false, false);
        call.t = behind;
        REQUIRE (writer.push (call));

        auto block = blockEvent (2, 0, 512, 1);
        block.t = behind;
        REQUIRE (writer.push (block));

        REQUIRE (writer.drainOnce());         // stopped at the budget: the block is still waiting
        REQUIRE_FALSE (writer.drainOnce());   // the block claims its call, which is dropped

        // A setupProcessing call that is old enough is still written once a pass empties the
        // queue, before whatever comes after it (not only by the last drain).
        auto setup = nonRealtimeEvent (1, 2, true, false);
        setup.t = behind;
        REQUIRE (writer.push (setup));
        REQUIRE_FALSE (writer.drainOnce());
        REQUIRE (writer.push (makeEvent (EventType::reset, true)));
    }

    const auto files = filesWithExtension (dir, ".jsonl");
    REQUIRE (files.size() == 1);

    const auto lines = readLines (files[0]);
    REQUIRE (countLines (lines, "\"e\":\"program\"") == ProbeWriter::drainBudget - 2);
    REQUIRE (countLines (lines, "\"e\":\"block\"") == 1);
    REQUIRE (countLines (lines, "\"e\":\"nonrt\"") == 1);
    REQUIRE (countLines (lines, "\"seq\":2,\"pb\":0") == 1);
    REQUIRE (countLines (lines, "\"perBlockNonrt\":1") == 1);
    REQUIRE (firstLine (lines, "\"seq\":2,\"pb\":0") >= 0);
    REQUIRE (firstLine (lines, "\"seq\":2,\"pb\":0") < firstLine (lines, "\"e\":\"reset\""));
}

TEST_CASE ("writer's log can be read while the probe is still writing it", "[probe]")
{
    // probe-report.py summarises the logs during the FL session, while FL still has the probes
    // loaded (runbook step 2), and the log can be opened in an editor at any time.
    const auto dir = freshDirectory ("read-while-open");

    ProbeWriter writer (testIdentity(), dir, ProbeWriter::WithoutThread {});
    REQUIRE (writer.push (makeEvent (EventType::construct, true)));
    int pushed = 0;

    for (int b = 0; b < 1000; ++b)   // well over the 64 KB the writer buffers before writing
        pushed += writer.push (blockEvent (2, b * 512, 512)) ? 1 : 0;

    REQUIRE (pushed == 1000);
    REQUIRE_FALSE (writer.drainOnce());

    const auto files = filesWithExtension (dir, ".jsonl");
    REQUIRE (files.size() == 1);

    std::ifstream reader (files[0]);
    REQUIRE (reader.is_open());

    int blocks = 0;

    for (std::string line; std::getline (reader, line);)
        if (line.find ("\"e\":\"block\"") != std::string::npos)
            ++blocks;

    REQUIRE (blocks > 0);
}

TEST_CASE ("writer streams a capture to a stereo float WAV, frames in step with the blocks", "[probe]")
{
    const auto dir = freshDirectory ("capture");

    {
        ProbeWriter writer (testIdentity(), dir);
        writer.ensureCaptureFifo();
        auto* fifo = writer.captureFifo();
        REQUIRE (fifo != nullptr);

        auto start = makeEvent (EventType::captureStart, false);
        start.u.capture.sample = 0;
        start.u.capture.sampleRate = 48000.0;
        start.u.capture.channels = 2;
        start.u.capture.id = 1;
        writer.push (start);

        std::int64_t total = 0;

        for (int b = 0; b < 10; ++b)
        {
            std::vector<float> frames (2 * 300, (float) b);
            REQUIRE (fifo->push (frames.data(), frames.size()));
            total += 300;

            auto block = blockEvent (2, b * 300, 300);
            block.u.block.captured = 300;
            block.u.block.captureTotal = total;
            writer.push (block);
        }

        auto stop = makeEvent (EventType::captureStop, false);
        stop.u.capture.sample = 3000;
        stop.u.capture.id = 1;
        writer.push (stop);
    }

    const auto wavs = filesWithExtension (dir, ".wav");
    REQUIRE (wavs.size() == 1);
    REQUIRE (std::filesystem::file_size (wavs[0]) == 44u + 3000u * 2u * 4u);

    const auto lines = readLines (filesWithExtension (dir, ".jsonl").at (0));
    REQUIRE (countLines (lines, "\"e\":\"capStart\"") == 1);
    REQUIRE (countLines (lines, "\"frames\":3000") == 1);
}
