#include "selftest/MockPlugin.h"

#include "pluginterfaces/base/ibstream.h"
#include "pluginterfaces/vst/ivstevents.h"
#include "pluginterfaces/vst/ivstparameterchanges.h"
#include "pluginterfaces/vst/vstspeaker.h"

#include <algorithm>
#include <chrono>
#include <cstring>

namespace spool::fakehost::selftest
{
    using namespace Steinberg;
    using namespace Steinberg::Vst;

    namespace
    {
        bool readExactly(IBStream* stream, void* buffer, int32 size)
        {
            int32 read = 0;
            return stream->read(buffer, size, &read) == kResultOk && read == size;
        }

        bool writeExactly(IBStream* stream, const void* buffer, int32 size)
        {
            int32 written = 0;
            return stream->write(const_cast<void*>(buffer), size, &written) == kResultOk && written == size;
        }
    }

    // --- MockLog ----------------------------------------------------------------------------------------

    void MockLog::record(std::string call)
    {
        std::scoped_lock lock(mutex);
        calls.push_back({std::move(call), std::this_thread::get_id(), processCount.load()});
    }

    std::vector<CallLog> MockLog::callsNamed(const std::string& call)
    {
        std::scoped_lock lock(mutex);
        std::vector<CallLog> out;
        std::copy_if(calls.begin(), calls.end(), std::back_inserter(out), [&](const CallLog& c) { return c.call == call; });
        return out;
    }

    std::vector<ProcessLog> MockLog::processCalls()
    {
        std::scoped_lock lock(mutex);
        return process;
    }

    // --- MockProcessor ----------------------------------------------------------------------------------

    MockProcessor::MockProcessor(std::shared_ptr<MockLog> log) : log_(std::move(log))
    {
    }

    tresult PLUGIN_API MockProcessor::initialize(FUnknown* context)
    {
        const tresult result = AudioEffect::initialize(context);
        if (result != kResultOk)
            return result;
        addAudioInput(STR16("In"), SpeakerArr::kStereo);
        addAudioOutput(STR16("Out"), SpeakerArr::kStereo);
        addEventInput(STR16("Notes"), 1);
        log_->record("initialize");
        return kResultOk;
    }

    tresult PLUGIN_API MockProcessor::terminate()
    {
        log_->record("terminate");
        return AudioEffect::terminate();
    }

    tresult PLUGIN_API MockProcessor::setupProcessing(ProcessSetup& setup)
    {
        log_->record("setupProcessing");
        return AudioEffect::setupProcessing(setup);
    }

    tresult PLUGIN_API MockProcessor::setActive(TBool state)
    {
        if (const int ms = log_->setActiveSleepMs.load(); ms > 0)
            std::this_thread::sleep_for(std::chrono::milliseconds(ms));
        log_->record(state ? "setActive(true)" : "setActive(false)");
        return AudioEffect::setActive(state);
    }

    tresult PLUGIN_API MockProcessor::setProcessing(TBool state)
    {
        log_->record(state ? "setProcessing(true)" : "setProcessing(false)");
        return kResultOk;
    }

    tresult PLUGIN_API MockProcessor::process(ProcessData& data)
    {
        const int now = ++log_->inProcess;
        int most = log_->mostAtOnce.load();
        while (now > most && !log_->mostAtOnce.compare_exchange_weak(most, now))
        {
        }
        const std::int64_t index = log_->processCount.load();

        if (index == log_->holdProcessAt.load())
        {
            const auto giveUp = std::chrono::steady_clock::now() + std::chrono::seconds(5);
            while (!log_->getStateStarted.load() && std::chrono::steady_clock::now() < giveUp)
                std::this_thread::sleep_for(std::chrono::microseconds(100));
            log_->heldUntilGetState = log_->getStateStarted.load();
        }

        ProcessLog entry;
        entry.numSamples = data.numSamples;
        entry.numInputs = data.numInputs;
        entry.numOutputs = data.numOutputs;
        entry.processMode = data.processMode;
        entry.hasContext = data.processContext != nullptr;
        if (data.processContext != nullptr)
            entry.context = *data.processContext;
        entry.thread = std::this_thread::get_id();
        if (IParameterChanges* changes = data.inputParameterChanges)
        {
            for (int32 q = 0; q < changes->getParameterCount(); ++q)
            {
                IParamValueQueue* queue = changes->getParameterData(q);
                for (int32 p = 0; queue != nullptr && p < queue->getPointCount(); ++p)
                {
                    int32 offset = 0;
                    ParamValue value = 0.0;
                    if (queue->getPoint(p, offset, value) == kResultOk)
                    {
                        entry.params.emplace_back(queue->getParameterId(), offset, value);
                        if (queue->getParameterId() == kGainId)
                            gain_ = value;
                    }
                }
            }
        }
        if (IEventList* events = data.inputEvents)
        {
            for (int32 e = 0; e < events->getEventCount(); ++e)
            {
                Event event{};
                if (events->getEvent(e, event) == kResultOk)
                    entry.events.push_back(event);
            }
        }

        // The main bus passes through.
        if (data.numSamples > 0 && data.numInputs > 0 && data.numOutputs > 0)
        {
            const AudioBusBuffers& in = data.inputs[0];
            AudioBusBuffers& out = data.outputs[0];
            for (int32 c = 0; c < std::min(in.numChannels, out.numChannels); ++c)
                if (in.channelBuffers32[c] != out.channelBuffers32[c])
                    std::memcpy(out.channelBuffers32[c], in.channelBuffers32[c], sizeof(float) * static_cast<std::size_t>(data.numSamples));
        }

        // Misbehaviour on request.
        if (index == log_->nonFiniteAt.load() && data.numSamples > 0 && data.numOutputs > 0
            && data.outputs[0].numChannels > 0)
            data.outputs[0].channelBuffers32[0][0] = log_->nonFiniteValue.load();
        const tresult result = index == log_->failProcessAt.load() ? kResultFalse : kResultOk;

        {
            std::scoped_lock lock(log_->mutex);
            log_->process.push_back(std::move(entry));
        }
        ++log_->processCount;
        --log_->inProcess;
        return result;
    }

    tresult PLUGIN_API MockProcessor::getState(IBStream* state)
    {
        log_->getStateStarted = true;
        log_->record("getState");
        if (const int ms = log_->getStateSleepMs.load(); ms > 0)
            std::this_thread::sleep_for(std::chrono::milliseconds(ms));
        const double gain = gain_.load();
        return writeExactly(state, "MOCK", 4) && writeExactly(state, &gain, sizeof(gain)) ? kResultOk : kResultFalse;
    }

    tresult PLUGIN_API MockProcessor::setState(IBStream* state)
    {
        log_->record("setState");
        char magic[4] = {};
        double gain = 0.0;
        if (!readExactly(state, magic, 4) || std::memcmp(magic, "MOCK", 4) != 0 || !readExactly(state, &gain, sizeof(gain)))
            return kResultFalse;
        gain_ = gain;
        return kResultOk;
    }

    // --- MockController ---------------------------------------------------------------------------------

    MockController::MockController(std::shared_ptr<MockLog> log) : log_(std::move(log))
    {
    }

    tresult PLUGIN_API MockController::initialize(FUnknown* context)
    {
        const tresult result = EditController::initialize(context);
        if (result != kResultOk)
            return result;
        parameters.addParameter(STR16("Gain"), nullptr, 0, 0.5, ParameterInfo::kCanAutomate, static_cast<int32>(kGainId));
        log_->record("controller.initialize");
        return kResultOk;
    }

    tresult PLUGIN_API MockController::terminate()
    {
        log_->record("controller.terminate");
        return EditController::terminate();
    }

    tresult PLUGIN_API MockController::setComponentState(IBStream* state)
    {
        log_->record("setComponentState");
        char magic[4] = {};
        double gain = 0.0;
        if (readExactly(state, magic, 4) && std::memcmp(magic, "MOCK", 4) == 0 && readExactly(state, &gain, sizeof(gain)))
            setParamNormalized(kGainId, gain);
        if (IComponentHandler* handler = getComponentHandler())
            handler->restartComponent(kParamValuesChanged);
        return kResultOk;
    }

    tresult PLUGIN_API MockController::getState(IBStream* state)
    {
        log_->record("controller.getState");
        ++states_;
        return writeExactly(state, "CTRL", 4) && writeExactly(state, &states_, sizeof(states_)) ? kResultOk : kResultFalse;
    }

    tresult PLUGIN_API MockController::setState(IBStream* state)
    {
        log_->record("controller.setState");
        char magic[4] = {};
        std::int32_t count = 0;
        if (!readExactly(state, magic, 4) || std::memcmp(magic, "CTRL", 4) != 0 || !readExactly(state, &count, sizeof(count)))
            return kResultFalse;
        return kResultOk;
    }

    void MockController::edit(double value)
    {
        beginEdit(kGainId);
        setParamNormalized(kGainId, value);
        performEdit(kGainId, value);
        endEdit(kGainId);
    }

    // --- Making one -------------------------------------------------------------------------------------

    MockPlugin makeMockPlugin(std::shared_ptr<MockLog> log)
    {
        MockPlugin plugin;
        auto* processor = new MockProcessor(log);
        plugin.component = owned(static_cast<IComponent*>(processor));
        auto* controller = new MockController(log);
        plugin.controller = owned(static_cast<IEditController*>(controller));
        plugin.controllerObject = controller;
        return plugin;
    }
}
