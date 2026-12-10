#pragma once

// An in-process VST3 plugin for the fake host's own tests, built on the SDK's AudioEffect and
// EditController: stereo in and out, one event input and one parameter. It records every call with
// its thread, passes the audio through, and has a few switches that make threading tests
// deterministic, and others that make it misbehave on request, so the tests can show that the host's
// error detectors catch what they are for. No bundle is needed, so these tests check the harness itself.

#include "pluginterfaces/vst/ivstevents.h"
#include "pluginterfaces/vst/ivstprocesscontext.h"
#include "public.sdk/source/vst/vstaudioeffect.h"
#include "public.sdk/source/vst/vsteditcontroller.h"

#include <atomic>
#include <cstdint>
#include <limits>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

namespace spool::fakehost::selftest
{
    inline constexpr Steinberg::Vst::ParamID kGainId = 1;

    struct ProcessLog
    {
        std::int32_t numSamples = 0;
        std::int32_t numInputs = 0;
        std::int32_t numOutputs = 0;
        std::int32_t processMode = 0;
        bool hasContext = false;
        Steinberg::Vst::ProcessContext context{};
        std::vector<std::tuple<Steinberg::Vst::ParamID, std::int32_t, double>> params;  // id, offset, value
        std::vector<Steinberg::Vst::Event> events;
        std::thread::id thread;
    };

    struct CallLog
    {
        std::string call;
        std::thread::id thread;
        std::int64_t processCallsBefore = 0;  // process() calls made before it
    };

    // What the mock saw, shared with the test; and the switches.
    struct MockLog
    {
        std::mutex mutex;
        std::vector<ProcessLog> process;
        std::vector<CallLog> calls;
        std::atomic<std::int64_t> processCount{0};
        std::atomic<int> inProcess{0};
        std::atomic<int> mostAtOnce{0};  // the most process() calls running at the same time

        std::atomic<bool> getStateStarted{false};
        std::atomic<std::int64_t> holdProcessAt{-1};  // this process() call waits (up to 5 s) for a getState to start
        std::atomic<bool> heldUntilGetState{false};   // and it saw one start
        std::atomic<int> getStateSleepMs{0};
        std::atomic<int> setActiveSleepMs{0};

        // Misbehaviour on request (process() calls are counted from 0, flush calls included).
        std::atomic<std::int64_t> failProcessAt{-1};  // this process() call returns kResultFalse
        std::atomic<std::int64_t> nonFiniteAt{-1};    // this process() call writes nonFiniteValue over the first
        std::atomic<float> nonFiniteValue{std::numeric_limits<float>::quiet_NaN()};  // sample of output channel 0

        void record(std::string call);
        [[nodiscard]] std::vector<CallLog> callsNamed(const std::string& call);
        [[nodiscard]] std::vector<ProcessLog> processCalls();
    };

    class MockProcessor final : public Steinberg::Vst::AudioEffect
    {
    public:
        explicit MockProcessor(std::shared_ptr<MockLog> log);

        Steinberg::tresult PLUGIN_API initialize(Steinberg::FUnknown* context) override;
        Steinberg::tresult PLUGIN_API terminate() override;
        Steinberg::tresult PLUGIN_API setupProcessing(Steinberg::Vst::ProcessSetup& setup) override;
        Steinberg::tresult PLUGIN_API setActive(Steinberg::TBool state) override;
        Steinberg::tresult PLUGIN_API setProcessing(Steinberg::TBool state) override;
        Steinberg::tresult PLUGIN_API process(Steinberg::Vst::ProcessData& data) override;
        Steinberg::tresult PLUGIN_API getState(Steinberg::IBStream* state) override;
        Steinberg::tresult PLUGIN_API setState(Steinberg::IBStream* state) override;

    private:
        std::shared_ptr<MockLog> log_;
        std::atomic<double> gain_{0.5};
    };

    class MockController final : public Steinberg::Vst::EditController
    {
    public:
        explicit MockController(std::shared_ptr<MockLog> log);

        Steinberg::tresult PLUGIN_API initialize(Steinberg::FUnknown* context) override;
        Steinberg::tresult PLUGIN_API terminate() override;
        Steinberg::tresult PLUGIN_API setComponentState(Steinberg::IBStream* state) override;
        Steinberg::tresult PLUGIN_API getState(Steinberg::IBStream* state) override;
        Steinberg::tresult PLUGIN_API setState(Steinberg::IBStream* state) override;

        // A gesture from the plugin's editor: beginEdit, performEdit and endEdit to the host.
        void edit(double value);

    private:
        std::shared_ptr<MockLog> log_;
        std::int32_t states_ = 0;
    };

    struct MockPlugin
    {
        Steinberg::IPtr<Steinberg::Vst::IComponent> component;
        Steinberg::IPtr<Steinberg::Vst::IEditController> controller;
        MockController* controllerObject = nullptr;  // valid while the host holds the plugin
    };

    // A component and a controller sharing `log`, not yet initialised (FakeHost::attach does that).
    [[nodiscard]] MockPlugin makeMockPlugin(std::shared_ptr<MockLog> log);
}
