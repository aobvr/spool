#pragma once

// The fake host: a scripted, headless, raw VST3 host on the Steinberg SDK 3.8.1 hosting helpers, not
// on JUCE (DESIGN 13.1, H7; PLAN T1.03). It loads a built .vst3 bundle as FL does and gives full
// control over every call: the ProcessContext and its flags (Transport), the block sizes including 0
// and 1 and the flush calls (BlockPlan), and the thread of each lifecycle and state call (ThreadPlan),
// with the controller's calls back to the host recorded (ParamRecorder).
//
// A FakeHost belongs to the thread that made it, its message thread: plugins are created there, and
// FakeHost pumps that thread's window messages while it waits, as a GUI host's main thread does.
// Every call it makes to the plugin is recorded with its thread and result; a result a host would
// not accept is an error, and so is a non-finite output sample. JUCE's assertions (logged in dev
// builds) are captured from OutputDebugString. A call that has not returned after
// HostOptions::hangTimeout ends the process with a report (exit code 3): a deadlocked plugin fails
// its test instead of hanging it.
//
//   FakeHost host;
//   host.load(bundle);
//   host.prepare({.sampleRate = 48000.0, .maxBlock = 512});
//   const auto transport = Transport(48000.0).tempo(140.0).play();
//   const auto result = host.run({.transport = &transport,
//                                 .blocks = BlockPlan::flLike(transport, 480000),
//                                 .input = InputSource::sine(440.0, 0.5)});

#include "fakehost/BlockPlan.h"
#include "fakehost/HostObjects.h"
#include "fakehost/ParamRecorder.h"
#include "fakehost/ThreadPlan.h"
#include "fakehost/Transport.h"
#include "fakehost/Types.h"

#include "spool_testaudio/Wav.h"

#include "public.sdk/source/vst/hosting/connectionproxy.h"
#include "public.sdk/source/vst/hosting/module.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/ivstcomponent.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace spool::fakehost
{
    struct HostOptions
    {
        std::string name;                  // IHostApplication::getName; empty: this executable's name
        bool sizeableStreams = true;       // state streams offer ISizeableStream
        bool forwardEdits = true;          // performEdit values reach the processor in the next process() call
        bool readBackAfterValuesChanged = false;  // ParamRecorder's Live model
        std::chrono::milliseconds hangTimeout{60000};  // 0: never end the process
    };

    struct LoadOptions
    {
        std::string className;            // the audio module class to create; empty: the first one
        bool connect = true;              // connect component and controller through connection proxies
        bool syncControllerState = true;  // give the controller the component's state after creation
    };

    // The audio a run feeds the main input bus, by timeline sample.
    class InputSource
    {
    public:
        // (first timeline sample, sample count, channel, destination)
        using Generator = std::function<void(std::int64_t, std::int32_t, std::int32_t, float*)>;

        InputSource() = default;  // silence

        [[nodiscard]] static InputSource silence();
        // amplitude * sin(2 pi hz n / sampleRate + phase) on every channel, exact at any sample n.
        [[nodiscard]] static InputSource sine(double hz, double amplitude = 0.5, double phaseRadians = 0.0);
        // These samples from timeline sample 0 (a channel past the last repeats the last), then silence.
        [[nodiscard]] static InputSource buffer(std::vector<std::vector<float>> channels);
        [[nodiscard]] static InputSource generator(Generator generator);

        void fill(std::int64_t start, std::int32_t count, std::int32_t channel, double sampleRate, float* out) const;

    private:
        enum class Kind
        {
            Silence,
            Sine,
            Buffer,
            Generator,
        };

        Kind kind_ = Kind::Silence;
        double hz_ = 0.0;
        double amplitude_ = 0.0;
        double phase_ = 0.0;
        std::shared_ptr<const std::vector<std::vector<float>>> buffer_;
        Generator generator_;
    };

    // One run: a transport, a block plan, a thread plan and what goes in.
    struct Run
    {
        const Transport* transport = nullptr;  // nullptr: no ProcessContext at all
        BlockPlan blocks;
        ThreadPlan threads;
        InputSource input;
        std::vector<ParamPoint> automation;
        std::vector<NoteEvent> notes;
        Pace pace;
        std::int64_t startSample = 0;  // the timeline sample of the run's first audio sample
        bool captureOutput = true;
    };

    // One process() call of a run.
    struct BlockRecord
    {
        std::size_t index = 0;
        CallKind kind = CallKind::Audio;
        std::int32_t samples = 0;
        std::int64_t start = 0;       // its first timeline sample
        bool hasContext = false;
        double ppq = 0.0;             // ProcessContext::projectTimeMusic
        double tempo = 0.0;
        std::uint32_t state = 0;      // ProcessContext::state
        Steinberg::tresult result = 0;
        std::string thread;
        double startMs = 0.0;
        double durationMs = 0.0;
    };

    // One scheduled lifecycle or state call of a run.
    struct ScheduledCallRecord
    {
        std::string label;
        std::string thread;
        std::size_t atCall = 0;
        bool ok = false;
        int repetitions = 0;
        bool overlappedProcess = false;  // a process() call ran while it did
        double startMs = 0.0;
        double endMs = 0.0;
    };

    // A parameter change the processor reported in a process() call.
    struct OutputParamChange
    {
        std::size_t call = 0;
        std::uint32_t id = 0;
        std::int32_t offset = 0;
        double value = 0.0;
    };

    struct RunResult
    {
        std::vector<std::vector<float>> output;  // the main output bus, channel by channel
        std::int64_t samples = 0;                // audio samples processed
        std::size_t processCalls = 0;
        std::size_t nonFiniteSamples = 0;
        std::vector<BlockRecord> blocks;
        std::vector<ScheduledCallRecord> scheduled;
        std::vector<OutputParamChange> outputParamChanges;
        std::vector<std::string> errors;         // this run's errors (also in the host's list)
        double wallMs = 0.0;

        [[nodiscard]] bool ok() const noexcept { return errors.empty(); }
        [[nodiscard]] testaudio::Audio audio(double sampleRate) const;
    };

    // One call the host made to the plugin outside process().
    struct CallRecord
    {
        std::string call;
        Steinberg::tresult result = 0;
        bool ok = true;
        std::string thread;
        bool onMessageThread = true;
        bool overlappedProcess = false;
        double startMs = 0.0;
        double durationMs = 0.0;
    };

    struct ParameterInfo
    {
        std::uint32_t id = 0;
        std::string title;
        std::string shortTitle;
        std::string units;
        std::int32_t stepCount = 0;
        double defaultValue = 0.0;
        std::int32_t flags = 0;
    };

    [[nodiscard]] std::string resultName(Steinberg::tresult result);

    class FakeHost
    {
    public:
        explicit FakeHost(HostOptions options = {});
        ~FakeHost();
        FakeHost(const FakeHost&) = delete;
        FakeHost& operator=(const FakeHost&) = delete;

        // --- The plugin

        // Loads the bundle (VST3::Hosting::Module), creates the audio module class through its
        // factory, initialises component and controller, connects them through connection proxies,
        // installs the ParamRecorder and syncs the controller with the component's state.
        bool load(const std::filesystem::path& bundle, const LoadOptions& options = {});
        // The same for a component and controller made in this process (the fake host's self-tests).
        bool attach(Steinberg::IPtr<Steinberg::Vst::IComponent> component,
                    Steinberg::IPtr<Steinberg::Vst::IEditController> controller, const LoadOptions& options = {});
        // Stops processing, deactivates, disconnects, terminates and releases the plugin, then the module.
        void unload();
        [[nodiscard]] bool loaded() const noexcept { return component_ != nullptr; }
        [[nodiscard]] std::string pluginName() const { return pluginName_; }

        // --- Lifecycle (each call recorded; a result a host would not accept is an error)

        bool configureBuses(const Setup& setup);   // setBusArrangements and activateBus
        bool setupProcessing(const Setup& setup);
        bool setActive(bool active);
        bool setProcessing(bool processing);
        bool prepare(const Setup& setup);   // configureBuses, setupProcessing, setActive(true), setProcessing(true)
        bool release();                     // setProcessing(false), setActive(false)
        [[nodiscard]] Setup setup() const;

        // --- State (component and controller streams, as a host saves a project)

        std::optional<PluginState> getState();
        bool setState(const PluginState& state);
        // The last state any getState() took.
        [[nodiscard]] std::optional<PluginState> lastState() const;

        // --- Processing

        RunResult run(const Run& run);

        // --- Parameters and properties

        [[nodiscard]] std::vector<ParameterInfo> parameters() const;
        [[nodiscard]] std::optional<ParameterInfo> findParameter(std::string_view title) const;
        [[nodiscard]] double paramNormalized(std::uint32_t id) const;
        [[nodiscard]] std::uint32_t latencySamples() const;
        [[nodiscard]] std::uint32_t tailSamples() const;

        // --- What happened

        [[nodiscard]] ParamRecorder& params() noexcept { return *recorder_; }
        [[nodiscard]] std::vector<CallRecord> calls() const;
        [[nodiscard]] std::vector<std::string> errors() const;
        [[nodiscard]] std::size_t errorCount() const;
        void clearErrors();
        // Records an error of the scenario's own.
        void error(const std::string& message);
        // OutputDebugString lines since this host was made.
        [[nodiscard]] std::vector<DebugLine> debugOutput() const;
        [[nodiscard]] std::size_t juceAssertions() const;
        // A readable account: the calls, the errors, the debug output and the parameter events.
        [[nodiscard]] std::string report() const;

        // --- The message thread

        void pumpMessages();
        // Pumps messages for this long (lets a plugin's timers and asynchronous updates run).
        void idle(std::chrono::milliseconds duration);
        [[nodiscard]] bool onMessageThread() const noexcept { return std::this_thread::get_id() == messageThread_; }

        // --- Raw access, for scenarios that make their own calls

        [[nodiscard]] Steinberg::Vst::IComponent* component() const noexcept { return component_.get(); }
        [[nodiscard]] Steinberg::Vst::IAudioProcessor* processor() const noexcept { return processor_.get(); }
        [[nodiscard]] Steinberg::Vst::IEditController* controller() const noexcept { return controller_.get(); }
        [[nodiscard]] Steinberg::FUnknown* hostContext() const noexcept { return context_.get(); }

    private:
        class Runner;
        friend class Runner;

        struct InFlight
        {
            std::string what;
            std::string thread;
            double startMs = 0.0;
        };

        class InFlightScope
        {
        public:
            InFlightScope(FakeHost& host, std::string what);
            ~InFlightScope();
            InFlightScope(const InFlightScope&) = delete;
            InFlightScope& operator=(const InFlightScope&) = delete;

        private:
            FakeHost& host_;
            std::uint64_t id_;
        };

        struct BusBuffers
        {
            std::vector<std::vector<float>> channels;
            std::vector<float*> pointers;
        };

        bool attachParts(Steinberg::IPtr<Steinberg::Vst::IComponent> component,
                         const std::function<Steinberg::IPtr<Steinberg::Vst::IEditController>()>& makeController,
                         const LoadOptions& options);
        // Makes one recorded call; `accepted` lists the results a host would accept.
        Steinberg::tresult callPlugin(const std::string& what, const std::function<Steinberg::tresult()>& call,
                                      std::initializer_list<Steinberg::tresult> accepted);
        void readBuses();
        void prepareBuffers(std::int32_t capacity);
        void watchdogLoop();

        HostOptions options_;
        std::thread::id messageThread_;
        DebugOutput::Scope debugScope_;
        std::uint64_t debugMark_ = 0;

        Steinberg::IPtr<HostContext> context_;
        Steinberg::IPtr<ParamRecorder> recorder_;
        VST3::Hosting::Module::Ptr module_;
        Steinberg::IPtr<Steinberg::Vst::IComponent> component_;
        Steinberg::IPtr<Steinberg::Vst::IAudioProcessor> processor_;
        Steinberg::IPtr<Steinberg::Vst::IEditController> controller_;
        Steinberg::IPtr<Steinberg::Vst::ConnectionProxy> componentProxy_;
        Steinberg::IPtr<Steinberg::Vst::ConnectionProxy> controllerProxy_;
        bool singleComponent_ = false;
        std::string pluginName_;

        // The plugin's buses, read after configureBuses().
        std::vector<std::int32_t> inputChannels_;
        std::vector<std::int32_t> outputChannels_;
        bool eventInput_ = false;
        std::vector<BusBuffers> inputBuffers_;
        std::vector<BusBuffers> outputBuffers_;
        std::vector<Steinberg::Vst::AudioBusBuffers> inputBuses_;
        std::vector<Steinberg::Vst::AudioBusBuffers> outputBuses_;

        mutable std::mutex mutex_;  // guards what follows
        Setup setup_;
        bool active_ = false;
        bool processing_ = false;
        std::optional<PluginState> lastState_;
        std::vector<CallRecord> calls_;
        std::vector<std::string> errors_;

        std::atomic<bool> offline_{false};
        std::atomic<std::int32_t> preparedMaxBlock_{0};
        std::atomic<int> processActive_{0};
        std::atomic<std::uint64_t> processStarted_{0};
        std::int64_t continuousSamples_ = 0;

        // The watchdog.
        std::mutex inFlightMutex_;
        std::map<std::uint64_t, InFlight> inFlight_;
        std::uint64_t nextInFlight_ = 0;
        std::mutex watchdogMutex_;
        std::condition_variable watchdogWake_;
        bool watchdogStop_ = false;
        std::thread watchdog_;
    };
}
