#pragma once

#include "AnalysisService.h"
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
    // bend and return (the gestures) and bypass, which is the Deck's own bypass through getBypassParameter(). Two-state
    // parameters are two-step choices. requestReturn() (the window's MS1 Return) stays an immediate resync.
    //
    // Gestures (6.7, T3.04). stop, dip and return act on their rising edges, which a GestureLatch remembers until the
    // next block takes them: the processor listens to the three parameters (any thread, lock-free) and also reads them
    // at each block, so a switch on and off between two blocks is still a press. stop's level then holds the tape
    // stopped and its release starts it; bend is read each block. A state restore sets the parameters muted: no press.
    // The engine plans the moves (GesturePlan); Return waits for the next beat or bar as heard (returnQuant). The bar
    // is the host's time signature, 4/4 without one. Gestures render in both export roles: in a MASTER render, TAPE is
    // engaged with the held speed ignored as soon as a gesture is pressed or under way, and the 66-sample line gives
    // way to the engine from then to the render's end (the engine at rest is that line, bit for bit).
    //
    // Exports (6.8.4). Three detectors find a render (RenderDetection.h); each logs when it fires. In the MASTER role
    // (the default) a render's output is the plain delayed input, the held speed and its automation ignored: when the
    // render is found at once (the offline flag, or process() on the message thread) the output is the delay line from
    // that block on, bit for bit; when it is found late (calls faster than real time for 2 s) TAPE lets go behind its
    // 10 ms crossfade and a sticky note says so. With the lookahead reported (latency 66 + LA), FL removes that much from
    // the export's head, so a MASTER render instead keeps TAPE engaged with the speed ignored, the engine resting at
    // 66 + LA: the input exactly as late as the latency says (6.6.1, FL 26.2 M5). In the EFFECT role a render plays what
    // TAPE plays (a reported lookahead stays as delay there too, an unreported one is dropped), and a stop in it plays
    // out the slowed audio behind the head before the stop's fade (6.6.5, DeckControls::playOut): FL ends a song's
    // render with a stop and renders "Leave remainder" only while the output has sound (M27). Until any Deck in
    // this session has seen the offline flag, TAPE with a speed carries the standing export warning (status()).
    //
    // The export print (6.8.3, T3.05). An armed MASTER-role render found at once (the flag, or the message thread)
    // with a speed hands the Deck's input, block by block before the engine touches it, to the Print service's capture,
    // with each block's transport; the print is at the speed the render started with. Its head comes from the input
    // presentation latency the host gave within kPresentationLatencyFreshSeconds before the render (VST3
    // IAudioPresentationLatency, Vst3Extensions.h), else from the PPQ. The capture ends where the render does (finishRender).
    // A render found late (detector 3) or at speed 0 makes no print, and the tile says why. After an EFFECT render the
    // sticky notes say how much slowed audio was cut at the end (the input the head had not reached when the render
    // ended, read before any reset) and where a speed-up starved. The project field is
    // prefilled from FL's main window title at a file print and at a render's offline prepare (prefillProjectName).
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
                            private juce::Timer,
                            private juce::AudioProcessorParameter::Listener
    {
    public:
        static constexpr int kLatency = CorridorEngine::kLatency;
        static constexpr double kGapSeconds = 0.5;      // a pause in the calls this much longer than the last block
        static constexpr double kHostTicksPerBeat = 96.0;  // FL's PPQ grid for the seek threshold (measure M15)
        // An input presentation latency counts for a render's head only if it came this recently (FL sends it 13.5 to
        // 33 ms before each render's first block, M7); an older one may be a live value (the device's latency in it).
        static constexpr double kPresentationLatencyFreshSeconds = 5.0;
        // FL's title names the previous project until about 30 ms after a reopen's first prepare (M28).
        static constexpr double kTitleSettleSeconds = 1.0;
        // An EFFECT render's input below this level is silence for the "cut at the end" note (6.8.4) and for the end of
        // the play-out after a stop (6.6.5): -90 dBFS.
        static constexpr float kSilence = CorridorEngine::kSilence;
        // Hold to hear live crossfades to the input over this, and the monitor trim glides at the same pace (6.6.6).
        static constexpr double kLiveFadeMs = 10.0;
        // The 30 Hz timer looks at the Print panel's file for a change on disk this often: about once a second (9.7).
        static constexpr int kAnalysisFollowTicks = 30;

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
        // Return now: an immediate resync to rest, whatever returnQuant says (the window's MS1 button). The `return`
        // parameter is the quantised one (6.7): set it on and off, as the gesture buttons do. Any thread.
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

        // ---- MS3's window (T3.07) ----

        // Re-prime (6.6.4, anti-goal X2): flush and start loop detection over, at the next block. Any thread.
        void requestReprime() noexcept;
        // Hold to hear live (6.6.6): while on, the real-time output crossfades (10 ms) to the input, 66 samples late, as
        // THRU plays it, while TAPE carries on underneath, so letting go returns to exactly where TAPE is. A render
        // never hears it. Any thread.
        void setHearLive(bool on) noexcept;
        // The window's gesture buttons (6.7, 8.7). Each sets its host parameter inside a change gesture, so the host can
        // record it: Stop is a switch (on stops the tape, off starts it), Dip and Return are presses (on, then off), and
        // the bend is held with beginBend and let go with endBend (back to 0).
        enum class GestureButton
        {
            Stop,
            Dip,
            Return,
        };
        void setGestureSwitch(GestureButton button, bool on);
        void pressGesture(GestureButton button);
        void beginBend(double amount);  // -1 .. +1 of the bend range
        void endBend();
        [[nodiscard]] bool gestureSwitch(GestureButton button) const;
        // TAPE's live output peak since the last call, linear (6.6.6). Any thread but the audio thread.
        [[nodiscard]] float takeOutputPeak() noexcept;
        // The track name the host sent, if any (6.6.6, measure M28).
        [[nodiscard]] juce::String trackName() const;
        // The print arming in effect: the stored arming, off while a TAPE save waits for its resume and after
        // reopening a THRU save (11.2), until the window arms it again.
        [[nodiscard]] bool effectivePrintArmed() const;
        [[nodiscard]] int editorTab() const noexcept { return windowTab.load(); }  // the window's tab: the instance's, never saved
        void setEditorTab(int tab) noexcept { windowTab.store(tab); }

        // Print (6.8): the service, and a request filled from the Deck's state (6.14). While the project field is empty
        // it is first prefilled from FL's main window title (6.8.5, prefillProjectName()).
        [[nodiscard]] PrintService& printService() noexcept { return print; }
        [[nodiscard]] PrintService::PrintRequest makePrintRequest();

        // 6.8.5 (FL 26.2 M28): while the project field is empty, it takes the project's name from FL's main window
        // title ("beat.flp - FL Studio 2026" gives "beat"). Message thread only, and never during a project load: not
        // until kTitleSettleSeconds after the construction, a state restore and the first prepare, when the title can
        // still name the previous project. Called at a file print (makePrintRequest) and at a render's offline prepare.
        // Returns true when it filled the field.
        bool prefillProjectName();

        // 6.8.3 step 5, source 1: the host's IAudioPresentationLatency (VST3), through the Deck's VST3 extensions. Only
        // the main input's value is kept, with when it came; the output's is the device's latency and is ignored (M7).
        // Any thread (FL calls on the message thread).
        void notePresentationLatency(bool input, int busIndex, std::int64_t samples) noexcept;

        // Key analysis (9.7, T3.06): the Print panel's file is analysed on the analysis worker when the timer sees it
        // loaded or changed on disk. With no typed key, makePrintRequest() names prints with the detected key.
        [[nodiscard]] AnalysisService& analysisService() noexcept { return analysis; }
        // The analysis of the Print panel's file, or State::None while there is none for it.
        [[nodiscard]] AnalysisService::FileResult printAnalysis() const;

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
                CaptureStarted,  // the export print's capture began; x: the presentation latency taken (-1: none)
                PlayOut,         // a stop in an EFFECT render began a play-out (6.6.5); w: the stop; x: its seconds
                LoopCheck,       // the tracker compared a pass with the one before (6.6.4); a: confirmed, b: wraps;
                                 // w: where it decided; x: the best correlation
                LoopCheckSpan,   // a: the window's length, b: the exact lag was usable; w: round(Lambda); x: Lambda
                LoopCheckLag,    // a: the lag's slot (whole lags from -2, the exact one last); x: its correlation
                LoopCheckWide,   // diagnostics: a: the best lag's offset from round(Lambda); x: its correlation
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
        // The gesture parameters' listener: any thread, lock-free (GestureLatch::note).
        void parameterValueChanged(int parameterIndex, float newValue) override;
        void parameterGestureChanged(int parameterIndex, bool gestureIsStarting) override;
        void drainEvents();
        void logEvent(const Event& e);
        // The export print's state, logged once per change (message thread, the timer and the destructor).
        void logExportResult();
        void push(const Event& e) noexcept;
        [[nodiscard]] juce::String prefix() const;

        void markStateChanged();

        // The Print service's settings and the key analysis it feeds (development builds: SPOOL_TEST_SETTINGS names
        // the settings file instead of the user's, for the tests).
        [[nodiscard]] static PrintService::Config printConfig(AnalysisService& analysis);
        // The input presentation latency if it came within kPresentationLatencyFreshSeconds of `now`, else -1.
        [[nodiscard]] std::int64_t freshPresentationLatency(double now) const noexcept;

        // Settings side (settingsMutex held).
        void publishSettingsLocked();
        [[nodiscard]] PrintService::ExportSetup exportSetupLocked() const;
        [[nodiscard]] bool titleReadAllowedLocked() const;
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

        // Declared before the Print service, so it outlives the capture writer, which feeds it export captures. The
        // destructor shuts the Print service down first anyway (its threads finish the print they are writing).
        AnalysisService analysis;
        PrintService print{printConfig(analysis)};
        std::uint64_t lastPrintChange = ~std::uint64_t{0};  // the Print service's change count the timer saw last
        int analysisFollowTicks = 0;                         // timer calls since the panel's file was last looked at
        // The export print the timer logged last (render, status, provisional), so each change is logged once.
        std::uint64_t loggedExportRender = 0;
        int loggedExportStatus = -1;
        bool loggedExportProvisional = false;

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
        std::atomic<int> prepares{0};                 // prepareToPlay calls so far
        std::atomic<int> windowTab{0};                // the window's tab (editorTab())
        std::atomic<double> loadedAt{0.0};            // the last construction, state restore or first prepare (wall s)
       #if SPOOL_TEST_FEATURES
        int failRingBuilds = 0;              // failRingBuildsForTest()
       #endif

        // ---- settings for the audio thread, published from the above ----
        std::atomic<bool> tapeSelected{false};
        std::atomic<int> exportRole{0};
        std::atomic<double> glideMs{CorridorEngine::kDefaultGlideMs};
        std::atomic<double> lookaheadSeconds{0.0};
        std::atomic<bool> reportLookahead{false};
        // The gestures' settings (6.14).
        std::atomic<double> stopMs{500.0};
        std::atomic<double> startMs{500.0};
        std::atomic<double> dipRatio{0.5};
        std::atomic<double> dipBeats{4.0};
        std::atomic<double> bendRangePct{4.0};
        std::atomic<int> returnQuant{static_cast<int>(ReturnQuant::Bar)};
        // The print arming in effect (effectivePrintArmed()), for the render's start (6.8.3 step 2).
        std::atomic<bool> printArmedForAudio{false};
        // The loop control (6.6.4, 8.7): LoopTracker::Setting and the typed length in bars; the monitor trim (6.6.6).
        std::atomic<int> loopSetting{0};
        std::atomic<double> typedLoopBars{4.0};
        std::atomic<double> monitorTrimDb{0.0};

        // 6.8.3 step 5, source 1: the input presentation latency the host gave last, and when (wall seconds; 0 while a
        // new value is being stored, so the audio thread never takes a value with another's time, and never waits).
        std::atomic<std::int64_t> presentationLatencySamples{-1};
        std::atomic<double> presentationLatencyAt{0.0};

        // The gestures' presses (6.7): noted by the parameter listener and by each block, taken by the audio thread.
        GestureLatch gestureLatch;

        // ---- requests to the audio thread ----
        std::atomic<bool> returnRequested{false};
        std::atomic<bool> reprimeRequested{false};
        std::atomic<bool> hearLiveHeld{false};
        bool bendHeld = false;                  // the window holds the bend (message thread)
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
        bool gestureInRender = false;               // a MASTER render met a gesture: TAPE (speed ignored) to its end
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
        std::uint32_t lastLoopChecks = 0;
        std::int64_t lastLoopCheckAt = -1;
        std::uint64_t gaps = 0;
        std::uint64_t hostResets = 0;
        double appliedLookahead = 0.0;
        bool appliedReport = false;
        bool speedMoveNoted = false;                // the capture was told the speed moved (6.8.3 step 7)
        // The live output (6.6.6): how far it has crossfaded to the input (hold to hear live, 0 .. 1), and the trim's
        // gain as it glides to the setting, both by a 10 ms ramp.
        float liveMix = 0.0f;
        float trimGain = 1.0f;
        float liveTarget = 0.0f;   // this block's targets
        float trimTarget = 1.0f;
        // An EFFECT render's notes (6.8.4): the last input sample above kSilence, and where a speed-up first starved.
        std::int64_t effectLastSound = -1;
        bool effectStarved = false;
        double effectStarvedPpq = 0.0;
        double effectBeatsPerBar = 4.0;
        std::uint64_t lastPlayOuts = 0;             // the engine's play-outs (6.6.5) the log has had

        // ---- published by the audio thread ----
        common::SeqLock<DeckBlockStatus> blockStatus;
        std::atomic<std::uint32_t> notes{0};
        std::atomic<bool> speedAutomated{false};
        std::atomic<float> outputPeak{0.0f};
        std::atomic<int> desiredLatency{kLatency};
        std::atomic<double> effectCutSeconds{0.0};  // kNoteEffectBacklogCut's figure
        std::atomic<double> effectStarvedBar{0.0};  // kNoteEffectStarved's bar

        // ---- the event FIFO (audio thread -> message thread) ----
        juce::AbstractFifo eventFifo{kEventCapacity};
        std::array<Event, kEventCapacity> events{};
        std::atomic<std::uint64_t> droppedEvents{0};
        // The FIFO's one reader at a time: drainEvents() holds it (never on the audio thread).
        std::mutex eventDrainMutex;

        // ---- development builds: the test channel (TestChannel.h) ----
        std::unique_ptr<juce::VST3ClientExtensions> testExtensions;
        // ---- the VST3 extensions every build has (Vst3Extensions.h): presentation latency, and the test channel ----
        std::unique_ptr<juce::VST3ClientExtensions> vst3Extensions;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(Processor)
    };

   #if SPOOL_TEST_FEATURES
    // TestChannel.cpp: the VST3 extensions that answer the test channel's query, for this processor.
    std::unique_ptr<juce::VST3ClientExtensions> makeTestChannelExtensions(Processor& processor);
    // Called by the processor's destructor: the channel answers kResultFalse from then on.
    void detachTestChannel(juce::VST3ClientExtensions& extensions) noexcept;
   #endif
}
