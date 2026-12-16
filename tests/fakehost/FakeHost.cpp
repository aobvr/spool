#include "fakehost/FakeHost.h"

#include "pluginterfaces/base/funknownimpl.h"
#include "pluginterfaces/vst/ivstevents.h"
#include "pluginterfaces/vst/ivstmessage.h"
#include "pluginterfaces/vst/ivstparameterchanges.h"
#include "pluginterfaces/vst/ivstprocesscontext.h"
#include "pluginterfaces/vst/vstspeaker.h"
#include "public.sdk/source/vst/hosting/eventlist.h"
#include "public.sdk/source/vst/hosting/parameterchanges.h"
#include "public.sdk/source/vst/utility/stringconvert.h"

#if defined(_WIN32)
#include <windows.h>
#include <timeapi.h>
#else
#include <cstdlib>

#include <cstring>

#include <mach-o/dyld.h>
#include <pthread.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <deque>
#include <numbers>
#include <sstream>
#include <stdexcept>

namespace spool::fakehost
{
    using namespace Steinberg;
    namespace Vst = Steinberg::Vst;

    namespace
    {
        std::string executableStem()
        {
#if defined(_WIN32)
            std::wstring path(32768, L'\0');
            const DWORD length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
            path.resize(length);
            return std::filesystem::path(path).stem().string();
#else
            std::uint32_t size = 0;
            _NSGetExecutablePath(nullptr, &size);
            std::string path(size, '\0');
            if (_NSGetExecutablePath(path.data(), &size) != 0)
                return {};
            path.resize(std::strlen(path.c_str()));
            return std::filesystem::path(path).stem().string();
#endif
        }

        std::string toUtf8(const std::filesystem::path& path)
        {
            const std::u8string text = path.u8string();
            return std::string(text.begin(), text.end());
        }

        std::string describe(const Setup& setup)
        {
            std::ostringstream out;
            out << setup.sampleRate << " Hz, " << setup.maxBlock << " samples, " << (setup.offline ? "offline" : "realtime");
            return out.str();
        }

        Vst::SpeakerArrangement arrangementFor(std::int32_t channels)
        {
            return channels == 1 ? Vst::SpeakerArr::kMono : Vst::SpeakerArr::kStereo;
        }

        // A thread with a queue of tasks, owned and joined (DESIGN 6.11's rule holds for the host too).
        class TaskThread
        {
        public:
            explicit TaskThread(std::string label)
                : label_(std::move(label)), thread_([this] { loop(); })
            {
            }

            ~TaskThread()
            {
                {
                    std::scoped_lock lock(mutex_);
                    stopping_ = true;
                }
                wake_.notify_one();
                thread_.join();
            }

            TaskThread(const TaskThread&) = delete;
            TaskThread& operator=(const TaskThread&) = delete;

            void post(std::function<void()> task)
            {
                {
                    std::scoped_lock lock(mutex_);
                    tasks_.push_back(std::move(task));
                }
                wake_.notify_one();
            }

        private:
            void loop()
            {
                setThreadLabel(label_);
                for (;;)
                {
                    std::function<void()> task;
                    {
                        std::unique_lock lock(mutex_);
                        wake_.wait(lock, [this] { return stopping_ || !tasks_.empty(); });
                        if (tasks_.empty())
                            return;  // stopping, and every task has run
                        task = std::move(tasks_.front());
                        tasks_.pop_front();
                    }
                    task();
                }
            }

            std::string label_;
            std::mutex mutex_;
            std::condition_variable wake_;
            std::deque<std::function<void()>> tasks_;
            bool stopping_ = false;
            std::thread thread_;  // last: it starts once everything above exists
        };

        // Raises the system timer resolution to 1 ms for a paced run (per process on Windows 10 2004
        // and later), so sleeping until a block is due is accurate. macOS sleeps to the microsecond
        // already: nothing to raise there.
        class TimerResolution
        {
        public:
            explicit TimerResolution(bool on) : on_(on)
            {
#if defined(_WIN32)
                if (on_)
                    timeBeginPeriod(1);
#else
                static_cast<void>(on_);
#endif
            }
            ~TimerResolution()
            {
#if defined(_WIN32)
                if (on_)
                    timeEndPeriod(1);
#endif
            }
            TimerResolution(const TimerResolution&) = delete;
            TimerResolution& operator=(const TimerResolution&) = delete;

        private:
            bool on_;
        };
    }

    std::string resultName(tresult result)
    {
        switch (result)
        {
        case kResultOk: return "kResultOk";
        case kResultFalse: return "kResultFalse";
        case kNoInterface: return "kNoInterface";
        case kInvalidArgument: return "kInvalidArgument";
        case kNotImplemented: return "kNotImplemented";
        case kInternalError: return "kInternalError";
        case kNotInitialized: return "kNotInitialized";
        case kOutOfMemory: return "kOutOfMemory";
        default: break;
        }
        char text[32];
        std::snprintf(text, sizeof(text), "0x%08X", static_cast<unsigned>(result));
        return text;
    }

    // --- InputSource ------------------------------------------------------------------------------------

    InputSource InputSource::silence()
    {
        return {};
    }

    InputSource InputSource::sine(double hz, double amplitude, double phaseRadians)
    {
        InputSource source;
        source.kind_ = Kind::Sine;
        source.hz_ = hz;
        source.amplitude_ = amplitude;
        source.phase_ = phaseRadians;
        return source;
    }

    InputSource InputSource::buffer(std::vector<std::vector<float>> channels)
    {
        InputSource source;
        source.kind_ = Kind::Buffer;
        source.buffer_ = std::make_shared<const std::vector<std::vector<float>>>(std::move(channels));
        return source;
    }

    InputSource InputSource::generator(Generator generator)
    {
        InputSource source;
        source.kind_ = Kind::Generator;
        source.generator_ = std::move(generator);
        return source;
    }

    void InputSource::fill(std::int64_t start, std::int32_t count, std::int32_t channel, double sampleRate, float* out) const
    {
        switch (kind_)
        {
        case Kind::Silence:
            std::fill(out, out + count, 0.0f);
            break;
        case Kind::Sine:
            for (std::int32_t i = 0; i < count; ++i)
            {
                const double cycles = hz_ * static_cast<double>(start + i) / sampleRate;
                const double fraction = cycles - std::floor(cycles);
                out[i] = static_cast<float>(amplitude_ * std::sin(2.0 * std::numbers::pi * fraction + phase_));
            }
            break;
        case Kind::Buffer:
        {
            const auto& channels = *buffer_;
            if (channels.empty())
            {
                std::fill(out, out + count, 0.0f);
                break;
            }
            const auto& samples = channels[std::min<std::size_t>(static_cast<std::size_t>(channel), channels.size() - 1)];
            for (std::int32_t i = 0; i < count; ++i)
            {
                const std::int64_t n = start + i;
                out[i] = n >= 0 && n < static_cast<std::int64_t>(samples.size()) ? samples[static_cast<std::size_t>(n)] : 0.0f;
            }
            break;
        }
        case Kind::Generator:
            generator_(start, count, channel, out);
            break;
        }
    }

    testaudio::Audio RunResult::audio(double sampleRate) const
    {
        testaudio::Audio audio;
        audio.sampleRate = sampleRate;
        for (const auto& channel : output)
            audio.channels.emplace_back(channel.begin(), channel.end());
        return audio;
    }

    // --- FakeHost: making and unmaking ------------------------------------------------------------------

    FakeHost::FakeHost(HostOptions options)
        : options_(std::move(options)), messageThread_(std::this_thread::get_id()), debugMark_(DebugOutput::mark())
    {
#if !defined(_WIN32)
        // JUCE on macOS posts its messages to the main thread's run loop, which only the process's main thread can
        // run: a fake host made on any other thread would never deliver a plugin's timers or async updates.
        if (pthread_main_np() == 0)
        {
            std::fputs("fake host: on macOS a FakeHost must be made on the process's main thread, which is the "
                       "plugin's message thread\n", stderr);
            std::abort();
        }
#endif
        setThreadLabel("message");
        if (options_.name.empty())
            options_.name = executableStem();
        context_ = owned(new HostContext(options_.name));
        recorder_ = owned(new ParamRecorder());
        recorder_->forwardEdits(options_.forwardEdits);
        recorder_->readBackAfterValuesChanged(options_.readBackAfterValuesChanged);
        if (options_.hangTimeout.count() > 0)
            watchdog_ = std::thread([this] { watchdogLoop(); });
    }

    FakeHost::~FakeHost()
    {
        unload();
        {
            std::scoped_lock lock(watchdogMutex_);
            watchdogStop_ = true;
        }
        watchdogWake_.notify_all();
        if (watchdog_.joinable())
            watchdog_.join();
    }

    FakeHost::InFlightScope::InFlightScope(FakeHost& host, std::string what) : host_(host)
    {
        std::scoped_lock lock(host_.inFlightMutex_);
        id_ = host_.nextInFlight_++;
        host_.inFlight_.emplace(id_, InFlight{std::move(what), threadLabel(), nowMs()});
    }

    FakeHost::InFlightScope::~InFlightScope()
    {
        std::scoped_lock lock(host_.inFlightMutex_);
        host_.inFlight_.erase(id_);
    }

    void FakeHost::watchdogLoop()
    {
        setThreadLabel("watchdog");
        const auto limit = static_cast<double>(options_.hangTimeout.count());
        std::unique_lock lock(watchdogMutex_);
        while (!watchdogStop_)
        {
            watchdogWake_.wait_for(lock, std::chrono::milliseconds(250));
            if (watchdogStop_)
                break;
            std::string report;
            {
                std::scoped_lock inFlightLock(inFlightMutex_);
                const double now = nowMs();
                const bool hung = std::any_of(inFlight_.begin(), inFlight_.end(),
                                              [&](const auto& entry) { return now - entry.second.startMs > limit; });
                if (hung)
                {
                    std::ostringstream out;
                    out << "\nfake host: a call to the plugin has not returned after " << limit / 1000.0
                        << " s: a deadlock or a hang. The process ends here (exit code 3).\nCalls in flight:\n";
                    for (const auto& [id, call] : inFlight_)
                        out << "  " << call.what << " on the " << call.thread << " thread, for "
                            << (now - call.startMs) / 1000.0 << " s\n";
                    report = out.str();
                }
            }
            if (!report.empty())
            {
#if defined(_WIN32)
                std::fputs(report.c_str(), stderr);
                std::fflush(stderr);
                std::fflush(stdout);
                TerminateProcess(GetCurrentProcess(), 3);
#else
                // Straight to the process's own stderr: the debug capture's reader (HostObjects.cpp) would not pass it
                // on before the process ends.
                std::fflush(stdout);
                const int fd = DebugOutput::processStderr();
                for (std::size_t at = 0; at < report.size();)
                {
                    const ssize_t n = ::write(fd, report.data() + at, report.size() - at);
                    if (n <= 0)
                        break;
                    at += static_cast<std::size_t>(n);
                }
                std::_Exit(3);  // no destructors and no atexit handlers: the plugin's threads may be stuck
#endif
            }
        }
    }

    tresult FakeHost::callPlugin(const std::string& what, const std::function<tresult()>& call,
                                 std::initializer_list<tresult> accepted)
    {
        CallRecord record;
        record.call = what;
        record.thread = threadLabel();
        record.onMessageThread = onMessageThread();
        const std::uint64_t startedBefore = processStarted_.load();
        const bool busyBefore = processActive_.load() > 0;
        record.startMs = nowMs();
        tresult result = kResultOk;
        {
            InFlightScope scope(*this, what);
            result = call();
        }
        record.durationMs = nowMs() - record.startMs;
        record.overlappedProcess = busyBefore || processActive_.load() > 0 || processStarted_.load() != startedBefore;
        record.result = result;
        record.ok = std::find(accepted.begin(), accepted.end(), result) != accepted.end();
        {
            std::scoped_lock lock(mutex_);
            calls_.push_back(record);
        }
        if (!record.ok)
            error(what + " returned " + resultName(result) + " on the " + record.thread + " thread");
        return result;
    }

    bool FakeHost::load(const std::filesystem::path& bundle, const LoadOptions& options)
    {
        unload();
        std::error_code ec;
        if (!std::filesystem::exists(bundle, ec))
        {
            error("load: there is no bundle at " + toUtf8(bundle));
            return false;
        }

        std::string why;
        VST3::Hosting::Module::Ptr module;
        {
            InFlightScope scope(*this, "loading the module");
            module = VST3::Hosting::Module::create(toUtf8(bundle), why);
        }
        if (!module)
        {
            error("load: " + toUtf8(bundle) + ": " + why);
            return false;
        }
        module_ = module;

        const VST3::Hosting::PluginFactory& factory = module_->getFactory();
        factory.setHostContext(context_.get());
        std::optional<VST3::Hosting::ClassInfo> chosen;
        for (const auto& info : factory.classInfos())
        {
            if (info.category() == kVstAudioEffectClass && (options.className.empty() || info.name() == options.className))
            {
                chosen = info;
                break;
            }
        }
        if (!chosen)
        {
            error("load: " + toUtf8(bundle) + " has no audio module class"
                  + (options.className.empty() ? std::string() : " named " + options.className));
            module_.reset();
            return false;
        }
        pluginName_ = chosen->name();

        IPtr<Vst::IComponent> component;
        {
            InFlightScope scope(*this, "createInstance (component)");
            component = factory.createInstance<Vst::IComponent>(chosen->ID());
        }
        if (!component)
        {
            error("load: the factory made no component for " + pluginName_);
            module_.reset();
            return false;
        }

        const auto makeController = [this, &factory, component]() -> IPtr<Vst::IEditController> {
            TUID cid{};
            if (component->getControllerClassId(cid) != kResultTrue)
                return nullptr;
            InFlightScope scope(*this, "createInstance (controller)");
            return factory.createInstance<Vst::IEditController>(VST3::UID(cid));
        };
        return attachParts(component, makeController, options);
    }

    bool FakeHost::attach(IPtr<Vst::IComponent> component, IPtr<Vst::IEditController> controller, const LoadOptions& options)
    {
        unload();
        if (!component)
        {
            error("attach: no component");
            return false;
        }
        pluginName_ = "in-process plugin";
        return attachParts(component, [controller] { return controller; }, options);
    }

    bool FakeHost::attachParts(IPtr<Vst::IComponent> component,
                               const std::function<IPtr<Vst::IEditController>()>& makeController,
                               const LoadOptions& options)
    {
        component_ = component;
        if (callPlugin("component.initialize", [&] { return component_->initialize(context_.get()); }, {kResultOk}) != kResultOk)
        {
            component_ = nullptr;
            module_.reset();
            return false;
        }
        bool ok = true;
        processor_ = U::cast<Vst::IAudioProcessor>(component_);
        if (!processor_)
        {
            error("the component has no IAudioProcessor");
            ok = false;
        }

        if (auto single = U::cast<Vst::IEditController>(component_))
        {
            controller_ = single;
            singleComponent_ = true;
        }
        else if (auto controller = makeController())
        {
            if (callPlugin("controller.initialize", [&] { return controller->initialize(context_.get()); }, {kResultOk}) == kResultOk)
                controller_ = controller;
            else
                ok = false;
        }

        if (controller_ && !singleComponent_ && options.connect)
        {
            auto componentPoint = U::cast<Vst::IConnectionPoint>(component_);
            auto controllerPoint = U::cast<Vst::IConnectionPoint>(controller_);
            if (componentPoint && controllerPoint)
            {
                componentProxy_ = owned(new Vst::ConnectionProxy(componentPoint));
                controllerProxy_ = owned(new Vst::ConnectionProxy(controllerPoint));
                ok = callPlugin("connect (component to controller)", [&] { return componentProxy_->connect(controllerPoint); },
                                {kResultTrue}) == kResultOk && ok;
                ok = callPlugin("connect (controller to component)", [&] { return controllerProxy_->connect(componentPoint); },
                                {kResultTrue}) == kResultOk && ok;
            }
        }

        if (controller_)
        {
            recorder_->attach(controller_.get(), messageThread_);
            ok = callPlugin("controller.setComponentHandler",
                            [&] { return controller_->setComponentHandler(recorder_.get()); }, {kResultOk}) == kResultOk && ok;
        }

        if (controller_ && !singleComponent_ && options.syncControllerState)
        {
            auto stream = owned(new MemoryStream({}, options_.sizeableStreams));
            const tresult got = callPlugin("component.getState (for the controller)",
                                           [&] { return component_->getState(stream); },
                                           {kResultOk, kResultFalse, kNotImplemented});
            if (got == kResultOk)
            {
                stream->seek(0, IBStream::kIBSeekSet, nullptr);
                ok = callPlugin("controller.setComponentState", [&] { return controller_->setComponentState(stream); },
                                {kResultOk}) == kResultOk && ok;
            }
        }

        readBuses();
        return ok;
    }

    void FakeHost::unload()
    {
        if (!component_)
        {
            module_.reset();
            return;
        }
        bool active = false;
        bool processing = false;
        {
            std::scoped_lock lock(mutex_);
            active = active_;
            processing = processing_;
        }
        if (processing)
            setProcessing(false);
        if (active)
            setActive(false);

        if (componentProxy_)
            callPlugin("disconnect (component)", [&] { return componentProxy_->disconnect() ? kResultTrue : kResultFalse; },
                       {kResultTrue});
        if (controllerProxy_)
            callPlugin("disconnect (controller)", [&] { return controllerProxy_->disconnect() ? kResultTrue : kResultFalse; },
                       {kResultTrue});
        componentProxy_ = nullptr;
        controllerProxy_ = nullptr;
        recorder_->detach();

        callPlugin("component.terminate", [&] { return component_->terminate(); }, {kResultOk});
        if (controller_ && !singleComponent_)
            callPlugin("controller.terminate", [&] { return controller_->terminate(); }, {kResultOk});

        processor_ = nullptr;
        controller_ = nullptr;
        component_ = nullptr;
        singleComponent_ = false;
        pumpMessages();
        {
            InFlightScope scope(*this, "unloading the module");
            module_.reset();
        }

        inputChannels_.clear();
        outputChannels_.clear();
        inputBuffers_.clear();
        outputBuffers_.clear();
        inputBuses_.clear();
        outputBuses_.clear();
        eventInput_ = false;
        std::scoped_lock lock(mutex_);
        active_ = false;
        processing_ = false;
    }

    // --- Lifecycle ----------------------------------------------------------------------------------------

    void FakeHost::readBuses()
    {
        inputChannels_.clear();
        outputChannels_.clear();
        if (!component_ || !processor_)
            return;
        const auto read = [&](Vst::BusDirection direction, std::vector<std::int32_t>& channels) {
            const int32 count = component_->getBusCount(Vst::kAudio, direction);
            for (int32 i = 0; i < count; ++i)
            {
                Vst::SpeakerArrangement arrangement = 0;
                std::int32_t n = 0;
                if (processor_->getBusArrangement(direction, i, arrangement) == kResultOk)
                {
                    n = Vst::SpeakerArr::getChannelCount(arrangement);
                }
                else
                {
                    Vst::BusInfo info{};
                    if (component_->getBusInfo(Vst::kAudio, direction, i, info) == kResultOk)
                        n = info.channelCount;
                }
                channels.push_back(n);
            }
        };
        read(Vst::kInput, inputChannels_);
        read(Vst::kOutput, outputChannels_);
    }

    bool FakeHost::configureBuses(const Setup& setup)
    {
        if (!component_ || !processor_)
        {
            error("configureBuses: no plugin is loaded");
            return false;
        }
        if (setup.inputChannels < 0 || setup.inputChannels > 2 || setup.outputChannels < 0 || setup.outputChannels > 2)
        {
            error("configureBuses: the fake host sets up 0, 1 or 2 channels per main bus");
            return false;
        }

        const int32 inputs = component_->getBusCount(Vst::kAudio, Vst::kInput);
        const int32 outputs = component_->getBusCount(Vst::kAudio, Vst::kOutput);
        std::vector<Vst::SpeakerArrangement> in(static_cast<std::size_t>(inputs), 0);
        std::vector<Vst::SpeakerArrangement> out(static_cast<std::size_t>(outputs), 0);
        for (int32 i = 0; i < inputs; ++i)
            processor_->getBusArrangement(Vst::kInput, i, in[static_cast<std::size_t>(i)]);
        for (int32 i = 0; i < outputs; ++i)
            processor_->getBusArrangement(Vst::kOutput, i, out[static_cast<std::size_t>(i)]);
        if (inputs > 0 && setup.inputChannels > 0)
            in[0] = arrangementFor(setup.inputChannels);
        if (outputs > 0 && setup.outputChannels > 0)
            out[0] = arrangementFor(setup.outputChannels);

        std::ostringstream what;
        what << "setBusArrangements(" << inputs << " in, " << outputs << " out; main " << setup.inputChannels << " -> "
             << setup.outputChannels << " channels)";
        bool ok = callPlugin(what.str(), [&] {
            return processor_->setBusArrangements(in.empty() ? nullptr : in.data(), inputs,
                                                  out.empty() ? nullptr : out.data(), outputs);
        }, {kResultTrue}) == kResultOk;

        if (inputs > 0)
        {
            const bool on = setup.inputChannels > 0;
            ok = callPlugin(std::string("activateBus(audio input 0, ") + (on ? "on)" : "off)"),
                            [&] { return component_->activateBus(Vst::kAudio, Vst::kInput, 0, on); },
                            {kResultTrue}) == kResultOk && ok;
        }
        if (outputs > 0)
        {
            const bool on = setup.outputChannels > 0;
            ok = callPlugin(std::string("activateBus(audio output 0, ") + (on ? "on)" : "off)"),
                            [&] { return component_->activateBus(Vst::kAudio, Vst::kOutput, 0, on); },
                            {kResultTrue}) == kResultOk && ok;
        }
        eventInput_ = false;
        if (component_->getBusCount(Vst::kEvent, Vst::kInput) > 0)
        {
            eventInput_ = callPlugin("activateBus(event input 0, on)",
                                     [&] { return component_->activateBus(Vst::kEvent, Vst::kInput, 0, true); },
                                     {kResultTrue}) == kResultOk;
            ok = ok && eventInput_;
        }
        readBuses();
        return ok;
    }

    bool FakeHost::setupProcessing(const Setup& setup)
    {
        if (!processor_)
        {
            error("setupProcessing: no plugin is loaded");
            return false;
        }
        Vst::ProcessSetup processSetup{};
        processSetup.processMode = setup.offline ? Vst::kOffline : Vst::kRealtime;
        processSetup.symbolicSampleSize = Vst::kSample32;
        processSetup.maxSamplesPerBlock = setup.maxBlock;
        processSetup.sampleRate = setup.sampleRate;
        callPlugin("canProcessSampleSize(32-bit)", [&] { return processor_->canProcessSampleSize(Vst::kSample32); },
                   {kResultTrue});
        const bool ok = callPlugin("setupProcessing(" + describe(setup) + ")",
                                   [&] { return processor_->setupProcessing(processSetup); }, {kResultOk}) == kResultOk;
        if (ok)
        {
            std::scoped_lock lock(mutex_);
            setup_ = setup;
            offline_ = setup.offline;
            preparedMaxBlock_ = setup.maxBlock;
        }
        return ok;
    }

    bool FakeHost::setActive(bool active)
    {
        if (!component_)
        {
            error("setActive: no plugin is loaded");
            return false;
        }
        const bool ok = callPlugin(active ? "setActive(true)" : "setActive(false)",
                                   [&] { return component_->setActive(active); }, {kResultOk}) == kResultOk;
        if (ok)
        {
            std::scoped_lock lock(mutex_);
            active_ = active;
        }
        return ok;
    }

    bool FakeHost::setProcessing(bool processing)
    {
        if (!processor_)
        {
            error("setProcessing: no plugin is loaded");
            return false;
        }
        // VST3 lets a plugin answer kNotImplemented here.
        const bool ok = callPlugin(processing ? "setProcessing(true)" : "setProcessing(false)",
                                   [&] { return processor_->setProcessing(processing); },
                                   {kResultOk, kNotImplemented}) == kResultOk;
        if (ok)
        {
            std::scoped_lock lock(mutex_);
            processing_ = processing;
        }
        return ok;
    }

    bool FakeHost::prepare(const Setup& setup)
    {
        return configureBuses(setup) && setupProcessing(setup) && setActive(true) && setProcessing(true);
    }

    bool FakeHost::release()
    {
        const bool stopped = setProcessing(false);
        const bool inactive = setActive(false);
        return stopped && inactive;
    }

    Setup FakeHost::setup() const
    {
        std::scoped_lock lock(mutex_);
        return setup_;
    }

    // --- State --------------------------------------------------------------------------------------------

    std::optional<PluginState> FakeHost::getState()
    {
        if (!component_)
        {
            error("getState: no plugin is loaded");
            return std::nullopt;
        }
        auto componentStream = owned(new MemoryStream({}, options_.sizeableStreams));
        if (callPlugin("component.getState", [&] { return component_->getState(componentStream); }, {kResultOk}) != kResultOk)
            return std::nullopt;
        PluginState state;
        state.component = componentStream->bytes();
        if (controller_ && !singleComponent_)
        {
            auto controllerStream = owned(new MemoryStream({}, options_.sizeableStreams));
            const tresult result = callPlugin("controller.getState", [&] { return controller_->getState(controllerStream); },
                                              {kResultOk, kResultFalse, kNotImplemented});
            if (result == kResultOk)
            {
                state.controller = controllerStream->bytes();
                state.hasController = true;
            }
        }
        std::scoped_lock lock(mutex_);
        lastState_ = state;
        return state;
    }

    bool FakeHost::setState(const PluginState& state)
    {
        if (!component_)
        {
            error("setState: no plugin is loaded");
            return false;
        }
        auto componentStream = owned(new MemoryStream(state.component, options_.sizeableStreams));
        bool ok = callPlugin("component.setState", [&] { return component_->setState(componentStream); }, {kResultOk}) == kResultOk;
        if (controller_ && !singleComponent_)
        {
            auto stream = owned(new MemoryStream(state.component, options_.sizeableStreams));
            ok = callPlugin("controller.setComponentState", [&] { return controller_->setComponentState(stream); },
                            {kResultOk}) == kResultOk && ok;
            if (state.hasController)
            {
                auto controllerStream = owned(new MemoryStream(state.controller, options_.sizeableStreams));
                ok = callPlugin("controller.setState", [&] { return controller_->setState(controllerStream); },
                                {kResultOk}) == kResultOk && ok;
            }
        }
        return ok;
    }

    std::optional<PluginState> FakeHost::lastState() const
    {
        std::scoped_lock lock(mutex_);
        return lastState_;
    }

    // --- Parameters and properties ------------------------------------------------------------------------

    std::vector<ParameterInfo> FakeHost::parameters() const
    {
        std::vector<ParameterInfo> out;
        if (!controller_)
            return out;
        const int32 count = controller_->getParameterCount();
        for (int32 i = 0; i < count; ++i)
        {
            Vst::ParameterInfo info{};
            if (controller_->getParameterInfo(i, info) != kResultOk)
                continue;
            out.push_back({info.id, Vst::StringConvert::convert(info.title), Vst::StringConvert::convert(info.shortTitle),
                           Vst::StringConvert::convert(info.units), info.stepCount, info.defaultNormalizedValue, info.flags});
        }
        return out;
    }

    std::optional<ParameterInfo> FakeHost::findParameter(std::string_view title) const
    {
        for (auto& parameter : parameters())
            if (parameter.title == title)
                return parameter;
        return std::nullopt;
    }

    double FakeHost::paramNormalized(std::uint32_t id) const
    {
        return controller_ ? controller_->getParamNormalized(id) : 0.0;
    }

    std::uint32_t FakeHost::latencySamples() const
    {
        return processor_ ? processor_->getLatencySamples() : 0;
    }

    std::uint32_t FakeHost::tailSamples() const
    {
        return processor_ ? processor_->getTailSamples() : 0;
    }

    // --- What happened ------------------------------------------------------------------------------------

    std::vector<CallRecord> FakeHost::calls() const
    {
        std::scoped_lock lock(mutex_);
        return calls_;
    }

    std::vector<std::string> FakeHost::errors() const
    {
        std::scoped_lock lock(mutex_);
        return errors_;
    }

    std::size_t FakeHost::errorCount() const
    {
        std::scoped_lock lock(mutex_);
        return errors_.size();
    }

    void FakeHost::clearErrors()
    {
        std::scoped_lock lock(mutex_);
        errors_.clear();
    }

    void FakeHost::error(const std::string& message)
    {
        std::scoped_lock lock(mutex_);
        errors_.push_back(message);
    }

    std::vector<DebugLine> FakeHost::debugOutput() const
    {
        return DebugOutput::since(debugMark_);
    }

    std::size_t FakeHost::juceAssertions() const
    {
        const auto lines = debugOutput();
        return static_cast<std::size_t>(
            std::count_if(lines.begin(), lines.end(), [](const DebugLine& line) { return isJuceAssertion(line.text); }));
    }

    std::string FakeHost::report() const
    {
        std::ostringstream out;
        out.setf(std::ios::fixed);
        out.precision(3);
        out << "Plugin: " << (pluginName_.empty() ? std::string("(none)") : pluginName_) << "\nHost: " << options_.name << "\n";

        const auto callList = calls();
        out << "\nCalls (" << callList.size() << "):\n";
        for (const CallRecord& call : callList)
            out << "  " << call.startMs << " ms  [" << call.thread << "] " << call.call << " -> " << resultName(call.result)
                << (call.ok ? "" : "  (ERROR)") << (call.overlappedProcess ? "  (while process ran)" : "") << "  "
                << call.durationMs << " ms\n";

        const auto errorList = errors();
        out << "\nErrors (" << errorList.size() << "):\n";
        for (const std::string& e : errorList)
            out << "  " << e << "\n";

        const auto lines = debugOutput();
        out << "\nDebug output (" << lines.size() << " lines):\n";
        for (const DebugLine& line : lines)
            out << "  " << line.ms << " ms  [" << line.thread << "] " << line.text << "\n";

        const auto events = recorder_->events();
        out << "\nParameter events (" << events.size() << "):\n";
        for (const ParamEvent& event : events)
            out << "  " << event.ms << " ms  [" << event.thread << "] " << paramEventName(event.kind) << " id " << event.id
                << " value " << event.value << " flags " << event.flags << "\n";
        return out.str();
    }

    // --- The message thread -------------------------------------------------------------------------------

    void FakeHost::pumpMessages()
    {
        spool::fakehost::pumpMessages();
    }

    void FakeHost::idle(std::chrono::milliseconds duration)
    {
        const auto end = std::chrono::steady_clock::now() + duration;
        while (std::chrono::steady_clock::now() < end)
        {
            pumpMessages();
#if defined(_WIN32)
            MsgWaitForMultipleObjectsEx(0, nullptr, 1, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
#else
            waitForMessages(0.001);
#endif
        }
        pumpMessages();
    }

    // --- Buffers ------------------------------------------------------------------------------------------

    void FakeHost::prepareBuffers(std::int32_t capacity)
    {
        const auto make = [capacity](const std::vector<std::int32_t>& channels, std::vector<BusBuffers>& buffers,
                                     std::vector<Vst::AudioBusBuffers>& buses) {
            buffers.assign(channels.size(), {});
            buses.assign(channels.size(), Vst::AudioBusBuffers{});
            for (std::size_t b = 0; b < channels.size(); ++b)
            {
                BusBuffers& bus = buffers[b];
                bus.channels.assign(static_cast<std::size_t>(channels[b]),
                                    std::vector<float>(static_cast<std::size_t>(std::max(capacity, 1)), 0.0f));
                bus.pointers.clear();
                for (auto& channel : bus.channels)
                    bus.pointers.push_back(channel.data());
                buses[b].numChannels = channels[b];
                buses[b].silenceFlags = 0;
                buses[b].channelBuffers32 = bus.pointers.empty() ? nullptr : bus.pointers.data();
            }
        };
        make(inputChannels_, inputBuffers_, inputBuses_);
        make(outputChannels_, outputBuffers_, outputBuses_);
    }

    // --- Running ------------------------------------------------------------------------------------------

    class FakeHost::Runner
    {
    public:
        Runner(FakeHost& host, const Run& spec, RunResult& result)
            : host_(host), spec_(spec), result_(result), calls_(spec.blocks.calls()),
              scheduled_(spec.threads.calls()), pauses_(spec.threads.pauses())
        {
            std::stable_sort(scheduled_.begin(), scheduled_.end(),
                             [](const ScheduledCall& a, const ScheduledCall& b) { return a.atCall < b.atCall; });
            std::stable_sort(pauses_.begin(), pauses_.end(), [](const Pause& a, const Pause& b) { return a.atCall < b.atCall; });
            automation_ = spec.automation;
            std::stable_sort(automation_.begin(), automation_.end(),
                             [](const ParamPoint& a, const ParamPoint& b) { return a.sample < b.sample; });
            notes_ = spec.notes;
            std::stable_sort(notes_.begin(), notes_.end(), [](const NoteEvent& a, const NoteEvent& b) { return a.sample < b.sample; });
#if defined(_WIN32)
            wake_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
#endif
        }

        ~Runner()
        {
#if defined(_WIN32)
            if (wake_ != nullptr)
                CloseHandle(wake_);
#endif
        }

        Runner(const Runner&) = delete;
        Runner& operator=(const Runner&) = delete;

        void execute()
        {
            const Setup setup = host_.setup();
            sampleRate_ = setup.sampleRate;
            inPlace_ = setup.inPlace;
            cursor_ = spec_.startSample;

            inputParams_ = owned(new Vst::ParameterChanges(16));
            outputParams_ = owned(new Vst::ParameterChanges(16));
            inputEvents_ = owned(new Vst::EventList(static_cast<int32>(std::max<std::size_t>(64, notes_.size()))));
            outputEvents_ = owned(new Vst::EventList(64));

            host_.prepareBuffers(std::max(spec_.blocks.maxSamples(), setup.maxBlock));
            if (spec_.captureOutput && !host_.outputChannels_.empty())
            {
                result_.output.assign(static_cast<std::size_t>(host_.outputChannels_[0]), {});
                for (auto& channel : result_.output)
                    channel.reserve(static_cast<std::size_t>(spec_.blocks.audioSamples()));
            }
            if (inPlace_ && (host_.inputChannels_.empty() || host_.outputChannels_.empty()
                             || host_.inputChannels_[0] != host_.outputChannels_[0]))
            {
                host_.error("run: in-place buffers need a main input and output with the same channels");
                inPlace_ = false;
            }
            if (spec_.transport != nullptr && spec_.transport->sampleRate() != sampleRate_)
                host_.error("run: the transport's sample rate differs from the setup's");

            const ThreadPlan& plan = spec_.threads;
            for (int w = 0; w < plan.workerCount(); ++w)
                workers_.push_back(std::make_unique<TaskThread>("worker " + std::to_string(w)));

            const TimerResolution timer(spec_.pace.speed > 0.0);
            switch (plan.processThreads())
            {
            case ProcessThreads::Message:
                drive();
                break;
            case ProcessThreads::Audio:
                driver_ = std::make_unique<TaskThread>("audio");
                driver_->post([this] { drive(); });
                break;
            case ProcessThreads::Rotating:
                for (int r = 0; r < plan.rotatingThreads(); ++r)
                    rotating_.push_back(std::make_unique<TaskThread>(r == 0 ? std::string("audio") : "audio " + std::to_string(r + 1)));
                driver_ = std::make_unique<TaskThread>("driver");
                driver_->post([this] { drive(); });
                break;
            }

            // The message loop: window messages and the calls planned on the message thread, until
            // the blocks and every scheduled call are done.
            for (;;)
            {
                host_.pumpMessages();
                runMessageTasks();
                if (driverDone_.load() && allScheduledDone())
                    break;
#if defined(_WIN32)
                MsgWaitForMultipleObjectsEx(1, &wake_, 5, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
#else
                waitForMessages(0.005);
#endif
            }
            runMessageTasks();
            driver_.reset();
            rotating_.clear();
            workers_.clear();

            std::scoped_lock lock(doneMutex_);
            for (const auto& state : states_)
                result_.scheduled.push_back(state->record);
        }

    private:
        struct ScheduledState
        {
            ScheduledCallRecord record;
            bool done = false;  // guarded by doneMutex_
        };

        void wakeMain()
        {
#if defined(_WIN32)
            SetEvent(wake_);
#else
            wake_.signal();
#endif
        }

        void postToMessageThread(std::function<void()> task)
        {
            {
                std::scoped_lock lock(queueMutex_);
                messageTasks_.push_back(std::move(task));
            }
            wakeMain();
        }

        void runMessageTasks()
        {
            for (;;)
            {
                std::function<void()> task;
                {
                    std::scoped_lock lock(queueMutex_);
                    if (messageTasks_.empty())
                        return;
                    task = std::move(messageTasks_.front());
                    messageTasks_.pop_front();
                }
                task();
            }
        }

        bool allScheduledDone()
        {
            std::scoped_lock lock(doneMutex_);
            return std::all_of(states_.begin(), states_.end(), [](const auto& state) { return state->done; });
        }

        void drive()
        {
            const bool onMessage = host_.onMessageThread();
            const auto wallStart = std::chrono::steady_clock::now();
            std::size_t nextCall = 0;
            std::size_t nextPause = 0;
            std::int64_t done = 0;  // audio samples processed, for the pace
            for (std::size_t i = 0; i < calls_.size(); ++i)
            {
                position_.store(i);
                while (nextPause < pauses_.size() && pauses_[nextPause].atCall <= i)
                    std::this_thread::sleep_for(pauses_[nextPause++].gap);
                while (nextCall < scheduled_.size() && scheduled_[nextCall].atCall <= i)
                    dispatch(scheduled_[nextCall++]);
                if (spec_.pace.speed > 0.0 && calls_[i].kind == CallKind::Audio)
                {
                    const auto due = wallStart + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                                                     std::chrono::duration<double>(static_cast<double>(done) / sampleRate_
                                                                                   / spec_.pace.speed));
                    std::this_thread::sleep_until(due);
                }
                processCall(i);
                if (calls_[i].kind == CallKind::Audio)
                    done += calls_[i].samples;
                if (onMessage)
                {
                    host_.pumpMessages();
                    runMessageTasks();
                }
            }
            position_.store(calls_.size());
            while (nextCall < scheduled_.size())
                dispatch(scheduled_[nextCall++]);
            driverDone_.store(true);
            wakeMain();
        }

        void dispatch(const ScheduledCall& call)
        {
            auto state = std::make_shared<ScheduledState>();
            state->record.label = call.label;
            state->record.atCall = call.atCall;
            {
                std::scoped_lock lock(doneMutex_);
                states_.push_back(state);
            }

            const bool here = call.thread.role == CallThread::Role::Audio
                              || (call.thread.role == CallThread::Role::Message && host_.onMessageThread());
            bool repeat = call.repeatUntil > call.atCall;
            if (here && repeat)
            {
                host_.error(call.label + ": a repeated call cannot run on the thread that calls process(); made once");
                repeat = false;
            }
            auto task = [this, &call, state, repeat] { runScheduled(call, *state, repeat); };
            if (here)
                task();
            else if (call.thread.role == CallThread::Role::Message)
                postToMessageThread(std::move(task));
            else
                workers_[static_cast<std::size_t>(call.thread.index)]->post(std::move(task));

            if (call.waited)
                waitFor(*state);
        }

        void waitFor(ScheduledState& state)
        {
            std::unique_lock lock(doneMutex_);
            while (!state.done)
            {
                if (host_.onMessageThread())
                {
                    lock.unlock();
                    host_.pumpMessages();
                    runMessageTasks();
                    lock.lock();
                    doneWake_.wait_for(lock, std::chrono::milliseconds(1));
                }
                else
                {
                    doneWake_.wait(lock);
                }
            }
        }

        bool perform(const ScheduledCall& call)
        {
            switch (call.call)
            {
            case LifecycleCall::GetState:
                return host_.getState().has_value();
            case LifecycleCall::SetState:
            {
                const std::optional<PluginState> state = call.state ? call.state : host_.lastState();
                if (!state)
                {
                    host_.error(call.label + ": no state has been taken to restore");
                    return false;
                }
                return host_.setState(*state);
            }
            case LifecycleCall::SetupProcessing:
                return host_.setupProcessing(call.setup);
            case LifecycleCall::SetActive:
                return host_.setActive(call.flag);
            case LifecycleCall::SetProcessing:
                return host_.setProcessing(call.flag);
            case LifecycleCall::Custom:
                try
                {
                    call.custom(host_);
                    return true;
                }
                catch (const std::exception& e)
                {
                    host_.error(call.label + " threw: " + e.what());
                    return false;
                }
            }
            return false;
        }

        void runScheduled(const ScheduledCall& call, ScheduledState& state, bool repeat)
        {
            ScheduledCallRecord record = state.record;
            record.thread = threadLabel();
            record.startMs = nowMs();
            const std::uint64_t startedBefore = host_.processStarted_.load();
            bool overlapped = host_.processActive_.load() > 0;
            bool ok = true;
            do
            {
                ok = perform(call) && ok;
                ++record.repetitions;
                overlapped = overlapped || host_.processActive_.load() > 0;
            } while (repeat && position_.load() < call.repeatUntil && !driverDone_.load());
            record.ok = ok;
            record.overlappedProcess = overlapped || host_.processStarted_.load() != startedBefore;
            record.endMs = nowMs();
            {
                std::scoped_lock lock(doneMutex_);
                state.record = std::move(record);
                state.done = true;
            }
            doneWake_.notify_all();
            wakeMain();
        }

        void processCall(std::size_t index)
        {
            if (rotating_.empty())
            {
                processOne(index);
                return;
            }
            // Successive calls from the threads in turn; never two at once.
            TaskThread& thread = *rotating_[index % rotating_.size()];
            std::mutex m;
            std::condition_variable cv;
            bool finished = false;
            thread.post([&] {
                processOne(index);
                {
                    std::scoped_lock lock(m);
                    finished = true;
                }
                cv.notify_one();
            });
            std::unique_lock lock(m);
            cv.wait(lock, [&] { return finished; });
        }

        void processOne(std::size_t index)
        {
            const PlannedCall& call = calls_[index];
            const bool audio = call.kind == CallKind::Audio;
            const bool buses = audio || call.kind == CallKind::EmptyWithBuses;
            const std::int32_t n = audio || call.kind == CallKind::NoBuses ? call.samples : 0;

            Vst::ProcessData data{};
            data.processMode = host_.offline_.load() ? Vst::kOffline : Vst::kRealtime;
            data.symbolicSampleSize = Vst::kSample32;
            data.numSamples = n;

            if (buses)
            {
                for (std::size_t b = 0; b < host_.inputBuffers_.size(); ++b)
                {
                    auto& bus = host_.inputBuffers_[b];
                    for (std::size_t c = 0; c < bus.channels.size(); ++c)
                    {
                        float* samples = bus.channels[c].data();
                        if (audio && b == 0)
                            spec_.input.fill(cursor_, n, static_cast<std::int32_t>(c), sampleRate_, samples);
                        else if (audio)
                            std::fill(samples, samples + n, 0.0f);
                    }
                    host_.inputBuses_[b].silenceFlags = 0;
                }
                for (std::size_t b = 0; b < host_.outputBuffers_.size(); ++b)
                {
                    auto& bus = host_.outputBuffers_[b];
                    if (audio && !(inPlace_ && b == 0))
                        for (auto& channel : bus.channels)
                            std::fill(channel.begin(), channel.begin() + n, 0.0f);
                    host_.outputBuses_[b].silenceFlags = 0;
                    host_.outputBuses_[b].channelBuffers32 =
                        inPlace_ && b == 0 ? host_.inputBuffers_[0].pointers.data()
                                           : (bus.pointers.empty() ? nullptr : bus.pointers.data());
                }
                data.numInputs = static_cast<int32>(host_.inputBuses_.size());
                data.inputs = host_.inputBuses_.empty() ? nullptr : host_.inputBuses_.data();
                data.numOutputs = static_cast<int32>(host_.outputBuses_.size());
                data.outputs = host_.outputBuses_.empty() ? nullptr : host_.outputBuses_.data();
            }

            // The context at the block's first sample.
            Vst::ProcessContext context{};
            if (spec_.transport != nullptr)
            {
                context = spec_.transport->context(cursor_, host_.continuousSamples_);
                data.processContext = &context;
            }

            // Parameter changes: edits the controller made, then automation due by this call's end.
            inputParams_->clearQueue();
            for (const auto& [id, value] : host_.recorder_->takeEdits())
                addPoint(id, 0, value);
            const std::int64_t end = cursor_ + (audio ? n : 0);
            while (nextPoint_ < automation_.size() && (audio ? automation_[nextPoint_].sample < end
                                                             : automation_[nextPoint_].sample <= cursor_))
            {
                const ParamPoint& point = automation_[nextPoint_++];
                const auto offset = static_cast<int32>(std::clamp<std::int64_t>(point.sample - cursor_, 0, std::max(n - 1, 0)));
                addPoint(point.id, offset, point.value);
            }
            data.inputParameterChanges = inputParams_.get();
            outputParams_->clearQueue();
            data.outputParameterChanges = outputParams_.get();

            // Note events, by the same rule.
            inputEvents_->clear();
            while (nextNote_ < notes_.size() && (audio ? notes_[nextNote_].sample < end : notes_[nextNote_].sample <= cursor_))
            {
                const NoteEvent& note = notes_[nextNote_++];
                const auto offset = static_cast<int32>(std::clamp<std::int64_t>(note.sample - cursor_, 0, std::max(n - 1, 0)));
                Vst::Event event{};
                event.busIndex = 0;
                event.sampleOffset = offset;
                event.ppqPosition = data.processContext != nullptr
                                        ? context.projectTimeMusic + offset * context.tempo / 60.0 / sampleRate_
                                        : 0.0;
                event.flags = Vst::Event::kIsLive;
                if (note.on)
                {
                    event.type = Vst::Event::kNoteOnEvent;
                    event.noteOn = {note.channel, note.pitch, 0.0f, note.velocity, 0, note.noteId};
                }
                else
                {
                    event.type = Vst::Event::kNoteOffEvent;
                    event.noteOff = {note.channel, note.pitch, note.velocity, note.noteId, 0.0f};
                }
                if (host_.eventInput_)
                    inputEvents_->addEvent(event);
            }
            data.inputEvents = host_.eventInput_ ? inputEvents_.get() : nullptr;
            outputEvents_->clear();
            data.outputEvents = outputEvents_.get();

            if (const std::int32_t prepared = host_.preparedMaxBlock_.load(); prepared > 0 && n > prepared)
                host_.error("call " + std::to_string(index) + ": " + std::to_string(n)
                            + " samples, more than the maxSamplesPerBlock set up (" + std::to_string(prepared) + ")");

            // The call.
            BlockRecord record;
            record.index = index;
            record.kind = call.kind;
            record.samples = n;
            record.start = cursor_;
            record.hasContext = data.processContext != nullptr;
            record.ppq = context.projectTimeMusic;
            record.tempo = context.tempo;
            record.state = context.state;
            record.thread = threadLabel();
            record.startMs = nowMs();
            ++host_.processActive_;
            ++host_.processStarted_;
            {
                InFlightScope scope(host_, "process (call " + std::to_string(index) + ", " + callKindName(call.kind) + ")");
                record.result = host_.processor_->process(data);
            }
            --host_.processActive_;
            record.durationMs = nowMs() - record.startMs;
            if (record.result != kResultOk)
                host_.error("process (call " + std::to_string(index) + ", " + callKindName(call.kind) + ", "
                            + std::to_string(n) + " samples) returned " + resultName(record.result) + " on the "
                            + record.thread + " thread");

            // What came out.
            if (audio && !host_.outputBuffers_.empty())
            {
                const float* const* channels = host_.outputBuses_[0].channelBuffers32;
                const auto count = static_cast<std::size_t>(host_.outputBuses_[0].numChannels);
                std::size_t nonFinite = 0;
                for (std::size_t c = 0; c < count; ++c)
                {
                    const float* samples = channels[c];
                    for (std::int32_t i = 0; i < n; ++i)
                        if (!std::isfinite(samples[i]))
                            ++nonFinite;
                    if (c < result_.output.size())
                        result_.output[c].insert(result_.output[c].end(), samples, samples + n);
                }
                if (nonFinite > 0)
                {
                    result_.nonFiniteSamples += nonFinite;
                    host_.error("process (call " + std::to_string(index) + ") wrote " + std::to_string(nonFinite)
                                + " non-finite samples");
                }
            }
            for (int32 q = 0; q < outputParams_->getParameterCount(); ++q)
            {
                Vst::IParamValueQueue* queue = outputParams_->getParameterData(q);
                if (queue == nullptr)
                    continue;
                for (int32 p = 0; p < queue->getPointCount(); ++p)
                {
                    int32 offset = 0;
                    Vst::ParamValue value = 0.0;
                    if (queue->getPoint(p, offset, value) == kResultOk)
                        result_.outputParamChanges.push_back({index, queue->getParameterId(), offset, value});
                }
            }

            result_.blocks.push_back(std::move(record));
            ++result_.processCalls;
            if (audio)
            {
                cursor_ += n;
                host_.continuousSamples_ += n;
                result_.samples += n;
            }
        }

        void addPoint(Vst::ParamID id, int32 offset, double value)
        {
            int32 queueIndex = 0;
            if (Vst::IParamValueQueue* queue = inputParams_->addParameterData(id, queueIndex))
            {
                int32 pointIndex = 0;
                queue->addPoint(offset, value, pointIndex);
            }
        }

        FakeHost& host_;
        const Run& spec_;
        RunResult& result_;
        const std::vector<PlannedCall>& calls_;
        std::vector<ScheduledCall> scheduled_;
        std::vector<Pause> pauses_;
        std::vector<ParamPoint> automation_;
        std::vector<NoteEvent> notes_;
        std::size_t nextPoint_ = 0;
        std::size_t nextNote_ = 0;

        double sampleRate_ = 48000.0;
        bool inPlace_ = false;
        std::int64_t cursor_ = 0;

        IPtr<Vst::ParameterChanges> inputParams_;
        IPtr<Vst::ParameterChanges> outputParams_;
        IPtr<Vst::EventList> inputEvents_;
        IPtr<Vst::EventList> outputEvents_;

        std::atomic<std::size_t> position_{0};
        std::atomic<bool> driverDone_{false};
#if defined(_WIN32)
        HANDLE wake_ = nullptr;
#else
        MessageThreadWake wake_;  // made on the message thread with the Runner
#endif
        std::mutex queueMutex_;
        std::deque<std::function<void()>> messageTasks_;
        std::mutex doneMutex_;
        std::condition_variable doneWake_;
        std::vector<std::shared_ptr<ScheduledState>> states_;

        std::vector<std::unique_ptr<TaskThread>> workers_;
        std::vector<std::unique_ptr<TaskThread>> rotating_;
        std::unique_ptr<TaskThread> driver_;
    };

    RunResult FakeHost::run(const Run& spec)
    {
        RunResult result;
        if (!processor_)
        {
            error("run: no plugin is loaded");
            result.errors = errors();
            return result;
        }
        if (!onMessageThread())
        {
            error("run: call it on the thread that made the FakeHost (its message thread)");
            result.errors = {"run: not on the message thread"};
            return result;
        }
        const std::size_t errorsBefore = errorCount();
        const double started = nowMs();
        {
            Runner runner(*this, spec, result);
            runner.execute();
        }
        result.wallMs = nowMs() - started;
        const auto all = errors();
        result.errors.assign(all.begin() + static_cast<std::ptrdiff_t>(std::min(errorsBefore, all.size())), all.end());
        return result;
    }
}
