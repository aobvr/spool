#include "fakehost/ThreadPlan.h"

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace spool::fakehost
{
    std::string CallThread::name() const
    {
        switch (role)
        {
        case Role::Message: return "message";
        case Role::Audio: return "audio";
        case Role::Worker: return "worker " + std::to_string(index);
        }
        return "?";
    }

    const char* lifecycleCallName(LifecycleCall call) noexcept
    {
        switch (call)
        {
        case LifecycleCall::GetState: return "getState";
        case LifecycleCall::SetState: return "setState";
        case LifecycleCall::SetupProcessing: return "setupProcessing";
        case LifecycleCall::SetActive: return "setActive";
        case LifecycleCall::SetProcessing: return "setProcessing";
        case LifecycleCall::Custom: return "custom";
        }
        return "?";
    }

    ThreadPlan& ThreadPlan::processOnAudioThread()
    {
        processThreads_ = ProcessThreads::Audio;
        rotatingThreads_ = 1;
        return *this;
    }

    ThreadPlan& ThreadPlan::processOnMessageThread()
    {
        processThreads_ = ProcessThreads::Message;
        rotatingThreads_ = 1;
        return *this;
    }

    ThreadPlan& ThreadPlan::processOnRotatingThreads(int threads)
    {
        if (threads < 1)
            throw std::invalid_argument("ThreadPlan::processOnRotatingThreads: need at least one thread");
        processThreads_ = ProcessThreads::Rotating;
        rotatingThreads_ = threads;
        return *this;
    }

    ThreadPlan& ThreadPlan::add(ScheduledCall call)
    {
        if (call.thread.role == CallThread::Role::Worker && call.thread.index < 0)
            throw std::invalid_argument("ThreadPlan: worker numbers start at 0");
        if (call.label.empty())
            call.label = std::string(lifecycleCallName(call.call)) + " on " + call.thread.name() + " at call "
                         + std::to_string(call.atCall);
        calls_.push_back(std::move(call));
        return *this;
    }

    ScheduledCall& ThreadPlan::last()
    {
        if (calls_.empty())
            throw std::logic_error("ThreadPlan: no call to change");
        return calls_.back();
    }

    ThreadPlan& ThreadPlan::getState(std::size_t atCall, CallThread on)
    {
        ScheduledCall call;
        call.atCall = atCall;
        call.thread = on;
        call.call = LifecycleCall::GetState;
        return add(std::move(call));
    }

    ThreadPlan& ThreadPlan::setState(std::size_t atCall, CallThread on)
    {
        ScheduledCall call;
        call.atCall = atCall;
        call.thread = on;
        call.call = LifecycleCall::SetState;
        return add(std::move(call));
    }

    ThreadPlan& ThreadPlan::setState(std::size_t atCall, PluginState state, CallThread on)
    {
        ScheduledCall call;
        call.atCall = atCall;
        call.thread = on;
        call.call = LifecycleCall::SetState;
        call.state = std::move(state);
        return add(std::move(call));
    }

    ThreadPlan& ThreadPlan::setupProcessing(std::size_t atCall, const Setup& setup, CallThread on)
    {
        ScheduledCall call;
        call.atCall = atCall;
        call.thread = on;
        call.call = LifecycleCall::SetupProcessing;
        call.setup = setup;
        return add(std::move(call));
    }

    ThreadPlan& ThreadPlan::setActive(std::size_t atCall, bool active, CallThread on)
    {
        ScheduledCall call;
        call.atCall = atCall;
        call.thread = on;
        call.call = LifecycleCall::SetActive;
        call.flag = active;
        return add(std::move(call));
    }

    ThreadPlan& ThreadPlan::setProcessing(std::size_t atCall, bool processing, CallThread on)
    {
        ScheduledCall call;
        call.atCall = atCall;
        call.thread = on;
        call.call = LifecycleCall::SetProcessing;
        call.flag = processing;
        return add(std::move(call));
    }

    ThreadPlan& ThreadPlan::call(std::size_t atCall, std::string label, std::function<void(FakeHost&)> fn, CallThread on)
    {
        if (!fn)
            throw std::invalid_argument("ThreadPlan::call: no function");
        ScheduledCall call;
        call.atCall = atCall;
        call.thread = on;
        call.call = LifecycleCall::Custom;
        call.custom = std::move(fn);
        call.label = std::move(label);
        return add(std::move(call));
    }

    ThreadPlan& ThreadPlan::pause(std::size_t atCall, std::chrono::milliseconds gap)
    {
        if (gap.count() < 0)
            throw std::invalid_argument("ThreadPlan::pause: the gap must not be negative");
        pauses_.push_back({atCall, gap});
        return *this;
    }

    ThreadPlan& ThreadPlan::waited()
    {
        ScheduledCall& call = last();
        if (call.repeatUntil > call.atCall)
            throw std::invalid_argument("ThreadPlan::waited: a repeating call cannot be waited for");
        call.waited = true;
        return *this;
    }

    ThreadPlan& ThreadPlan::repeatedUntil(std::size_t untilCall)
    {
        ScheduledCall& call = last();
        if (untilCall <= call.atCall)
            throw std::invalid_argument("ThreadPlan::repeatedUntil: the end must come after the call");
        if (call.waited)
            throw std::invalid_argument("ThreadPlan::repeatedUntil: a waited call cannot repeat");
        call.repeatUntil = untilCall;
        return *this;
    }

    ThreadPlan& ThreadPlan::labelled(std::string label)
    {
        last().label = std::move(label);
        return *this;
    }

    int ThreadPlan::workerCount() const noexcept
    {
        int count = 0;
        for (const ScheduledCall& call : calls_)
            if (call.thread.role == CallThread::Role::Worker)
                count = std::max(count, call.thread.index + 1);
        return count;
    }
}
