#include "fakehost/HostObjects.h"

#include <windows.h>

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
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }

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

    bool isJuceAssertion(const std::string& line) noexcept
    {
        return line.find("JUCE Assertion failure") != std::string::npos;
    }
}
