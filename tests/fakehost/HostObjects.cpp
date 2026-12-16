#include "fakehost/HostObjects.h"

#if defined(_WIN32)
#include <windows.h>
#else
#include <CoreFoundation/CoreFoundation.h>

#include <cerrno>
#include <condition_variable>
#include <cstdio>

#include <fcntl.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <chrono>
#include <cstring>
#include <mutex>
#include <sstream>
#include <thread>

namespace spool::fakehost
{
    using namespace Steinberg;

    // --- Thread names and time ------------------------------------------------------------------------

    namespace
    {
        thread_local std::string tlsThreadLabel;

        std::chrono::steady_clock::time_point processStart()
        {
            static const auto start = std::chrono::steady_clock::now();
            return start;
        }

        // Start the clock when the program starts, not at the first query.
        const auto kClockStarted = processStart();
    }

    std::string threadLabel()
    {
        if (!tlsThreadLabel.empty())
            return tlsThreadLabel;
        std::ostringstream id;
        id << "thread " << std::this_thread::get_id();
        return id.str();
    }

    void setThreadLabel(std::string label)
    {
        tlsThreadLabel = std::move(label);
    }

    double nowMs() noexcept
    {
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - processStart()).count();
    }

    void pumpMessages()
    {
#if defined(_WIN32)
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
#else
        // JUCE on macOS posts its messages to the main thread's run loop (CFRunLoopGetMain): every source waiting
        // there is handled, one at a time, until none is.
        while (CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0, true) == kCFRunLoopRunHandledSource)
        {
        }
#endif
    }

#if !defined(_WIN32)
    void waitForMessages(double seconds)
    {
        // Returns when a source was handled or the time is up. A run loop with no source at all returns at once
        // (kCFRunLoopRunFinished), so then the wait is a plain sleep.
        if (CFRunLoopRunInMode(kCFRunLoopDefaultMode, seconds, true) == kCFRunLoopRunFinished)
            std::this_thread::sleep_for(std::chrono::duration<double>(seconds));
    }

    namespace
    {
        void performNothing(void*)
        {
        }
    }

    MessageThreadWake::MessageThreadWake()
    {
        CFRunLoopSourceContext context{};
        context.perform = performNothing;
        source_ = CFRunLoopSourceCreate(kCFAllocatorDefault, 0, &context);
        CFRunLoopAddSource(CFRunLoopGetMain(), static_cast<CFRunLoopSourceRef>(source_), kCFRunLoopCommonModes);
    }

    MessageThreadWake::~MessageThreadWake()
    {
        auto* source = static_cast<CFRunLoopSourceRef>(source_);
        CFRunLoopSourceInvalidate(source);
        CFRelease(source);
    }

    void MessageThreadWake::signal() noexcept
    {
        CFRunLoopSourceSignal(static_cast<CFRunLoopSourceRef>(source_));
        CFRunLoopWakeUp(CFRunLoopGetMain());
    }
#endif

    // --- HostContext -----------------------------------------------------------------------------------

    HostContext::HostContext(std::string name) : name_(name.begin(), name.end())
    {
    }

    tresult PLUGIN_API HostContext::getName(Vst::String128 name)
    {
        const std::size_t count = std::min<std::size_t>(name_.size(), 127);
        for (std::size_t i = 0; i < count; ++i)
            name[i] = static_cast<Vst::TChar>(name_[i]);
        name[count] = 0;
        return kResultTrue;
    }

    // --- MemoryStream ----------------------------------------------------------------------------------

    namespace
    {
        std::atomic<std::uint64_t> gSizeableQueries{0};
    }

    MemoryStream::MemoryStream(std::vector<std::uint8_t> bytes, bool sizeable) : bytes_(std::move(bytes)), sizeable_(sizeable)
    {
    }

    std::uint64_t MemoryStream::sizeableQueries() noexcept
    {
        return gSizeableQueries.load();
    }

    tresult PLUGIN_API MemoryStream::queryInterface(const TUID iid, void** obj)
    {
        QUERY_INTERFACE(iid, obj, FUnknown::iid, IBStream)
        QUERY_INTERFACE(iid, obj, IBStream::iid, IBStream)
        if (FUnknownPrivate::iidEqual(iid, ISizeableStream::iid))
        {
            ++gSizeableQueries;
            if (sizeable_)
            {
                QUERY_INTERFACE(iid, obj, ISizeableStream::iid, ISizeableStream)
            }
        }
        *obj = nullptr;
        return kNoInterface;
    }

    uint32 PLUGIN_API MemoryStream::addRef()
    {
        return ++refs_;
    }

    uint32 PLUGIN_API MemoryStream::release()
    {
        const uint32 left = --refs_;
        if (left == 0)
            delete this;
        return left;
    }

    tresult PLUGIN_API MemoryStream::read(void* buffer, int32 numBytes, int32* numBytesRead)
    {
        if (numBytes < 0 || (buffer == nullptr && numBytes > 0))
            return kInvalidArgument;
        const std::size_t available = position_ < bytes_.size() ? bytes_.size() - position_ : 0;
        const std::size_t count = std::min<std::size_t>(available, static_cast<std::size_t>(numBytes));
        if (count > 0)
            std::memcpy(buffer, bytes_.data() + position_, count);
        position_ += count;
        if (numBytesRead != nullptr)
            *numBytesRead = static_cast<int32>(count);
        return kResultOk;
    }

    tresult PLUGIN_API MemoryStream::write(void* buffer, int32 numBytes, int32* numBytesWritten)
    {
        if (numBytes < 0 || (buffer == nullptr && numBytes > 0))
            return kInvalidArgument;
        const std::size_t end = position_ + static_cast<std::size_t>(numBytes);
        if (end > bytes_.size())
            bytes_.resize(end);
        if (numBytes > 0)
            std::memcpy(bytes_.data() + position_, buffer, static_cast<std::size_t>(numBytes));
        position_ = end;
        if (numBytesWritten != nullptr)
            *numBytesWritten = numBytes;
        return kResultOk;
    }

    tresult PLUGIN_API MemoryStream::seek(int64 pos, int32 mode, int64* result)
    {
        int64 base = 0;
        switch (mode)
        {
        case kIBSeekSet: base = 0; break;
        case kIBSeekCur: base = static_cast<int64>(position_); break;
        case kIBSeekEnd: base = static_cast<int64>(bytes_.size()); break;
        default: return kInvalidArgument;
        }
        const int64 target = base + pos;
        if (target < 0)
            return kInvalidArgument;
        position_ = static_cast<std::size_t>(target);
        if (result != nullptr)
            *result = target;
        return kResultOk;
    }

    tresult PLUGIN_API MemoryStream::tell(int64* pos)
    {
        if (pos == nullptr)
            return kInvalidArgument;
        *pos = static_cast<int64>(position_);
        return kResultOk;
    }

    tresult PLUGIN_API MemoryStream::getStreamSize(int64& size)
    {
        size = static_cast<int64>(bytes_.size());
        return kResultOk;
    }

    tresult PLUGIN_API MemoryStream::setStreamSize(int64 size)
    {
        if (size < 0)
            return kInvalidArgument;
        bytes_.resize(static_cast<std::size_t>(size));
        return kResultOk;
    }

    // --- DebugOutput -----------------------------------------------------------------------------------

#if defined(_WIN32)
    namespace
    {
        // OutputDebugStringA raises this exception and handles it itself when no debugger does;
        // OutputDebugStringW falls back to OutputDebugStringA. A vectored handler sees it first, in
        // this process only, which keeps the capture away from the system-wide DBWIN buffer (and so
        // from every other process on the machine, FL included).
        constexpr DWORD kDbgPrintExceptionC = 0x40010006;
        constexpr std::size_t kMaximumLines = 100000;

        struct Capture
        {
            std::mutex mutex;
            std::vector<DebugLine> lines;
            std::uint64_t next = 0;
            int scopes = 0;
            void* handler = nullptr;
        };

        Capture& capture()
        {
            static Capture* instance = new Capture;  // never destroyed: a handler may run during exit
            return *instance;
        }

        LONG CALLBACK onException(EXCEPTION_POINTERS* info)
        {
            const EXCEPTION_RECORD* record = info->ExceptionRecord;
            if (record->ExceptionCode != kDbgPrintExceptionC || record->NumberParameters < 2)
                return EXCEPTION_CONTINUE_SEARCH;
            const auto length = static_cast<std::size_t>(record->ExceptionInformation[0]);
            const auto* text = reinterpret_cast<const char*>(record->ExceptionInformation[1]);
            if (text == nullptr)
                return EXCEPTION_CONTINUE_SEARCH;

            std::string line(text, strnlen(text, length));
            while (!line.empty() && (line.back() == '\n' || line.back() == '\r'))
                line.pop_back();

            Capture& c = capture();
            std::scoped_lock lock(c.mutex);
            const std::uint64_t sequence = c.next++;
            if (c.lines.size() < kMaximumLines)
                c.lines.push_back({sequence, std::move(line), threadLabel(), nowMs()});
            return EXCEPTION_CONTINUE_SEARCH;
        }
    }

    DebugOutput::Scope::Scope()
    {
        Capture& c = capture();
        std::scoped_lock lock(c.mutex);
        if (c.scopes++ == 0)
            c.handler = AddVectoredExceptionHandler(1, onException);
    }

    DebugOutput::Scope::~Scope()
    {
        Capture& c = capture();
        std::scoped_lock lock(c.mutex);
        if (--c.scopes == 0 && c.handler != nullptr)
        {
            RemoveVectoredExceptionHandler(c.handler);
            c.handler = nullptr;
        }
    }

    std::uint64_t DebugOutput::mark()
    {
        Capture& c = capture();
        std::scoped_lock lock(c.mutex);
        return c.next;
    }

    std::vector<DebugLine> DebugOutput::since(std::uint64_t mark)
    {
        Capture& c = capture();
        std::scoped_lock lock(c.mutex);
        std::vector<DebugLine> out;
        for (const DebugLine& line : c.lines)
            if (line.sequence >= mark)
                out.push_back(line);
        return out;
    }
#else
    namespace
    {
        // macOS has no OutputDebugString: JUCE's Logger::outputDebugString writes to stderr, and so do Spool's
        // development logs (plugins/common/Log.cpp). While a Scope lives, file descriptor 2 is the write end of a pipe;
        // a reader thread splits what arrives into lines, records each, and writes everything on to the real stderr,
        // so the output is still seen. What cannot carry over from Windows: the writing thread is not known, so each
        // line's thread is "stderr", and lines are recorded when the reader gets them. mark() and since() first send a
        // sync line through the pipe and wait for the reader to reach it, so every line written before the call is in.
        constexpr std::size_t kMaximumLines = 100000;
        constexpr char kControl[] = "\x1fspool-debug-output ";  // a sync or end line, never recorded or passed on

        struct Capture
        {
            std::mutex mutex;
            std::condition_variable reached;
            std::vector<DebugLine> lines;
            std::uint64_t next = 0;
            int scopes = 0;
            int realStderr = -1;   // a copy of the stderr the process had, where everything read goes on to
            int readEnd = -1;
            std::thread reader;
            std::uint64_t syncsSent = 0;
            std::uint64_t syncsSeen = 0;
        };

        Capture& capture()
        {
            static Capture* instance = new Capture;  // never destroyed: the reader may run during exit
            return *instance;
        }

        void writeAll(int fd, const char* data, std::size_t size)
        {
            while (size > 0)
            {
                const ssize_t n = ::write(fd, data, size);
                if (n < 0 && errno == EINTR)
                    continue;
                if (n <= 0)
                    return;
                data += n;
                size -= static_cast<std::size_t>(n);
            }
        }

        // Returns false at the end line.
        bool takeLine(Capture& c, std::string line)
        {
            if (line.rfind(kControl, 0) == 0)
            {
                const std::string what = line.substr(sizeof(kControl) - 1);
                if (what == "end")
                    return false;
                std::scoped_lock lock(c.mutex);
                c.syncsSeen = std::max<std::uint64_t>(c.syncsSeen, std::stoull(what));
                c.reached.notify_all();
                return true;
            }
            line.push_back('\n');
            writeAll(c.realStderr, line.data(), line.size());
            line.pop_back();
            while (!line.empty() && line.back() == '\r')
                line.pop_back();
            std::scoped_lock lock(c.mutex);
            const std::uint64_t sequence = c.next++;
            if (c.lines.size() < kMaximumLines)
                c.lines.push_back({sequence, std::move(line), "stderr", nowMs()});
            return true;
        }

        void readLines(Capture& c, int fd)
        {
            std::string pending;
            char buffer[4096];
            for (;;)
            {
                const ssize_t n = ::read(fd, buffer, sizeof(buffer));
                if (n < 0 && errno == EINTR)
                    continue;
                if (n <= 0)
                    break;
                pending.append(buffer, static_cast<std::size_t>(n));
                std::size_t start = 0;
                for (std::size_t end = pending.find('\n'); end != std::string::npos; end = pending.find('\n', start))
                {
                    if (!takeLine(c, pending.substr(start, end - start)))
                        return;
                    start = end + 1;
                }
                pending.erase(0, start);
            }
            if (!pending.empty())
                takeLine(c, pending);
        }

        // One control line into the pipe, in a single write so no other writer's bytes land inside it.
        void sendControl(const std::string& what)
        {
            const std::string line = kControl + what + "\n";
            writeAll(STDERR_FILENO, line.data(), line.size());
        }

        // Waits until the reader has every line written before this call. Without a Scope there is nothing to wait for.
        void sync(Capture& c)
        {
            std::uint64_t id = 0;
            {
                std::scoped_lock lock(c.mutex);
                if (c.scopes == 0)
                    return;
                id = ++c.syncsSent;
            }
            std::fflush(stderr);
            sendControl(std::to_string(id));
            std::unique_lock lock(c.mutex);
            c.reached.wait_for(lock, std::chrono::seconds(10), [&] { return c.syncsSeen >= id; });
        }
    }

    DebugOutput::Scope::Scope()
    {
        Capture& c = capture();
        std::scoped_lock lock(c.mutex);
        if (c.scopes++ > 0)
            return;
        int fds[2] = {-1, -1};
        if (::pipe(fds) != 0)
            return;
        std::fflush(stderr);
        c.realStderr = ::fcntl(STDERR_FILENO, F_DUPFD_CLOEXEC, 3);
        ::fcntl(fds[0], F_SETFD, FD_CLOEXEC);
        ::dup2(fds[1], STDERR_FILENO);
        ::close(fds[1]);
        c.readEnd = fds[0];
        c.reader = std::thread([&c, fd = fds[0]] { readLines(c, fd); });
    }

    DebugOutput::Scope::~Scope()
    {
        Capture& c = capture();
        std::thread reader;
        {
            std::scoped_lock lock(c.mutex);
            if (--c.scopes > 0 || c.realStderr < 0)
                return;
            reader = std::move(c.reader);
        }
        // The end line, then the real stderr back on descriptor 2 (which closes this end of the pipe).
        std::fflush(stderr);
        sendControl("end");
        if (reader.joinable())
            reader.join();
        ::dup2(c.realStderr, STDERR_FILENO);
        std::scoped_lock lock(c.mutex);
        ::close(c.realStderr);
        ::close(c.readEnd);
        c.realStderr = -1;
        c.readEnd = -1;
    }

    int DebugOutput::processStderr()
    {
        Capture& c = capture();
        std::scoped_lock lock(c.mutex);
        return c.realStderr >= 0 ? c.realStderr : STDERR_FILENO;
    }

    std::uint64_t DebugOutput::mark()
    {
        Capture& c = capture();
        sync(c);
        std::scoped_lock lock(c.mutex);
        return c.next;
    }

    std::vector<DebugLine> DebugOutput::since(std::uint64_t mark)
    {
        Capture& c = capture();
        sync(c);
        std::scoped_lock lock(c.mutex);
        std::vector<DebugLine> out;
        for (const DebugLine& line : c.lines)
            if (line.sequence >= mark)
                out.push_back(line);
        return out;
    }
#endif

    bool isJuceAssertion(const std::string& line) noexcept
    {
        return line.find("JUCE Assertion failure") != std::string::npos;
    }
}
