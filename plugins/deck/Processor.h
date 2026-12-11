#pragma once

#include "DeckSettings.h"
#include "DeckState.h"
#include "DeckStatus.h"
#include "Parameters.h"
#include "PrintService.h"
#include "RenderDetection.h"

#include "common/Log.h"
#include "common/SeqLock.h"

#include "spool_core/CorridorEngine.h"
#include "spool_core/SourceRing.h"

#include <juce_audio_processors/juce_audio_processors.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <vector>

namespace spool::deck
{
    // The Spool Deck's processor (DESIGN 6.2, 6.6, 6.8.4, 6.13, 6.14, 11.2; PLAN T1.09).
    //
    // Signal (6.3). Every input sample goes through spool::CorridorEngine (T1.07): in THRU, bypassed, or before the
    // ring exists, the output is the input delayed by L_D = 66 samples, bit for bit; in TAPE it is the ring read at
    // r = 2^(speed / 1200) with the corridor states of 6.6.3. Bypass and THRU <-> TAPE switch behind the engine's
    // 10 ms linear crossfade, and the latency is 66 either way (6.13).
    //
    // Host parameters (6.14), all declared now so their IDs never change: amount ("Speed", tapered cents), stop, dip,
    // bend and return (the gestures, stored and restored but inert until MS3) and bypass, which is the Deck's own
    // bypass through getBypassParameter(). Two-state parameters are two-step choices. In MS1 Return is the window's
    // button (requestReturn()), an immediate resync.
    //
    // Exports (6.8.4). Three detectors find a render (RenderDetection.h); each logs when it fires. In the MASTER role
    // (the default) a render's output is the plain delayed input, the held speed and its automation ignored: when the
    // render is found at once (the offline flag, or process() on the message thread) the output is the delay line from
    // that block on, bit for bit; when it is found late (calls faster than real time for 2 s) TAPE lets go behind its
    // 10 ms crossfade and a sticky note says so. In the EFFECT role a render plays what TAPE plays. Until any Deck in
    // this session has seen the offline flag, TAPE with a speed carries the standing export warning (status()).
    //
    // State (11.2): SPLD with a SETT chunk (DeckSettings) and LINK; unknown chunks and keys are kept. A Deck saved in
    // TAPE reopens in THRU with the resume data (resumeTape()) unless restoreTape is set; the stored mode stays TAPE
    // meanwhile, so an unchanged Deck saves the same bytes. getStateInformation may be called from any thread, at any
    // time; it takes only the settings mutex, which no audio code takes.
    //
    // Threads (6.11, 7.8). processBlock takes no lock (JUCE holds its callback lock around it), allocates nothing and
    // logs nothing: it reads atomics, runs the engine, publishes its status through a sequence lock and hands events to
    // a lock-free FIFO that a 30 Hz message-thread timer drains into the log. The FIFO has one reader at a time: the
    // timer, releaseResources() (on whatever thread the host deactivates from) and the destructor take a mutex of
    // their own to drain it. The timer also writes the lines other threads queued in the log (common/Log.h), JUCE's
    // assertions on the audio thread among them. The ring is built by the engine's worker thread, owned here and
    // joined in the destructor; so is the Print service's thread. A failed ring build is asked for again when TAPE is
    // chosen again, at the next prepare or with the next setting. The constructor writes no file (11.4 rule 8).
    class Processor final : public juce::AudioProcessor,
                            private juce::Timer
    {
    public:
        static constexpr int kLatency = CorridorEngine::kLatency;
        static constexpr double kGapSeconds = 0.5;      // a pause in the calls this much longer than the last block
        static constexpr double kHostTicksPerBeat = 96.0;  // FL's PPQ grid for the seek threshold (measure M15)

        Processor();
        ~Processor() override;

        //==========================================================================================
        // juce::AudioProcessor

        void prepareToPlay(double sampleRate, int maximumExpectedSamplesPerBlock) override;
        void releaseResources() override;
        void reset() override;
        bool isBusesLayoutSupported(const BusesLayout& layouts) const override;

        void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi) override;
        using AudioProcessor::processBlock;

        juce::AudioProcessorEditor* createEditor() override;
        bool hasEditor() const override;

        const juce::String getName() const override;
        bool acceptsMidi() const override;
        bool producesMidi() const override;
        bool isMidiEffect() const override;
        double getTailLengthSeconds() const override;

        int getNumPrograms() override;
        int getCurrentProgram() override;
        void setCurrentProgram(int index) override;
        const juce::String getProgramName(int index) override;
        void changeProgramName(int index, const juce::String& newName) override;

        void getStateInformation(juce::MemoryBlock& destData) override;
        void setStateInformation(const void* data, int sizeInBytes) override;

        juce::AudioProcessorParameter* getBypassParameter() const override;
        void updateTrackProperties(const TrackProperties& properties) override;
        juce::VST3ClientExtensions* getVST3ClientExtensions() override;

        //==========================================================================================
        // For the window (T1.10): every call is for the message thread unless it says otherwise.

        // One snapshot of everything the window shows. Any thread but the audio thread.
        [[nodiscard]] DeckStatus status() const;
        // The stored settings (the parameters' current values included). Any thread but the audio thread.
        [[nodiscard]] DeckSettings settings() const;

        // The mode buttons. Choosing a mode drops a pending resume; TAPE asks for the ring if there is none.
        void setMode(DeckMode mode);
        // The "TAPE +119.44 c (print armed): resume" button after reopening a TAPE save: TAPE and its arming come back.
        void resumeTape();
        // Return (MS1: an immediate resync to rest). Any thread.
        void requestReturn() noexcept;
        // A typed, snapped or dragged speed, as one edit gesture the host sees. The engine uses this double while the
        // parameter keeps the value it was set to.
        void setSpeedCents(double cents);
        // A fader drag (T1.10): one host gesture from the press to the release, with any number of speeds in between,
        // each counted as the window's (not as automation, 6.8.4). end is safe to call without a begin.
        void beginSpeedGesture();
        void dragSpeedCents(double cents);
        void endSpeedGesture();
        // Stored settings, as a JSON object with any of SETT's keys (DeckSettings.h); the parameters' keys are ignored
        // (use the parameters). "mode" acts as setMode(). Returns false if `patch` is not an object.
        bool applySettings(const juce::var& patch, juce::StringArray* problems = nullptr);
        // Dismisses sticky notes (kNote... bits). Any thread.
        void clearNotes(std::uint32_t mask) noexcept;
        // TAPE's live output peak since the last call, linear (6.6.6). Any thread but the audio thread.
        [[nodiscard]] float takeOutputPeak() noexcept;
        // The track name the host sent, if any (6.6.6, measure M28).
        [[nodiscard]] juce::String trackName() const;
        // The print arming in effect: the stored arming, off while a TAPE save waits for its resume and after
        // reopening a THRU save (11.2), until the window arms it again.
        [[nodiscard]] bool effectivePrintArmed() const;

        // Print (6.8): the service, and a request filled from the Deck's state (6.14).
        [[nodiscard]] PrintService& printService() noexcept { return print; }
        [[nodiscard]] PrintService::PrintRequest makePrintRequest() const;

        [[nodiscard]] SpeedParameter& speedParameter() noexcept { return *speed; }

        // The strip's total in cents: the speed with "FL at the original tempo"; with "FL at the new tempo" also the
        // host's tempo against ORIGINAL (8.1).
        [[nodiscard]] double stripTotalCents() const;

       #if SPOOL_TEST_FEATURES
        // ---- development builds only, for the in-process tests ----

        // The 30 Hz timer's work, now, on the calling thread (the message thread): the event FIFO and the log's queue
        // into the log, and the latency.
        void runTimerForTest() { timerCallback(); }
        // The next `count` ring builds fail as if memory had run out: the worker is asked for a ring no system can
        // allocate, while the request is recorded as the real one.
        void failRingBuildsForTest(int count);
       #endif

    private:
        // What the audio thread hands the message thread for the log.
        struct Event
        {
            enum class Kind : std::uint8_t
            {
                RenderStarted,   // a: RenderDetector, b: ExportRole
                RenderEnded,     // a: RenderDetector, b: speed moved during it
                RenderUpgraded,  // the flag took over
                Gap,             // x: the gap in seconds
                HostReset,
                State,           // a: from, b: to (EngineState)
                RingAdopted,     // x: the corridor in seconds
                LateNote,        // the late-detection note was raised
            };

            Kind kind = Kind::State;
            std::int32_t a = 0;
            std::int32_t b = 0;
            std::int64_t w = 0;
            double x = 0.0;
        };

        static constexpr int kEventCapacity = 256;
        static constexpr int kThruLength = 128; // the MASTER-render delay line: a power of two above L_D

        void timerCallback() override;
        void drainEvents();
        void logEvent(const Event& e);
        void push(const Event& e) noexcept;
        [[nodiscard]] juce::String prefix() const;

        void markStateChanged();

        // Settings side (settingsMutex held).
        void publishSettingsLocked();
        void requestRingLocked();
        [[nodiscard]] bool tapeSelectedLocked() const noexcept;
        [[nodiscard]] Placement placementLocked() const;

        // Audio side.
        void processChunk(float* left, float* right, int frames, const DeckTransport& transport, const DeckControls& controls) noexcept;
        void finishRender(RenderDetector detector) noexcept;
        void publishBlock(int frames, int channels, const DeckControls& controls, const DeckTransport& transport,
                          bool bypassed) noexcept;
        void latchTail();

        // ---- the log, first in and last out ----
        common::Log::Use logUse;
        const int instance;   // this module's instance number, for the log

        // ---- parameters (owned by AudioProcessor) ----
        SpeedParameter* speed = nullptr;
        juce::AudioParameterChoice* stop = nullptr;
        juce::AudioParameterChoice* dip = nullptr;
        LinearParameter* bend = nullptr;
        juce::AudioParameterChoice* returnParam = nullptr;
        juce::AudioParameterChoice* bypass = nullptr;

        // ---- the engine and its ring worker (the worker is destroyed, and joined, first) ----
        CorridorEngine engine;
        SourceRingWorker ringWorker{engine.ringMailbox()};

        PrintService print;

        // ---- stored settings: any thread but the audio thread, under settingsMutex ----
        mutable std::mutex settingsMutex;
        DeckSettings stored;
        bool resumePending = false;          // reopened from a TAPE save, waiting for resumeTape()
        bool armingSuspended = false;        // reopened from a THRU save: arming off until armed again (11.2)
        std::uint32_t stateVersion = kDeckStateVersion;
        juce::MemoryBlock linkChunk = defaultLinkChunk();
        std::vector<DeckStateChunk> otherChunks;
        std::int64_t ringRequestedFrames = 0;
        std::uint64_t ringRequests = 0;
        juce::String hostTrackName;
        bool trackNameKnown = false;
        std::optional<juce::uint32> hostTrackColour;  // ARGB, as the host sent it
        bool trackPropertiesSeen = false;             // updateTrackProperties has been called
       #if SPOOL_TEST_FEATURES
        int failRingBuilds = 0;              // failRingBuildsForTest()
       #endif

        // ---- settings for the audio thread, published from the above ----
        std::atomic<bool> tapeSelected{false};
        std::atomic<int> exportRole{0};
        std::atomic<double> glideMs{CorridorEngine::kDefaultGlideMs};
        std::atomic<double> lookaheadSeconds{0.0};
        std::atomic<bool> reportLookahead{false};

        // ---- requests to the audio thread ----
        std::atomic<bool> returnRequested{false};
        std::atomic<bool> hostResetPending{false};
        std::atomic<float> windowSpeed{0.5f};   // the normalised speed the window (or a restore) set last
        // A fader drag is under way: its rapid values are the window's. Without this, the audio thread could read the
        // parameter between two of them and take the drag for automation (6.8.4's line).
        std::atomic<bool> windowGesture{false};
        bool speedGestureOpen = false;          // the same, as the message thread keeps it

        // ---- prepared values: written by prepareToPlay under the callback lock ----
        bool active = false;                 // prepared and not released since (the host's lifecycle thread only)
        std::atomic<double> preparedRate{0.0};
        std::atomic<int> preparedBlock{0};
        std::atomic<double> tailSeconds{0.0};

        // ---- audio-thread state (prepareToPlay and releaseResources touch it under the callback lock) ----
        double sampleRate = 48000.0;
        int scratchFrames = 0;
        std::vector<float> thruOut;                 // two channels of scratchFrames
        std::array<std::array<float, kThruLength>, 2> thruLine{};
        std::int64_t written = 0;                   // w, as the engine counts it
        std::uint64_t blocks = 0;
        RenderDetection detection;
        bool masterOverride = false;
        double renderSpeed = 0.0;                   // the speed at the render's start
        bool speedMovedInRender = false;
        int renderRole = 0;
        std::uint64_t renders = 0;
        std::int64_t renderStartedAt = -1;
        int lastRenderDetector = 0;
        bool havePreviousCall = false;
        double previousCallStart = 0.0;
        double previousBlockSeconds = 0.0;
        bool previousPlaying = false;
        float lastSpeedValue = 0.5f;
        bool lastTapeEngaged = false;
        int lastEngineState = 0;
        std::uint64_t lastRingsAdopted = 0;
        std::uint64_t gaps = 0;
        std::uint64_t hostResets = 0;
        double appliedLookahead = 0.0;
        bool appliedReport = false;

        // ---- published by the audio thread ----
        common::SeqLock<DeckBlockStatus> blockStatus;
        std::atomic<std::uint32_t> notes{0};
        std::atomic<bool> speedAutomated{false};
        std::atomic<float> outputPeak{0.0f};
        std::atomic<int> desiredLatency{kLatency};

        // ---- the event FIFO (audio thread -> message thread) ----
        juce::AbstractFifo eventFifo{kEventCapacity};
        std::array<Event, kEventCapacity> events{};
        std::atomic<std::uint64_t> droppedEvents{0};
        // The FIFO's one reader at a time: drainEvents() holds it (never on the audio thread).
        std::mutex eventDrainMutex;

        // ---- development builds: the test channel (TestChannel.h) ----
        std::unique_ptr<juce::VST3ClientExtensions> testExtensions;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(Processor)
    };

   #if SPOOL_TEST_FEATURES
    // TestChannel.cpp: the VST3 extensions that answer the test channel's query, for this processor.
    std::unique_ptr<juce::VST3ClientExtensions> makeTestChannelExtensions(Processor& processor);
    // Called by the processor's destructor: the channel answers kResultFalse from then on.
    void detachTestChannel(juce::VST3ClientExtensions& extensions) noexcept;
   #endif
}
