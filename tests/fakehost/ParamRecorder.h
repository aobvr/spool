#pragma once

// The fake host's component handler (DESIGN 13.1, 13.4 i; PLAN T1.03): it records every beginEdit,
// performEdit, endEdit, restartComponent and IComponentHandler2 call a plugin's controller makes, with
// the thread it came from. In the Live model it reads every parameter back from the controller after
// each values-changed notice, as Live does after a state load (DESIGN 10.2) [rev-host H3]. Edits are
// also queued for the processor, which a host sends them to in its next process() call.

#include "pluginterfaces/base/funknownimpl.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace spool::fakehost
{
    struct ParamEvent
    {
        enum class Kind
        {
            BeginEdit,
            PerformEdit,
            EndEdit,
            RestartComponent,
            SetDirty,
            RequestOpenEditor,
            StartGroupEdit,
            FinishGroupEdit,
        };

        Kind kind = Kind::PerformEdit;
        Steinberg::Vst::ParamID id = 0;
        double value = 0.0;          // PerformEdit: the value; SetDirty: 1 or 0
        std::int32_t flags = 0;      // RestartComponent: the RestartFlags
        std::string thread{};        // the fake host's name for the calling thread
        bool onMessageThread = false;
        double ms = 0.0;             // on the fake host's clock (nowMs())
    };

    [[nodiscard]] const char* paramEventName(ParamEvent::Kind kind) noexcept;

    // Every parameter's normalised value as read back after a values-changed notice.
    struct ReadBack
    {
        std::vector<std::pair<Steinberg::Vst::ParamID, double>> values;
        std::string thread;
        bool onMessageThread = false;
        double ms = 0.0;
    };

    class ParamRecorder final
        : public Steinberg::U::Implements<
              Steinberg::U::Directly<Steinberg::Vst::IComponentHandler, Steinberg::Vst::IComponentHandler2>>
    {
    public:
        ParamRecorder();

        // --- IComponentHandler
        Steinberg::tresult PLUGIN_API beginEdit(Steinberg::Vst::ParamID id) override;
        Steinberg::tresult PLUGIN_API performEdit(Steinberg::Vst::ParamID id, Steinberg::Vst::ParamValue value) override;
        Steinberg::tresult PLUGIN_API endEdit(Steinberg::Vst::ParamID id) override;
        Steinberg::tresult PLUGIN_API restartComponent(Steinberg::int32 flags) override;

        // --- IComponentHandler2
        Steinberg::tresult PLUGIN_API setDirty(Steinberg::TBool state) override;
        Steinberg::tresult PLUGIN_API requestOpenEditor(Steinberg::FIDString name) override;
        Steinberg::tresult PLUGIN_API startGroupEdit() override;
        Steinberg::tresult PLUGIN_API finishGroupEdit() override;

        // --- Settings

        // The Live model: after each restartComponent with kParamValuesChanged, read every parameter
        // back from the controller (in that call, on its thread).
        void readBackAfterValuesChanged(bool on);
        // Queue every performEdit for the processor (on by default, as hosts do).
        void forwardEdits(bool on);

        // --- What was recorded (thread-safe)

        [[nodiscard]] std::vector<ParamEvent> events() const;
        [[nodiscard]] std::size_t count(ParamEvent::Kind kind) const;
        // RestartComponent calls whose flags include all of mask.
        [[nodiscard]] std::size_t restarts(std::int32_t mask) const;
        // Calls that came from a thread other than the message thread.
        [[nodiscard]] std::size_t offMessageThread() const;
        [[nodiscard]] std::vector<ReadBack> readBacks() const;
        void clear();

        // The edits queued for the processor since the last call, oldest first.
        [[nodiscard]] std::vector<std::pair<Steinberg::Vst::ParamID, double>> takeEdits();

        // --- Set up by FakeHost
        void attach(Steinberg::Vst::IEditController* controller, std::thread::id messageThread);
        void detach();

    private:
        void record(ParamEvent event);

        mutable std::mutex mutex_;
        Steinberg::Vst::IEditController* controller_ = nullptr;  // not owned; FakeHost holds it
        std::thread::id messageThread_;
        bool readBack_ = false;
        bool forward_ = true;
        std::vector<ParamEvent> events_;
        std::vector<ReadBack> readBacks_;
        std::vector<std::pair<Steinberg::Vst::ParamID, double>> pending_;
    };
}
