#pragma once

// The host-side objects a plugin talks to besides the host's own calls (DESIGN 13.1; PLAN T1.03):
//
//   HostContext    IHostApplication: the host's name, and IMessage and IAttributeList on request (a
//                  JUCE plugin's component and controller find each other through such a message)
//   MemoryStream   IBStream for states, with ISizeableStream unless a test leaves it out
//   DebugOutput    every OutputDebugString line of this process, captured in-process; with
//                  JUCE_LOG_ASSERTIONS=1 (the dev builds) JUCE's assertions arrive this way. On macOS
//                  the lines written to stderr, which is where JUCE and Spool's logs write there
//
// and the fake host's thread names and clock.

#include "public.sdk/source/vst/hosting/hostclasses.h"

#include "pluginterfaces/base/ibstream.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace spool::fakehost
{
    // --- Thread names and time.

    // The fake host's name for the calling thread: "message", "audio", "audio 2", "worker 0", ... or
    // "thread <id>" for a thread it did not make (a plugin's own).
    [[nodiscard]] std::string threadLabel();
    void setThreadLabel(std::string label);

    // Milliseconds on a steady clock since the process started.
    [[nodiscard]] double nowMs() noexcept;

    // Dispatches the window messages waiting for this thread (a GUI host's message loop, once round). On macOS the
    // sources waiting in the main thread's run loop, where JUCE posts its messages: so the message thread must be the
    // process's main thread there.
    void pumpMessages();

#if !defined(_WIN32)
    // macOS: waits up to `seconds` for the main run loop to have something to do, and handles one source if so (the
    // MsgWaitForMultipleObjectsEx of the Windows loops).
    void waitForMessages(double seconds);

    // macOS: an auto-reset event for the message loop. signal() from any thread makes the main thread's
    // waitForMessages return at once (a run loop source that does nothing when handled).
    class MessageThreadWake
    {
    public:
        MessageThreadWake();
        ~MessageThreadWake();
        MessageThreadWake(const MessageThreadWake&) = delete;
        MessageThreadWake& operator=(const MessageThreadWake&) = delete;
        void signal() noexcept;

    private:
        void* source_ = nullptr;  // a CFRunLoopSourceRef
    };
#endif

    // --- IHostApplication.

    class HostContext final : public Steinberg::Vst::HostApplication
    {
    public:
        explicit HostContext(std::string name);
        Steinberg::tresult PLUGIN_API getName(Steinberg::Vst::String128 name) override;

    private:
        std::u16string name_;
    };

    // --- IBStream over a byte vector.

    class MemoryStream final : public Steinberg::IBStream, public Steinberg::ISizeableStream
    {
    public:
        explicit MemoryStream(std::vector<std::uint8_t> bytes = {}, bool sizeable = true);

        Steinberg::tresult PLUGIN_API queryInterface(const Steinberg::TUID iid, void** obj) override;
        Steinberg::uint32 PLUGIN_API addRef() override;
        Steinberg::uint32 PLUGIN_API release() override;

        Steinberg::tresult PLUGIN_API read(void* buffer, Steinberg::int32 numBytes, Steinberg::int32* numBytesRead) override;
        Steinberg::tresult PLUGIN_API write(void* buffer, Steinberg::int32 numBytes, Steinberg::int32* numBytesWritten) override;
        Steinberg::tresult PLUGIN_API seek(Steinberg::int64 pos, Steinberg::int32 mode, Steinberg::int64* result) override;
        Steinberg::tresult PLUGIN_API tell(Steinberg::int64* pos) override;

        Steinberg::tresult PLUGIN_API getStreamSize(Steinberg::int64& size) override;
        Steinberg::tresult PLUGIN_API setStreamSize(Steinberg::int64 size) override;

        [[nodiscard]] const std::vector<std::uint8_t>& bytes() const noexcept { return bytes_; }

        // How often any stream has been asked for ISizeableStream, process-wide. JUCE's setState asks
        // every host's stream but an FL host's, which makes its FL path visible (scenarios/smoke.cpp).
        [[nodiscard]] static std::uint64_t sizeableQueries() noexcept;

    private:
        ~MemoryStream() = default;

        std::atomic<Steinberg::uint32> refs_{1};
        std::vector<std::uint8_t> bytes_;
        std::size_t position_ = 0;
        bool sizeable_;
    };

    // --- OutputDebugString, captured.

    struct DebugLine
    {
        std::uint64_t sequence = 0;
        std::string text;    // without the trailing newline
        std::string thread;
        double ms = 0.0;
    };

    class DebugOutput
    {
    public:
        // Capturing is on while at least one Scope lives (FakeHost holds one).
        class Scope
        {
        public:
            Scope();
            ~Scope();
            Scope(const Scope&) = delete;
            Scope& operator=(const Scope&) = delete;
        };

        // The sequence number the next line will get.
        [[nodiscard]] static std::uint64_t mark();
        // The lines captured since a mark.
        [[nodiscard]] static std::vector<DebugLine> since(std::uint64_t mark);

#if !defined(_WIN32)
        // The file descriptor of the stderr the process had before any Scope: for text that must reach it even if the
        // process ends at once (the watchdog's report), which the capture's reader might not pass on in time.
        [[nodiscard]] static int processStderr();
#endif
    };

    // True for the line JUCE writes for a failed jassert with JUCE_LOG_ASSERTIONS=1.
    [[nodiscard]] bool isJuceAssertion(const std::string& line) noexcept;
}
