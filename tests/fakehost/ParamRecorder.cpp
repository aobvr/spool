#include "fakehost/ParamRecorder.h"

#include "fakehost/HostObjects.h"

#include <algorithm>

namespace spool::fakehost
{
    using namespace Steinberg;

    const char* paramEventName(ParamEvent::Kind kind) noexcept
    {
        switch (kind)
        {
        case ParamEvent::Kind::BeginEdit: return "beginEdit";
        case ParamEvent::Kind::PerformEdit: return "performEdit";
        case ParamEvent::Kind::EndEdit: return "endEdit";
        case ParamEvent::Kind::RestartComponent: return "restartComponent";
        case ParamEvent::Kind::SetDirty: return "setDirty";
        case ParamEvent::Kind::RequestOpenEditor: return "requestOpenEditor";
        case ParamEvent::Kind::StartGroupEdit: return "startGroupEdit";
        case ParamEvent::Kind::FinishGroupEdit: return "finishGroupEdit";
        }
        return "?";
    }

    ParamRecorder::ParamRecorder() = default;

    void ParamRecorder::record(ParamEvent event)
    {
        event.thread = threadLabel();
        event.ms = nowMs();
        std::scoped_lock lock(mutex_);
        event.onMessageThread = std::this_thread::get_id() == messageThread_;
        if (event.kind == ParamEvent::Kind::PerformEdit && forward_)
            pending_.emplace_back(event.id, event.value);
        events_.push_back(std::move(event));
    }

    tresult PLUGIN_API ParamRecorder::beginEdit(Vst::ParamID id)
    {
        record({ParamEvent::Kind::BeginEdit, id});
        return kResultOk;
    }

    tresult PLUGIN_API ParamRecorder::performEdit(Vst::ParamID id, Vst::ParamValue value)
    {
        record({ParamEvent::Kind::PerformEdit, id, value});
        return kResultOk;
    }

    tresult PLUGIN_API ParamRecorder::endEdit(Vst::ParamID id)
    {
        record({ParamEvent::Kind::EndEdit, id});
        return kResultOk;
    }

    tresult PLUGIN_API ParamRecorder::restartComponent(int32 flags)
    {
        ParamEvent event;
        event.kind = ParamEvent::Kind::RestartComponent;
        event.flags = flags;
        record(std::move(event));

        Vst::IEditController* controller = nullptr;
        bool readBack = false;
        {
            std::scoped_lock lock(mutex_);
            controller = controller_;
            readBack = readBack_;
        }
        if (readBack && controller != nullptr && (flags & Vst::kParamValuesChanged) != 0)
        {
            // Live reads every value back from the controller after a values-changed notice. The lock
            // is not held here: the controller may call back into this handler.
            ReadBack values;
            const int32 count = controller->getParameterCount();
            for (int32 i = 0; i < count; ++i)
            {
                Vst::ParameterInfo info{};
                if (controller->getParameterInfo(i, info) == kResultOk)
                    values.values.emplace_back(info.id, controller->getParamNormalized(info.id));
            }
            values.thread = threadLabel();
            values.ms = nowMs();
            std::scoped_lock lock(mutex_);
            values.onMessageThread = std::this_thread::get_id() == messageThread_;
            readBacks_.push_back(std::move(values));
        }
        return kResultOk;
    }

    tresult PLUGIN_API ParamRecorder::setDirty(TBool state)
    {
        ParamEvent event;
        event.kind = ParamEvent::Kind::SetDirty;
        event.value = state ? 1.0 : 0.0;
        record(std::move(event));
        return kResultOk;
    }

    tresult PLUGIN_API ParamRecorder::requestOpenEditor(FIDString)
    {
        record({ParamEvent::Kind::RequestOpenEditor});
        return kResultFalse;  // the fake host has no editor windows
    }

    tresult PLUGIN_API ParamRecorder::startGroupEdit()
    {
        record({ParamEvent::Kind::StartGroupEdit});
        return kResultOk;
    }

    tresult PLUGIN_API ParamRecorder::finishGroupEdit()
    {
        record({ParamEvent::Kind::FinishGroupEdit});
        return kResultOk;
    }

    void ParamRecorder::readBackAfterValuesChanged(bool on)
    {
        std::scoped_lock lock(mutex_);
        readBack_ = on;
    }

    void ParamRecorder::forwardEdits(bool on)
    {
        std::scoped_lock lock(mutex_);
        forward_ = on;
        if (!on)
            pending_.clear();
    }

    std::vector<ParamEvent> ParamRecorder::events() const
    {
        std::scoped_lock lock(mutex_);
        return events_;
    }

    std::size_t ParamRecorder::count(ParamEvent::Kind kind) const
    {
        std::scoped_lock lock(mutex_);
        return static_cast<std::size_t>(
            std::count_if(events_.begin(), events_.end(), [kind](const ParamEvent& e) { return e.kind == kind; }));
    }

    std::size_t ParamRecorder::restarts(std::int32_t mask) const
    {
        std::scoped_lock lock(mutex_);
        return static_cast<std::size_t>(std::count_if(events_.begin(), events_.end(), [mask](const ParamEvent& e) {
            return e.kind == ParamEvent::Kind::RestartComponent && (e.flags & mask) == mask;
        }));
    }

    std::size_t ParamRecorder::offMessageThread() const
    {
        std::scoped_lock lock(mutex_);
        return static_cast<std::size_t>(
            std::count_if(events_.begin(), events_.end(), [](const ParamEvent& e) { return !e.onMessageThread; }));
    }

    std::vector<ReadBack> ParamRecorder::readBacks() const
    {
        std::scoped_lock lock(mutex_);
        return readBacks_;
    }

    void ParamRecorder::clear()
    {
        std::scoped_lock lock(mutex_);
        events_.clear();
        readBacks_.clear();
        pending_.clear();
    }

    std::vector<std::pair<Vst::ParamID, double>> ParamRecorder::takeEdits()
    {
        std::scoped_lock lock(mutex_);
        std::vector<std::pair<Vst::ParamID, double>> out;
        out.swap(pending_);
        return out;
    }

    void ParamRecorder::attach(Vst::IEditController* controller, std::thread::id messageThread)
    {
        std::scoped_lock lock(mutex_);
        controller_ = controller;
        messageThread_ = messageThread;
    }

    void ParamRecorder::detach()
    {
        std::scoped_lock lock(mutex_);
        controller_ = nullptr;
    }
}
