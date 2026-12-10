#include "ProbeWriter.h"

#include "ProbeParams.h"
#include "Win32Probe.h"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <limits>
#include <share.h>
#include <system_error>

namespace spool::probe
{
    namespace
    {
        constexpr std::int64_t msNs = 1'000'000;
        constexpr std::size_t outFlushBytes = 1 << 16;

        // Others may read the log while the probe writes it (probe-report.py during the FL session,
        // an editor); only writing is denied to them. _wfopen_s would deny reading too.
        std::FILE* openNewFile (const std::filesystem::path& path) noexcept
        {
            return _wfsopen (path.c_str(), L"wb", _SH_DENYWR);
        }

        // "20261210-140305" from "2026-12-10T14:03:05.123"
        std::string compactTime (const std::string& iso)
        {
            std::string s;
            for (auto c : iso.substr (0, 19))
            {
                if (c == 'T')
                    s += '-';
                else if (c >= '0' && c <= '9')
                    s += c;
            }
            return s;
        }
    }

    //==============================================================================================
    // JSON

    void ProbeWriter::appendJsonString (std::string& out, std::string_view text)
    {
        static constexpr char hex[] = "0123456789abcdef";
        out += '"';

        for (const auto ch : text)
        {
            const auto c = static_cast<unsigned char> (ch);

            switch (c)
            {
                case '"':  out += "\\\""; break;
                case '\\': out += "\\\\"; break;
                case '\n': out += "\\n"; break;
                case '\r': out += "\\r"; break;
                case '\t': out += "\\t"; break;
                default:
                    if (c < 0x20)
                    {
                        out += "\\u00";
                        out += hex[c >> 4];
                        out += hex[c & 15];
                    }
                    else
                    {
                        out += ch; // UTF-8 passes through
                    }
            }
        }

        out += '"';
    }

    void ProbeWriter::appendNumber (std::string& out, double value)
    {
        if (! std::isfinite (value))
        {
            out += std::isnan (value) ? "\"nan\"" : (value > 0 ? "\"inf\"" : "\"-inf\"");
            return;
        }

        char text[32];
        const auto result = std::to_chars (text, text + sizeof (text), value);
        out.append (text, result.ptr);
    }

    void ProbeWriter::appendNumber (std::string& out, float value)
    {
        if (! std::isfinite (value))
        {
            appendNumber (out, (double) value);
            return;
        }

        char text[32];
        const auto result = std::to_chars (text, text + sizeof (text), value);
        out.append (text, result.ptr);
    }

    void ProbeWriter::appendInteger (std::string& out, std::int64_t value)
    {
        char text[24];
        const auto result = std::to_chars (text, text + sizeof (text), value);
        out.append (text, result.ptr);
    }

    const char* ProbeWriter::eventName (EventType type) noexcept
    {
        switch (type)
        {
            case EventType::construct:           return "construct";
            case EventType::destruct:            return "destruct";
            case EventType::prepare:             return "prepare";
            case EventType::release:             return "release";
            case EventType::reset:               return "reset";
            case EventType::nonRealtime:         return "nonrt";
            case EventType::getState:            return "getState";
            case EventType::setState:            return "setState";
            case EventType::getTail:             return "getTail";
            case EventType::param:               return "param";
            case EventType::gesture:             return "gesture";
            case EventType::latency:             return "latency";
            case EventType::block:               return "block";
            case EventType::midi:                return "midi";
            case EventType::click:               return "click";
            case EventType::captureStart:        return "capStart";
            case EventType::captureStop:         return "capStop";
            case EventType::presentationLatency: return "presLatency";
            case EventType::program:             return "program";
            case EventType::layout:              return "layout";
            case EventType::componentHandler:    return "componentHandler";
            case EventType::hostApplication:     return "hostApplication";
            case EventType::none:                break;
        }

        return "unknown";
    }

    namespace
    {
        // Appends ,"key":value members to a line.
        struct Members
        {
            std::string& s;

            Members& integer (std::string_view key, std::int64_t value)
            {
                key_ (key);
                ProbeWriter::appendInteger (s, value);
                return *this;
            }

            Members& number (std::string_view key, double value)
            {
                key_ (key);
                ProbeWriter::appendNumber (s, value);
                return *this;
            }

            Members& number (std::string_view key, float value)
            {
                key_ (key);
                ProbeWriter::appendNumber (s, value);
                return *this;
            }

            Members& text (std::string_view key, std::string_view value)
            {
                key_ (key);
                ProbeWriter::appendJsonString (s, value);
                return *this;
            }

            Members& flag (std::string_view key, bool value)
            {
                if (value)
                    integer (key, 1);
                return *this;
            }

            Members& raw (std::string_view key, std::string_view json)
            {
                key_ (key);
                s += json;
                return *this;
            }

            void key_ (std::string_view key)
            {
                s += ",\"";
                s += key;
                s += "\":";
            }
        };
    }

    std::string ProbeWriter::lineStart (std::int64_t t, std::string_view type, std::uint32_t tid, bool messageThread) const
    {
        std::string s;
        s.reserve (256);
        s += "{\"t\":";
        appendInteger (s, t);
        s += ",\"e\":\"";
        s += type;
        s += "\",\"tid\":";
        appendInteger (s, tid);
        s += ",\"msg\":";
        s += messageThread ? '1' : '0';
        return s;
    }

    std::string ProbeWriter::formatEvent (const Event& e, bool perBlock) const
    {
        auto s = lineStart (e.t, eventName (e.type), e.tid, e.messageThread != 0);
        Members m { s };

        switch (e.type)
        {
            case EventType::construct:
                m.integer ("inst", e.u.construct.instance)
                 .text ("kind", e.u.construct.isInstrument ? "instrument" : "effect");
                break;

            case EventType::prepare:
            {
                const auto& p = e.u.prepare;
                m.number ("sr", p.sampleRate).integer ("max", p.maxBlock).integer ("lat", p.latency)
                 .number ("tail", p.tailSeconds).integer ("off", p.offline)
                 .integer ("in", p.inChannels).integer ("out", p.outChannels);
                break;
            }

            case EventType::nonRealtime:
            {
                const auto& p = e.u.nonRealtime;
                m.integer ("v", p.value).integer ("prev", p.previous).integer ("seq", p.seq)
                 .integer ("pb", perBlock ? 1 : 0);
                break;
            }

            case EventType::getState:
                m.integer ("size", e.u.state.size).integer ("play", e.u.state.playing);
                break;

            case EventType::setState:
                m.integer ("size", e.u.state.size).integer ("ok", e.u.state.ok)
                 .integer ("ver", e.u.state.version).integer ("play", e.u.state.playing);
                break;

            case EventType::getTail:
                m.number ("sec", e.u.tail.seconds);
                break;

            case EventType::param:
            {
                const auto& p = e.u.param;
                m.integer ("i", p.index).text ("id", paramId (p.index)).number ("v", p.value)
                 .text ("text", paramText (p.index, p.value)).flag ("st", p.fromSetState != 0);
                break;
            }

            case EventType::gesture:
                m.integer ("i", e.u.gesture.index).text ("id", paramId (e.u.gesture.index))
                 .integer ("start", e.u.gesture.starting);
                break;

            case EventType::latency:
            {
                const auto& p = e.u.latency;
                m.integer ("smp", p.samples).integer ("choice", p.choice).number ("sr", p.sampleRate)
                 .text ("why", p.reason == 0 ? "prepare" : (p.reason == 1 ? "param" : "restore"));
                break;
            }

            case EventType::block:
            {
                const auto& b = e.u.block;
                const auto f = b.flags;

                m.integer ("smp", b.sample).integer ("n", b.numSamples)
                 .integer ("in", b.inChannels).integer ("out", b.outChannels).integer ("lat", b.latency)
                 .flag ("play", (f & flagPlaying) != 0).flag ("rec", (f & flagRecording) != 0)
                 .flag ("cyc", (f & flagLooping) != 0).flag ("off", (f & flagOffline) != 0)
                 .flag ("byp", (f & flagBypassed) != 0).flag ("act", (f & flagOutputActive) != 0)
                 .flag ("clk", (f & flagClicksEmitted) != 0);

                if ((f & flagHasPosition) == 0)
                    m.integer ("nopos", 1);

                if ((f & flagBpmValid) != 0)
                    m.number ("bpm", b.bpm);

                if ((f & flagPpqValid) != 0)
                    m.number ("ppq", b.ppq);

                if ((f & flagBarValid) != 0)
                    m.number ("bar", b.barPpq);

                if ((f & flagLoopValid) != 0)
                {
                    std::string loop = "[";
                    appendNumber (loop, b.loopStart);
                    loop += ',';
                    appendNumber (loop, b.loopEnd);
                    loop += ']';
                    m.raw ("loop", loop);
                }

                if ((f & flagTimeSigValid) != 0)
                    m.integer ("tsn", b.timeSigNumerator).integer ("tsd", b.timeSigDenominator);

                m.integer ("hs", b.hostSamples);

                if ((f & flagHostTimeValid) != 0)
                    m.integer ("hns", (std::int64_t) b.hostTimeNs);

                if (b.midiCount > 0)
                    m.integer ("midi", b.midiCount);

                m.flag ("midiCut", (f & flagMidiTruncated) != 0)
                 .number ("ip", b.inPeak).number ("op", b.outPeak);

                if (b.captured > 0)
                    m.integer ("cap", b.captured);

                break;
            }

            case EventType::midi:
            {
                const auto& p = e.u.midi;
                std::string bytes = "[";
                for (int i = 0; i < p.size && i < 3; ++i)
                {
                    if (i > 0)
                        bytes += ',';
                    appendInteger (bytes, p.bytes[i]);
                }
                bytes += ']';
                m.integer ("bs", p.blockSample).integer ("o", p.offset).raw ("b", bytes);
                break;
            }

            case EventType::click:
            {
                const auto& c = e.u.click;
                m.integer ("smp", c.sample).integer ("bs", c.blockSample).integer ("o", c.sample - c.blockSample);

                if ((c.valid & clickPpqValid) != 0)
                    m.number ("ppq", c.ppq);

                if ((c.valid & clickBpmValid) != 0)
                    m.number ("bpm", c.bpm);

                m.flag ("play", (c.valid & clickPlaying) != 0)
                 .number ("pk", c.peak).number ("pre", c.before).number ("post", c.after);
                break;
            }

            case EventType::captureStart:
                m.integer ("id", e.u.capture.id).integer ("smp", e.u.capture.sample)
                 .number ("sr", e.u.capture.sampleRate).integer ("ch", e.u.capture.channels);
                break;

            case EventType::captureStop:
                m.integer ("id", e.u.capture.id).integer ("smp", e.u.capture.sample)
                 .flag ("over", e.u.capture.overflow != 0);
                break;

            case EventType::presentationLatency:
                m.integer ("dir", e.u.presentationLatency.direction).integer ("bus", e.u.presentationLatency.bus)
                 .integer ("smp", e.u.presentationLatency.samples);
                break;

            case EventType::program:
                m.integer ("i", e.u.program.index);
                break;

            case EventType::layout:
                m.integer ("in", e.u.layout.inChannels).integer ("out", e.u.layout.outChannels);
                break;

            case EventType::none:
            case EventType::destruct:
            case EventType::release:
            case EventType::reset:
            case EventType::componentHandler:
            case EventType::hostApplication:
                break;
        }

        s += '}';
        return s;
    }

    //==============================================================================================
    // Producers

    ProbeWriter::ProbeWriter (ProbeIdentity id, std::filesystem::path directory)
        : ProbeWriter (std::move (id), std::move (directory), WithoutThread {})
    {
        thread = std::thread ([this] { run(); });
    }

    ProbeWriter::ProbeWriter (ProbeIdentity id, std::filesystem::path directory, WithoutThread)
        : identity (std::move (id)), dir (std::move (directory))
    {
        heldNonRealtime.reserve (16);
    }

    ProbeWriter::~ProbeWriter()
    {
        if (thread.joinable())
        {
            {
                const std::lock_guard<std::mutex> lock (wakeMutex);
                stopRequested = true;
            }

            wake.notify_one();
            thread.join();
            return;
        }

        // Without a thread (the tests): the thread's last steps, on this thread.
        try
        {
            while (drain())
            {
            }

            finish();
        }
        catch (...)
        {
        }
    }

    bool ProbeWriter::drainOnce()
    {
        // The writer's own thread is the queue's only consumer; a second one would break it.
        if (thread.joinable())
            return false;

        return drain();
    }

    bool ProbeWriter::push (const Event& event) noexcept
    {
        if (queue.push (event))
            return true;

        lost.fetch_add (1, std::memory_order_relaxed);
        return false;
    }

    void ProbeWriter::pushText (std::string_view type, std::string_view fields, bool onMessageThread)
    {
        auto line = lineStart (nowNs(), type, currentThreadId(), onMessageThread);

        if (! fields.empty())
        {
            line += ',';
            line += fields;
        }

        line += '}';

        const std::lock_guard<std::mutex> lock (textMutex);
        textLines.push_back (std::move (line));
    }

    void ProbeWriter::ensureCaptureFifo()
    {
        const std::lock_guard<std::mutex> lock (fifoMutex);

        if (fifoStorage == nullptr)
        {
            fifoStorage = std::make_unique<AudioFifo> (captureFifoFloats);
            fifo.store (fifoStorage.get(), std::memory_order_release);
        }
    }

    std::string ProbeWriter::logPath() const
    {
        const std::lock_guard<std::mutex> lock (pathMutex);
        return pathText;
    }

    //==============================================================================================
    // The writer thread

    void ProbeWriter::run()
    {
        try
        {
            loop();
        }
        catch (...)
        {
            // Never let an exception reach the host. The log simply stops.
        }
    }

    void ProbeWriter::loop()
    {
        lastFlush = nowNs();
        bool backlog = false;

        for (;;)
        {
            bool stopping = false;

            {
                std::unique_lock<std::mutex> lock (wakeMutex);

                // Sleep only when the queue was emptied; a backlog is worked off at once.
                if (! backlog)
                    wake.wait_for (lock, std::chrono::milliseconds (10), [this] { return stopRequested; });

                stopping = stopRequested;
            }

            backlog = drain();
            periodic (false);

            if (stopping)
            {
                while (drain())
                {
                }

                finish();
                return;
            }
        }
    }

    bool ProbeWriter::drain()
    {
        Event e;
        bool backlog = false;

        // A budget keeps the periodic work (flushes, header updates) going during a flood.
        for (int budget = drainBudget; queue.pop (e);)
        {
            handle (e);

            if (--budget == 0)
            {
                backlog = true;
                break;
            }
        }

        std::vector<std::string> texts;

        {
            const std::lock_guard<std::mutex> lock (textMutex);
            texts.swap (textLines);
        }

        for (auto& line : texts)
        {
            if (! opened)
                openLog();

            writeLine (std::move (line));
        }

        const auto lostNow = lost.load (std::memory_order_relaxed);

        if (lostNow != reportedLost)
        {
            if (! opened)
                openLog();

            auto s = lineStart (nowNs(), "lost", currentThreadId(), false);
            Members { s }.integer ("n", (std::int64_t) (lostNow - reportedLost)).integer ("total", (std::int64_t) lostNow);
            s += '}';
            writeLine (std::move (s));
            reportedLost = lostNow;
        }

        // Held setNonRealtime calls that no block has claimed after 200 ms are setupProcessing
        // calls, written alone. Not after a pass that stopped at its budget: then the writer is
        // behind, and a held per-block call's block may still be waiting in the queue; written
        // now, the call would read as a setupProcessing call (pb 0) in M1, M25 and M26.
        if (! backlog)
            releaseHeldNonRealtime (nowNs() - 200 * msNs);

        return backlog;
    }

    void ProbeWriter::handle (const Event& e)
    {
        ++eventCount;

        if (! opened && e.type != EventType::construct && e.type != EventType::destruct)
            openLog();

        if (opened)
            describeThread (e.tid);
        else
            preOpenThreads.push_back (e.tid);

        switch (e.type)
        {
            case EventType::nonRealtime:
                heldNonRealtime.push_back (e);
                return;

            case EventType::block:
                handleBlock (e);
                return;

            case EventType::captureStart:
                startCapture (e);
                return;

            case EventType::captureStop:
                stopCapture (e);
                return;

            default:
                writeLine (formatEvent (e));
                return;
        }
    }

    // JUCE calls setNonRealtime before every processBlock (with the block's process mode), and the
    // host's setupProcessing calls it too. The processor marks, in each block, the call JUCE made
    // for that block on the same thread; those are dropped unless they switched the mode, so what
    // remains is the setupProcessing calls and every mode switch (M1, M7, M26).
    void ProbeWriter::handleBlock (const Event& e)
    {
        const auto claimed = e.u.block.snrSeq;

        if (claimed != 0)
        {
            for (auto it = heldNonRealtime.begin(); it != heldNonRealtime.end();)
            {
                const auto& p = it->u.nonRealtime;

                if (p.seq < claimed)
                {
                    writeLine (formatEvent (*it, false));
                    it = heldNonRealtime.erase (it);
                }
                else if (p.seq == claimed)
                {
                    if (p.value != p.previous)
                        writeLine (formatEvent (*it, true));
                    else
                        ++perBlockNonRealtime;

                    it = heldNonRealtime.erase (it);
                }
                else
                {
                    ++it;
                }
            }
        }

        moveCapturedFrames (e.u.block.captureTotal);
        writeLine (formatEvent (e));
    }

    void ProbeWriter::releaseHeldNonRealtime (std::int64_t olderThan)
    {
        for (auto it = heldNonRealtime.begin(); it != heldNonRealtime.end();)
        {
            if (it->t <= olderThan)
            {
                writeLine (formatEvent (*it, false));
                it = heldNonRealtime.erase (it);
            }
            else
            {
                ++it;
            }
        }
    }

    //==============================================================================================
    // Capture

    void ProbeWriter::startCapture (const Event& e)
    {
        if (capture.open)
        {
            capture.wav.close();
            capture.open = false;
        }

        capture.id = e.u.capture.id;
        capture.startSample = e.u.capture.sample;

        auto line = formatEvent (e);

        if (opened && ! stem.empty())
        {
            capture.path = dir / (stem + "-cap" + std::to_string (capture.id) + ".wav");
            capture.open = capture.wav.open (capture.path, captureChannels,
                                             (std::uint32_t) std::lround (e.u.capture.sampleRate));
            capture.lastHeaderUpdate = nowNs();

            line.pop_back();
            Members m { line };
            m.text ("file", win32::toUtf8 (capture.path.filename().wstring())).integer ("ok", capture.open ? 1 : 0);
            line += '}';
        }

        writeLine (std::move (line));
    }

    // The block records carry the running total of frames the audio thread has pushed, so the
    // writer takes exactly the frames that belong before this record, even if an earlier record
    // was lost to a full queue.
    void ProbeWriter::moveCapturedFrames (std::int64_t totalPushed)
    {
        if (totalPushed <= captureFramesPopped)
            return;

        auto* f = captureFifo();

        if (f == nullptr)
            return;

        const auto frames = (std::size_t) (totalPushed - captureFramesPopped);
        const auto count = frames * (std::size_t) captureChannels;

        if (scratch.size() < count)
            scratch.resize (count);

        const auto got = f->pop (scratch.data(), count) / (std::size_t) captureChannels;
        captureFramesPopped += (std::int64_t) got;

        if (capture.open)
            capture.wav.write (scratch.data(), got);
    }

    void ProbeWriter::stopCapture (const Event& e)
    {
        auto line = formatEvent (e);
        line.pop_back();
        Members m { line };
        m.integer ("frames", capture.open ? (std::int64_t) capture.wav.frames() : 0);
        line += '}';

        if (capture.open)
            capture.wav.close();

        capture.open = false;
        writeLine (std::move (line));
    }

    //==============================================================================================
    // Files

    void ProbeWriter::openLog()
    {
        if (opened || openFailed)
            return;

        if (dir.empty())
        {
            openFailed = true;
            return;
        }

        std::error_code ec;
        std::filesystem::create_directories (dir, ec);

        if (stem.empty())
        {
            stem = compactTime (win32::localTimeText()) + "-p" + std::to_string (win32::processId())
                 + (identity.isInstrument ? "-instrument-" : "-effect-") + std::to_string (identity.instance);
        }

        const auto name = part > 1 ? stem + "." + std::to_string (part) + ".jsonl" : stem + ".jsonl";
        const auto path = dir / name;
        file = openNewFile (path);

        if (file == nullptr)
        {
            openFailed = true;
            return;
        }

        opened = true;
        fileBytes = 0;

        {
            const std::lock_guard<std::mutex> lock (pathMutex);
            pathText = win32::toUtf8 (path.wstring());
        }

        writeHeader();

        auto pending = std::move (preOpenLines);
        preOpenLines.clear();

        for (auto& line : pending)
            writeLine (std::move (line));

        for (const auto tid : preOpenThreads)
            describeThread (tid);

        preOpenThreads.clear();
    }

    void ProbeWriter::writeHeader()
    {
        const auto now = nowNs();
        const auto tid = currentThreadId();

        auto s = lineStart (now, "open", tid, false);
        Members { s }
            .integer ("fmt", formatVersion)
            .text ("utc", win32::utcTimeText())
            .text ("local", win32::localTimeText())
            .integer ("pid", win32::processId())
            .text ("exe", win32::executablePath())
            .text ("host", identity.hostDescription)
            .text ("kind", identity.isInstrument ? "instrument" : "effect")
            .integer ("inst", identity.instance)
            .text ("plugin", identity.pluginName)
            .text ("version", identity.pluginVersion)
            .text ("juce", identity.juceVersion)
            .text ("dir", win32::toUtf8 (dir.wstring()))
            .text ("stem", stem)
            .integer ("part", part)
            .integer ("queue", (std::int64_t) queueCapacity)
            .integer ("writerTid", tid);
        s += '}';
        writeLine (std::move (s));

        for (std::size_t i = 0; i < identity.params.size(); ++i)
        {
            const auto& p = identity.params[i];
            auto line = lineStart (now, "ptab", tid, false);
            Members { line }.integer ("i", (std::int64_t) i).text ("id", p.id).text ("name", p.name)
                            .integer ("vst", p.vstId).integer ("steps", p.steps);
            line += '}';
            writeLine (std::move (line));
        }

        lastWindowsText.clear();
        snapshotWindows (true);
    }

    void ProbeWriter::writeLine (std::string line)
    {
        if (! opened)
        {
            if (preOpenLines.size() < 4096)
                preOpenLines.push_back (std::move (line));
            return;
        }

        out += line;
        out += '\n';
        written.fetch_add (1, std::memory_order_relaxed);

        if (out.size() >= outFlushBytes)
            flushOut();
    }

    void ProbeWriter::flushOut()
    {
        if (file == nullptr || out.empty())
        {
            out.clear();
            return;
        }

        std::fwrite (out.data(), 1, out.size(), file);
        fileBytes += out.size();
        out.clear();

        if (fileBytes >= rotateBytes)
        {
            std::fclose (file);
            file = nullptr;
            opened = false;
            ++part;
            openLog();
        }
    }

    void ProbeWriter::describeThread (std::uint32_t tid)
    {
        if (! describedThreads.insert (tid).second)
            return;

        const auto info = win32::describeThread (tid);
        auto s = lineStart (nowNs(), "thread", currentThreadId(), false);
        Members { s }.integer ("of", tid).text ("name", info.description).integer ("prio", info.priority)
                     .integer ("found", info.found ? 1 : 0);
        s += '}';
        writeLine (std::move (s));
    }

    void ProbeWriter::snapshotWindows (bool force)
    {
        const auto windows = win32::topLevelWindows (24);

        std::string list = "[";

        for (std::size_t i = 0; i < windows.size(); ++i)
        {
            const auto& w = windows[i];

            if (i > 0)
                list += ',';

            list += "{\"h\":";
            appendInteger (list, (std::int64_t) w.handle);
            list += ",\"of\":";
            appendInteger (list, w.threadId);
            list += ",\"cls\":";
            appendJsonString (list, w.className);
            list += ",\"title\":";
            appendJsonString (list, w.title);
            list += '}';
        }

        list += ']';

        if (! force && list == lastWindowsText)
            return;

        lastWindowsText = list;
        auto s = lineStart (nowNs(), "windows", currentThreadId(), false);
        Members { s }.raw ("list", list);
        s += '}';
        writeLine (std::move (s));
    }

    void ProbeWriter::periodic (bool force)
    {
        const auto now = nowNs();

        if (opened && (force || now - lastWindows >= 5000 * msNs))
        {
            lastWindows = now;
            snapshotWindows (false);
        }

        if (force || now - lastFlush >= 500 * msNs)
        {
            lastFlush = now;
            flushOut();

            if (file != nullptr)
                std::fflush (file);
        }

        if (capture.open && (force || now - capture.lastHeaderUpdate >= 1000 * msNs))
        {
            capture.lastHeaderUpdate = now;
            capture.wav.updateHeader();
        }
    }

    void ProbeWriter::finish()
    {
        releaseHeldNonRealtime (std::numeric_limits<std::int64_t>::max());

        if (capture.open)
        {
            capture.wav.close();
            capture.open = false;
        }

        if (opened)
        {
            auto s = lineStart (nowNs(), "close", currentThreadId(), false);
            Members { s }.integer ("events", (std::int64_t) eventCount)
                         .integer ("lost", (std::int64_t) lost.load (std::memory_order_relaxed))
                         .integer ("perBlockNonrt", (std::int64_t) perBlockNonRealtime);
            s += '}';
            writeLine (std::move (s));
            flushOut();
        }

        if (file != nullptr)
        {
            std::fclose (file);
            file = nullptr;
        }

        opened = false;
    }
}
