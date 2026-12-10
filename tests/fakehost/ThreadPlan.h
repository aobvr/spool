#pragma once

// The thread plan of a fake-host run (DESIGN 13.1, 13.4 h; PLAN T1.03): which thread calls process(),
// and lifecycle or state calls made on chosen threads while process() runs on another, as FL might.
//
//   message thread  the thread that called FakeHost::run(), which created the plugin and pumps its
//                   window messages: a GUI host's main thread
//   audio thread    the thread that calls process(); a call scheduled on it runs between two blocks
//   worker n        a host thread of its own (FL's autosave, its loader, ...), n = 0, 1, ...
//
// A scheduled call is made just before the plan's call with index atCall (BlockPlan indices; a value
// past the end means after the last block). It runs on its thread while process() carries on, unless
// waited() makes the audio thread wait for it. repeatedUntil() makes it again and again until process()
// reaches a later call, which keeps it overlapping process() for a stretch of blocks.

#include "fakehost/Types.h"

#include <chrono>
#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace spool::fakehost
{
    class FakeHost;

    struct CallThread
    {
        enum class Role
        {
            Message,
            Audio,
            Worker,
        };

        Role role = Role::Message;
        int index = 0;  // the worker's number

        [[nodiscard]] static CallThread message() noexcept { return {Role::Message, 0}; }
        [[nodiscard]] static CallThread audio() noexcept { return {Role::Audio, 0}; }
        [[nodiscard]] static CallThread worker(int index = 0) noexcept { return {Role::Worker, index}; }

        [[nodiscard]] std::string name() const;
    };

    // Which threads call process().
    enum class ProcessThreads
    {
        Audio,     // one audio thread of the host's own (the default)
        Message,   // the message thread, as in an offline render on FL's main thread (DESIGN 6.8.4)
        Rotating,  // successive calls from several threads in turn, never two at once (FL's
                   // multithreaded mixer, DESIGN 10.1)
    };

    enum class LifecycleCall
    {
        GetState,
        SetState,
        SetupProcessing,
        SetActive,
        SetProcessing,
        Custom,
    };

    [[nodiscard]] const char* lifecycleCallName(LifecycleCall call) noexcept;

    struct ScheduledCall
    {
        std::size_t atCall = 0;
        CallThread thread = CallThread::worker();
        LifecycleCall call = LifecycleCall::GetState;
        bool waited = false;
        std::size_t repeatUntil = 0;           // > atCall: repeat until process() reaches this call
        std::optional<PluginState> state;      // SetState: this state, or the last one any getState took
        Setup setup;                           // SetupProcessing
        bool flag = true;                      // SetActive, SetProcessing
        std::function<void(FakeHost&)> custom; // Custom
        std::string label;
    };

    struct Pause
    {
        std::size_t atCall = 0;
        std::chrono::milliseconds gap{0};
    };

    class ThreadPlan
    {
    public:
        // --- Where process() runs.

        ThreadPlan& processOnAudioThread();
        ThreadPlan& processOnMessageThread();
        ThreadPlan& processOnRotatingThreads(int threads);

        // --- Calls made before the plan's call atCall, on the given thread.

        ThreadPlan& getState(std::size_t atCall, CallThread on = CallThread::worker());
        // Restores the last state any getState took (this run's or an earlier one).
        ThreadPlan& setState(std::size_t atCall, CallThread on = CallThread::worker());
        ThreadPlan& setState(std::size_t atCall, PluginState state, CallThread on = CallThread::worker());
        // setupProcessing() with this setup's sample rate, block size and mode.
        ThreadPlan& setupProcessing(std::size_t atCall, const Setup& setup, CallThread on = CallThread::worker());
        ThreadPlan& setActive(std::size_t atCall, bool active, CallThread on = CallThread::worker());
        ThreadPlan& setProcessing(std::size_t atCall, bool processing, CallThread on = CallThread::worker());
        // Anything else: fn gets the host and makes its own calls.
        ThreadPlan& call(std::size_t atCall, std::string label, std::function<void(FakeHost&)> fn,
                         CallThread on = CallThread::worker());
        // No process() call for this long before the call atCall (a gap in the host's calls).
        ThreadPlan& pause(std::size_t atCall, std::chrono::milliseconds gap);

        // --- Changes to the call added last.

        // The audio thread waits for it before making the call atCall.
        ThreadPlan& waited();
        // It is made again and again until process() reaches the call `untilCall`.
        ThreadPlan& repeatedUntil(std::size_t untilCall);
        ThreadPlan& labelled(std::string label);

        // --- What the plan is.

        [[nodiscard]] ProcessThreads processThreads() const noexcept { return processThreads_; }
        [[nodiscard]] int rotatingThreads() const noexcept { return rotatingThreads_; }
        [[nodiscard]] const std::vector<ScheduledCall>& calls() const noexcept { return calls_; }
        [[nodiscard]] const std::vector<Pause>& pauses() const noexcept { return pauses_; }
        // How many worker threads the calls name (the highest index + 1).
        [[nodiscard]] int workerCount() const noexcept;
        [[nodiscard]] bool empty() const noexcept { return calls_.empty() && pauses_.empty(); }

    private:
        ThreadPlan& add(ScheduledCall call);
        ScheduledCall& last();

        ProcessThreads processThreads_ = ProcessThreads::Audio;
        int rotatingThreads_ = 1;
        std::vector<ScheduledCall> calls_;
        std::vector<Pause> pauses_;
    };
}
