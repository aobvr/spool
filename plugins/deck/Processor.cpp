#include "Processor.h"

#include "Editor.h"
#include "Vst3Extensions.h"

#include "common/AllocationCounter.h"
#include "common/Notifications.h"

#include "spool_core/KeyMath.h"
#include "spool_core/Units.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>

namespace spool::deck
{
    namespace
    {
        static_assert(static_cast<int>(EngineState::Idle) == static_cast<int>(CorridorState::Idle));
        static_assert(static_cast<int>(EngineState::Stopped) == static_cast<int>(CorridorState::Stopped));
        static_assert(static_cast<int>(EngineState::Locked) == static_cast<int>(CorridorState::Locked));
        static_assert(static_cast<int>(EngineState::Behind) == static_cast<int>(CorridorState::Behind));
        static_assert(static_cast<int>(EngineState::Holding) == static_cast<int>(CorridorState::Holding));
        static_assert(static_cast<int>(EngineState::Bank) == static_cast<int>(CorridorState::Bank));
        static_assert(static_cast<int>(EngineState::Starved) == static_cast<int>(CorridorState::Starved));
        static_assert(static_cast<int>(EngineState::RingFull) == static_cast<int>(CorridorState::RingFull));
        static_assert(static_cast<int>(EngineState::Priming) == static_cast<int>(CorridorState::Priming));
        static_assert(static_cast<int>(EngineState::Loop) == static_cast<int>(CorridorState::Loop));
        static_assert(static_cast<int>(EngineState::PreRoll) == static_cast<int>(CorridorState::PreRoll));
        static_assert(static_cast<int>(EngineState::Gesture) == static_cast<int>(CorridorState::Gesture));
        static_assert(static_cast<int>(EngineState::Returning) == static_cast<int>(CorridorState::Returning));
        static_assert(std::atomic<double>::is_always_lock_free && std::atomic<float>::is_always_lock_free,
                      "the audio thread reads these");
        static_assert(std::atomic<std::int64_t>::is_always_lock_free, "the audio thread reads the presentation latency");
        static_assert(static_cast<int>(ExportPrintStatus::Capturing) == static_cast<int>(PrintService::ExportResult::Status::Capturing));
        static_assert(static_cast<int>(ExportPrintStatus::Done) == static_cast<int>(PrintService::ExportResult::Status::Done));
        static_assert(static_cast<int>(ExportPrintStatus::Incomplete) == static_cast<int>(PrintService::ExportResult::Status::Incomplete));
        static_assert(static_cast<int>(ExportPrintStatus::Skipped) == static_cast<int>(PrintService::ExportResult::Status::Skipped));
        static_assert(static_cast<int>(ExportPrintStatus::Failed) == static_cast<int>(PrintService::ExportResult::Status::Failed));
        static_assert(static_cast<int>(ExportHeadSource::Ppq) == static_cast<int>(PrintService::HeadSource::Ppq));
        static_assert(static_cast<int>(ExportHeadSource::PresentationLatency)
                      == static_cast<int>(PrintService::HeadSource::PresentationLatency));

        std::atomic<int> instanceCounter{0};

        double wallSeconds() noexcept
        {
            return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
        }

        bool onMessageThread() noexcept
        {
            return juce::MessageManager::existsAndIsCurrentThread();
        }

        juce::AudioParameterChoice* makeSwitch(const char* id, const char* name)
        {
            return new juce::AudioParameterChoice(juce::ParameterID{id, 1}, name, juce::StringArray{"off", "on"}, 0);
        }

        bool isOn(const juce::AudioParameterChoice& parameter) noexcept
        {
            return parameter.getIndex() != 0;
        }

        void setSwitch(juce::AudioParameterChoice& parameter, bool on)
        {
            parameter.setValueNotifyingHost(on ? 1.0f : 0.0f);
        }

        const char* detectorName(int detector) noexcept
        {
            switch (static_cast<RenderDetector>(detector))
            {
            case RenderDetector::OfflineFlag: return "the host's offline flag";
            case RenderDetector::MessageThread: return "process() on the message thread";
            case RenderDetector::FastCalls: return "calls faster than real time for 2 s";
            case RenderDetector::None: break;
            }
            return "none";
        }

        const char* stateName(int state) noexcept
        {
            return toString(static_cast<CorridorState>(state));
        }

        const char* roleName(int role) noexcept
        {
            return role == static_cast<int>(ExportRole::Effect) ? "EFFECT" : "MASTER";
        }

        ReturnQuant returnQuantOf(DeckSettings::ReturnQuant quant) noexcept
        {
            switch (quant)
            {
            case DeckSettings::ReturnQuant::Off: return ReturnQuant::Off;
            case DeckSettings::ReturnQuant::Beat: return ReturnQuant::Beat;
            case DeckSettings::ReturnQuant::Bar: break;
            }
            return ReturnQuant::Bar;
        }

       #if SPOOL_TEST_FEATURES
        // failRingBuildsForTest(): 2^56 frames is 2^58 bytes a channel, more than any address space, so the worker's
        // allocation throws std::bad_alloc as it would when memory runs out.
        constexpr std::int64_t kUnbuildableRingFrames = std::int64_t{1} << 56;
       #endif
    }

    //==============================================================================================
    // Construction

    Processor::Processor()
        : AudioProcessor(BusesProperties()
                             .withInput("Input", juce::AudioChannelSet::stereo(), true)
                             .withOutput("Output", juce::AudioChannelSet::stereo(), true)),
          instance(++instanceCounter)
    {
        // The order is fixed with the IDs (6.14): JUCE derives the VST3 IDs from the string IDs, and a host may also
        // remember the order (measure M12).
        speed = new SpeedParameter();
        addParameter(speed);
        stop = makeSwitch("stop", "Tape stop");
        addParameter(stop);
        dip = makeSwitch("dip", "Dip");
        addParameter(dip);
        bend = new LinearParameter(juce::ParameterID{"bend", 1}, "Bend", -1.0, 1.0, 0.0, 2);
        addParameter(bend);
        returnParam = makeSwitch("return", "Return");
        addParameter(returnParam);
        bypass = makeSwitch("bypass", "Bypass");
        addParameter(bypass);

        // The gestures' presses are latched as they happen, whichever thread sets the parameter (6.7).
        stop->addListener(this);
        dip->addListener(this);
        returnParam->addListener(this);

        setLatencySamples(kLatency);
        {
            const std::lock_guard<std::mutex> lock(settingsMutex);
            publishSettingsLocked();
        }
        windowSpeed.store(speed->getValue());

       #if SPOOL_TEST_FEATURES
        testExtensions = makeTestChannelExtensions(*this);
        // The fake host's scenarios slow the export print's writer down so a render outruns it (back-pressure, 6.8.3).
        if (const int slow = juce::SystemStats::getEnvironmentVariable("SPOOL_TEST_SLOW_CAPTURE_MS", {}).getIntValue(); slow > 0)
            print.slowCaptureWriterForTest(slow);
       #endif
        vst3Extensions = makeVst3Extensions(*this, testExtensions.get());
        loadedAt = wallSeconds();

        // Nothing is logged or written here: scanners create plugins only to read them (11.4 rule 8).
        startTimerHz(30);
    }

    Processor::~Processor()
    {
        // The Print service's threads finish the print they are writing (a file print, an export capture), while
        // everything they may use is still here (13.4 #12).
        print.shutdown();
        logExportResult();
        if (vst3Extensions != nullptr)
            detachVst3Extensions(*vst3Extensions);
        stop->removeListener(this);
        dip->removeListener(this);
        returnParam->removeListener(this);
        stopTimer();
       #if SPOOL_TEST_FEATURES
        if (testExtensions != nullptr)
            detachTestChannel(*testExtensions);
       #endif
        drainEvents();
        common::Log::drain();
    }

    //==============================================================================================
    // Lifecycle

    void Processor::prepareToPlay(double newSampleRate, int maximumExpectedSamplesPerBlock)
    {
        const double fs = newSampleRate > 0.0 && std::isfinite(newSampleRate) ? newSampleRate : 48000.0;
        const int block = std::max(1, maximumExpectedSamplesPerBlock);
        {
            // A host that broke the rules and called process() now would meet a half-prepared engine: it waits.
            const juce::ScopedLock processLock(getCallbackLock());
            // A render under way ends here, its notes read from the engine before the prepare resets it (6.8.4).
            if (const RenderDetector ended = detection.reset(); ended != RenderDetector::None)
                finishRender(ended);
            engine.prepare(fs, block);
            // Development only: SPOOL_LOOP_DIAG in the host's environment turns the loop tracker's wide search on.
            engine.setLoopDiagnostics(juce::SystemStats::getEnvironmentVariable("SPOOL_LOOP_DIAG", {}).isNotEmpty());
            sampleRate = fs;
            scratchFrames = block;
            thruOut.assign(static_cast<std::size_t>(block) * 2, 0.0f);
            for (auto& line : thruLine)
                line.fill(0.0f);
            written = 0;
            blocks = 0;
            lastPlayOuts = 0;
            masterOverride = false;
            gestureInRender = false;
            gestureLatch.discard(); // presses from before the prepare are void
            havePreviousCall = false;
            previousPlaying = false;
            lastSpeedValue = speed->getValue();
            lastTapeEngaged = false;
            lastEngineState = static_cast<int>(EngineState::Idle);
            lastRingsAdopted = 0;
            hostResetPending.store(false); // the prepare covers it
            returnRequested.store(false);
            reprimeRequested.store(false);
            liveMix = 0.0f;
            trimGain = 1.0f;
            liveTarget = 0.0f;
            trimTarget = 1.0f;
            publishBlock(0, getTotalNumOutputChannels(), DeckControls{}, DeckTransport{}, false);
        }
        preparedRate.store(fs);
        preparedBlock.store(block);

        // The host said "offline" at setup: that is the render notification too (6.8.4).
        if (isNonRealtime())
            common::notifications::markRenderNotificationSeen();

        latchTail();
        setLatencySamples(desiredLatency.load());
        {
            const std::lock_guard<std::mutex> lock(settingsMutex);
            requestRingLocked();
        }

        // The export print (6.8.3): the capture FIFO, made while the print is armed. A render's own prepare (FL sends
        // setupProcessing(offline) on the message thread just before the first block, M7, M26) is "render start" for
        // the project-name prefill (6.8.5); the first prepare is part of a project load and never reads the title.
        print.prepareCapture(fs, effectivePrintArmed());
        if (prepares.fetch_add(1) == 0)
            loadedAt = wallSeconds();
        else if (isNonRealtime())
            prefillProjectName();

       #if SPOOL_TEST_FEATURES
        // The fake host's file-print hook (scenario 13.4 #13): runs at most once per instance, on the print thread.
        print.startTestRequestFromEnvironment();
       #endif

        active = true;
        common::Log::write(prefix() + "prepared at " + juce::String(fs, 0) + " Hz, blocks up to " + juce::String(block)
                           + (isNonRealtime() ? ", offline" : ", real time") + ", tail "
                           + (std::isinf(tailSeconds.load()) ? juce::String("infinite") : juce::String(tailSeconds.load(), 1) + " s"));
    }

    void Processor::releaseResources()
    {
        // Hosts and scanners also deactivate a plugin they never activated: then there is nothing to end or say, and
        // no log file is made (11.4 rule 8). The host may deactivate from a thread other than the message thread (the
        // fake host's thread plan does): the drain below then waits for the timer's, as the FIFO has one reader, and
        // its lines wait in the log's queue for the message thread.
        if (!std::exchange(active, false))
            return;
        {
            // The host leaves processing (and an offline mode with it): a render under way ends here (6.8.3).
            const juce::ScopedLock processLock(getCallbackLock());
            if (const RenderDetector ended = detection.reset(); ended != RenderDetector::None)
                finishRender(ended);
            masterOverride = false;
            gestureInRender = false;
            DeckBlockStatus b = blockStatus.load();
            b.rendering = 0;
            b.renderDetector = static_cast<std::int32_t>(RenderDetector::None);
            b.masterOverride = 0;
            blockStatus.store(b);
        }
        drainEvents();
        common::Log::write(prefix() + "released");
    }

    void Processor::reset()
    {
        // JUCE's VST3 wrapper calls this for setProcessing(false). The next block treats it as a seek (6.6.5).
        hostResetPending.store(true, std::memory_order_release);
    }

    bool Processor::isBusesLayoutSupported(const BusesLayout& layouts) const
    {
        // Stereo in and out, mono in and out accepted (6.13).
        const auto& in = layouts.getMainInputChannelSet();
        const auto& out = layouts.getMainOutputChannelSet();
        if (in != out)
            return false;
        return out == juce::AudioChannelSet::mono() || out == juce::AudioChannelSet::stereo();
    }

    void Processor::latchTail()
    {
        // 6.13: fixed at activation, because hosts ask for the tail only then: infinite in TAPE in real time (FL keeps
        // processing a backlog), 0 in THRU and in a MASTER-role render, the ring's capacity in an EFFECT-role render of
        // TAPE. A reopened TAPE save waiting for its resume plays THRU, so it has none either (with FL's "Leave
        // remainder" a tail would add that much silence to the export).
        double seconds = 0.0;
        const std::lock_guard<std::mutex> lock(settingsMutex);
        if (tapeSelectedLocked())
        {
            if (!isNonRealtime())
                seconds = std::numeric_limits<double>::infinity();
            else if (stored.exportRole == ExportRole::Effect)
                seconds = stored.ringSec;
        }
        tailSeconds.store(seconds);
    }

    //==============================================================================================
    // Processing

    void Processor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
    {
        const common::AllocationScope countAllocations;
        const juce::ScopedNoDenormals noDenormals;
        midi.clear();

        const int frames = buffer.getNumSamples();
        const int channels = std::min(buffer.getNumChannels(), 2);
        if (frames <= 0 || channels <= 0 || scratchFrames <= 0)
            return; // empty calls return at once (6.6.5)

        const double now = wallSeconds();

        // The host's transport at the block's first sample.
        DeckTransport transport;
        double beatsPerBar = 4.0; // a bar for Return (6.7): the host's time signature, 4/4 without one
        if (auto* head = getPlayHead())
        {
            if (const auto position = head->getPosition())
            {
                transport.playing = position->getIsPlaying();
                if (const auto signature = position->getTimeSignature();
                    signature && signature->numerator > 0 && signature->denominator > 0)
                    beatsPerBar = 4.0 * signature->numerator / signature->denominator;
                if (const auto ppq = position->getPpqPosition(); ppq && std::isfinite(*ppq))
                {
                    transport.hasPpq = true;
                    transport.ppq = *ppq;
                }
                if (const auto bpm = position->getBpm(); bpm && *bpm > 0.0 && std::isfinite(*bpm))
                {
                    transport.hasTempo = true;
                    transport.bpm = *bpm;
                }
                if (position->getIsLooping())
                {
                    if (const auto loop = position->getLoopPoints(); loop && loop->ppqEnd > loop->ppqStart)
                    {
                        transport.looping = true;
                        transport.loopStartPpq = loop->ppqStart;
                        transport.loopEndPpq = loop->ppqEnd;
                    }
                }
            }
        }

        // A host reset since the last block: a seek, and the end of any render (6.6.5, 6.8.3).
        bool discontinuity = false;
        if (hostResetPending.exchange(false, std::memory_order_acq_rel))
        {
            discontinuity = true;
            ++hostResets;
            push({Event::Kind::HostReset, 0, 0, engine.written(), 0.0});
            if (const RenderDetector ended = detection.reset(); ended != RenderDetector::None)
                finishRender(ended);
        }

        // The controls, read once (6.11).
        const float speedValue = speed->getValue();
        const double speedCents = speed->cents();
        const bool bypassed = isOn(*bypass);
        const bool tapeOn = tapeSelected.load(std::memory_order_acquire);
        const int role = exportRole.load(std::memory_order_relaxed);
        // A reported lookahead is part of the latency, which FL removes from the export's head ("Trim PDC silence", FL
        // 26.2 M5). A MASTER-role render then keeps TAPE engaged with the held speed ignored, the engine resting at its
        // offline d0 (66 + LA), so FL's file is the input as late as the latency says, not 66 (6.3, 6.6.1; T3.03).
        const bool reportedDelay = tapeOn && !bypassed && desiredLatency.load(std::memory_order_relaxed) > kLatency;

        // Knowing that an export is happening (6.8.4).
        RenderDetection::Call call;
        call.samples = frames;
        call.sampleRate = sampleRate;
        call.offlineFlag = isNonRealtime();
        call.onMessageThread = onMessageThread();
        call.playing = transport.playing;
        call.wallSeconds = now;
        if (call.offlineFlag)
            common::notifications::markRenderNotificationSeen();
        const RenderDetection::Result found = detection.update(call);
        if (found.ended)
            finishRender(found.endedDetector);
        if (found.started)
        {
            ++renders;
            renderStartedAt = engine.written();
            renderSpeed = speedCents;
            speedMovedInRender = false;
            speedMoveNoted = false;
            gestureInRender = false;
            renderRole = role;
            lastRenderDetector = static_cast<int>(found.detector);
            effectLastSound = -1;
            effectStarved = false;
            const bool atOnce = found.detector != RenderDetector::FastCalls;
            const bool master = role == static_cast<int>(ExportRole::Master);
            masterOverride = master && atOnce && !reportedDelay;
            push({Event::Kind::RenderStarted, static_cast<int>(found.detector), role, engine.written(), 0.0});
            if (!atOnce && master && lastTapeEngaged && speedCents != 0.0)
            {
                notes.fetch_or(kNoteLateRenderDetection, std::memory_order_acq_rel);
                push({Event::Kind::LateNote, 0, 0, engine.written(), 0.0});
            }

            // The export print (6.8.3 step 2): an armed MASTER-role render with a speed is captured from its first
            // block. One found late (detector 3) has lost its head, so it makes no print and the tile says why.
            if (master && printArmedForAudio.load(std::memory_order_acquire))
            {
                if (!atOnce)
                    print.skipCapture(PrintService::SkipReason::FoundLate, renders);
                else if (speedCents == 0.0)
                    print.skipCapture(PrintService::SkipReason::SpeedZero, renders);
                else if (print::checkRate(units::ratioFromCents(speedCents)) != print::RateCheck::Ok)
                    print.skipCapture(PrintService::SkipReason::OutOfRange, renders);
                else
                {
                    PrintService::CaptureStart start;
                    start.sampleRate = sampleRate;
                    start.channels = channels;
                    start.speedCents = speedCents;
                    start.hostBpm = transport.hasTempo ? transport.bpm : 0.0;
                    start.presentationLatency = freshPresentationLatency(now);
                    start.render = renders;
                    if (print.beginCapture(start))
                        push({Event::Kind::CaptureStarted, 0, 0, engine.written(), static_cast<double>(start.presentationLatency)});
                }
            }
        }
        else if (found.upgraded)
        {
            lastRenderDetector = static_cast<int>(found.detector);
            push({Event::Kind::RenderUpgraded, static_cast<int>(found.detector), role, engine.written(), 0.0});
        }
        const bool rendering = found.rendering;
        if (rendering && speedCents != renderSpeed)
        {
            speedMovedInRender = true;
            // 6.8.3 step 7: the print stays at the start's speed, and its tile says where the speed moved.
            if (!speedMoveNoted && print.capturing())
            {
                speedMoveNoted = true;
                print.noteSpeedMoved(transport.hasPpq ? transport.ppq : 0.0, beatsPerBar);
            }
        }

        // The export print's capture (6.8.3 steps 3, 5, 6): the block's input as it came, before the engine works on
        // it in place, with the transport at its first sample. In a render this may wait for room in the FIFO.
        if (rendering && print.capturing())
        {
            const float* input[2] = {buffer.getReadPointer(0), buffer.getReadPointer(channels > 1 ? 1 : 0)};
            PrintService::CaptureBlock block;
            block.frames = frames;
            block.playing = transport.playing;
            block.hasPpq = transport.hasPpq;
            block.ppq = transport.ppq;
            block.bpm = transport.hasTempo ? transport.bpm : 0.0;
            block.beatsPerBar = beatsPerBar;
            print.pushCapture(input, block);
        }

        // An EFFECT render's notes (6.8.4): where its input last had sound, for "N s of slowed audio were cut".
        if (rendering && renderRole == static_cast<int>(ExportRole::Effect))
        {
            for (int channel = 0; channel < channels; ++channel)
            {
                const float* x = buffer.getReadPointer(channel);
                for (int n = frames - 1; n >= 0; --n)
                    if (std::abs(x[n]) > kSilence)
                    {
                        effectLastSound = std::max(effectLastSound, engine.written() + n);
                        break;
                    }
            }
            effectBeatsPerBar = beatsPerBar;
        }

        // The speed moving during playback without the window (6.8.4's automated-speed line).
        if (speedValue != lastSpeedValue)
        {
            if (transport.playing && !rendering && !windowGesture.load(std::memory_order_acquire)
                && speedValue != windowSpeed.load(std::memory_order_relaxed))
                speedAutomated.store(true, std::memory_order_relaxed);
            lastSpeedValue = speedValue;
        }

        // A gap in the calls while playing in real time is treated as a seek (6.6.5). A render may pause for a slow
        // plugin, so gaps count only outside renders.
        if (havePreviousCall && previousPlaying && transport.playing && !rendering)
        {
            const double gap = now - previousCallStart - previousBlockSeconds;
            if (gap > kGapSeconds)
            {
                discontinuity = true;
                ++gaps;
                push({Event::Kind::Gap, 0, 0, engine.written(), gap});
            }
        }
        havePreviousCall = true;
        previousCallStart = now;
        previousBlockSeconds = static_cast<double>(frames) / sampleRate;
        previousPlaying = transport.playing;

        // The gestures (6.7): the parameters as they are now, and the presses latched since the last block (the listener
        // notes changes made between blocks; noting the levels here catches the host's automation, which JUCE applies
        // once per block).
        GestureControls gestures;
        gestures.stop = isOn(*stop);
        gestureLatch.note(GestureLatch::Trigger::Stop, gestures.stop);
        gestureLatch.note(GestureLatch::Trigger::Dip, isOn(*dip));
        gestureLatch.note(GestureLatch::Trigger::Return, isOn(*returnParam));
        const GestureLatch::Edges pressed = gestureLatch.take();
        gestures.stopPressed = pressed.stopPressed;
        gestures.dipPressed = pressed.dipPressed;
        gestures.returnPressed = pressed.returnPressed;
        gestures.bend = bend->plain();
        gestures.stopMs = stopMs.load(std::memory_order_relaxed);
        gestures.startMs = startMs.load(std::memory_order_relaxed);
        gestures.dipRatio = dipRatio.load(std::memory_order_relaxed);
        gestures.dipBeats = dipBeats.load(std::memory_order_relaxed);
        gestures.bendRangePct = bendRangePct.load(std::memory_order_relaxed);
        gestures.returnQuant = static_cast<ReturnQuant>(returnQuant.load(std::memory_order_relaxed));

        DeckControls controls;
        controls.speedCents = speedCents;
        // TAPE: the mode, not bypassed (bypass is THRU behind the 10 ms crossfade, 6.13), and not a MASTER render unless
        // a reported lookahead must stay as delay; a MASTER render ignores the held speed (6.8.4). Gestures render in a
        // MASTER render too (6.6.3 EXPORT, 6.7): from the first press, or a move still under way, TAPE is engaged (the
        // engine, at rest, is the delayed input bit for bit) and stays so to the render's end.
        const bool masterRender = rendering && role == static_cast<int>(ExportRole::Master);
        if (!rendering)
            gestureInRender = false;
        else if (masterRender && !gestureInRender)
        {
            const CorridorStatus& before = engine.status();
            gestureInRender = gestures.stopPressed || gestures.dipPressed || gestures.returnPressed
                              || gestures.bend != 0.0 || before.gesture != GestureKind::None || before.returnPending
                              || before.bendFactor != 1.0;
        }
        controls.tape = tapeOn && !bypassed && (!masterRender || reportedDelay || gestureInRender);
        controls.ignoreSpeed = masterRender;
        // An EFFECT render plays out the slowed audio a stop leaves behind the head before the stop's fade (6.6.5): FL
        // ends the song's render with a stop and renders "Leave remainder" only while the output has sound (M27). A
        // render found by the message thread or by fast calls has ended at that stop (RenderDetection), so it flushes.
        // Real time and the MASTER role flush too (deck.19 checks both).
        controls.playOut = rendering && renderRole == static_cast<int>(ExportRole::Effect);
        controls.gestures = gestures;
        controls.beatsPerBar = beatsPerBar;
        controls.glideMs = glideMs.load(std::memory_order_relaxed);
        controls.returnToRest = returnRequested.exchange(false, std::memory_order_acq_rel);
        controls.discontinuity = discontinuity;
        controls.lookaheadSeconds = lookaheadSeconds.load(std::memory_order_relaxed);
        controls.reportLookahead = reportLookahead.load(std::memory_order_relaxed);
        controls.hostTicksPerBeat = kHostTicksPerBeat;
        // The window's loop control and Re-prime (6.6.4, 8.7).
        controls.loop = static_cast<LoopTracker::Setting>(loopSetting.load(std::memory_order_relaxed));
        controls.typedLoopBars = typedLoopBars.load(std::memory_order_relaxed);
        controls.reprime = reprimeRequested.exchange(false, std::memory_order_acq_rel);
        transport.offline = rendering;

        // The live output (6.6.6): hold to hear live crossfades to the input as THRU plays it, and the monitor trim
        // scales TAPE's real-time output. Neither ever reaches a render or a bypassed Deck.
        const bool liveOutput = tapeOn && !bypassed && !rendering;
        liveTarget = liveOutput && hearLiveHeld.load(std::memory_order_relaxed) ? 1.0f : 0.0f;
        trimTarget = liveOutput ? static_cast<float>(std::pow(10.0, monitorTrimDb.load(std::memory_order_relaxed) / 20.0)) : 1.0f;
        if (rendering)
        {
            // A render gets neither from its first sample: no glide out of them into FL's file.
            liveMix = 0.0f;
            trimGain = 1.0f;
        }
        const DeckTransport blockTransport = transport;

        // The engine, in place. JUCE never passes more than the prepared block; longer calls are cut anyway.
        float* left = buffer.getWritePointer(0);
        float* right = channels > 1 ? buffer.getWritePointer(1) : left;
        for (int done = 0; done < frames;)
        {
            const int chunk = std::min(frames - done, scratchFrames);
            processChunk(left + done, right + done, chunk, transport, controls);
            done += chunk;
            controls.returnToRest = false;
            controls.discontinuity = false;
            controls.reprime = false;
            controls.gestures.stopPressed = false;
            controls.gestures.dipPressed = false;
            controls.gestures.returnPressed = false;
            if (transport.playing && transport.hasPpq && transport.hasTempo)
                transport.ppq += static_cast<double>(chunk) * transport.bpm / (60.0 * sampleRate);
        }
        for (int channel = channels; channel < buffer.getNumChannels(); ++channel)
            buffer.clear(channel, 0, frames);

        // The output's peak for the window (6.6.6).
        float peak = 0.0f;
        for (int channel = 0; channel < channels; ++channel)
            peak = std::max(peak, buffer.getMagnitude(channel, 0, frames));
        float previousPeak = outputPeak.load(std::memory_order_relaxed);
        while (peak > previousPeak && !outputPeak.compare_exchange_weak(previousPeak, peak, std::memory_order_relaxed))
        {
        }

        // The lookahead the engine applied, and the latency that goes with it: it changes only while stopped (6.13).
        // A reported lookahead is part of the latency in TAPE, where the head rests at 66 + LA.
        const CorridorStatus& engineStatus = engine.status();
        // An EFFECT render whose speed-up ran out of input while the song played (6.8.4): "speed-up played at 1.00x from
        // bar X". After the song's end the PPQ is the restart position, which names no bar of it.
        if (rendering && renderRole == static_cast<int>(ExportRole::Effect) && !effectStarved
            && engineStatus.playing && engineStatus.state == CorridorState::Starved)
        {
            effectStarved = true;
            effectStarvedPpq = blockTransport.hasPpq ? blockTransport.ppq : 0.0;
        }
        // A stop in an EFFECT render began a play-out (6.6.5): the log says how much slowed audio it plays.
        if (engineStatus.playOuts != lastPlayOuts)
        {
            lastPlayOuts = engineStatus.playOuts;
            const double rate = engineStatus.requestedRate > 0.0 ? engineStatus.requestedRate : 1.0;
            push({Event::Kind::PlayOut, 0, 0, engineStatus.playOutAt, engineStatus.playOutBacklog / sampleRate / rate});
        }
        if (!engineStatus.lookaheadPending)
        {
            appliedLookahead = controls.lookaheadSeconds;
            appliedReport = controls.reportLookahead;
        }
        if (!engineStatus.playing && !engineStatus.lookaheadPending)
            desiredLatency.store(appliedReport && tapeOn ? static_cast<int>(engineStatus.restLag) : kLatency);

        lastTapeEngaged = controls.tape;
        publishBlock(frames, channels, controls, blockTransport, bypassed);
    }

    void Processor::processChunk(float* left, float* right, int frames, const DeckTransport& transport,
                                 const DeckControls& controls) noexcept
    {
        // The plain 66-sample delay, kept apart from the engine so a MASTER render found at once is the delayed input
        // from its first sample, bit for bit, even while the engine fades TAPE out (6.8.4). Written always, so it is
        // ready whenever a render starts.
        constexpr std::int64_t mask = kThruLength - 1;
        float* thruLeft = thruOut.data();
        float* thruRight = thruOut.data() + scratchFrames;
        for (int i = 0; i < frames; ++i)
        {
            const std::int64_t at = written + i;
            thruLine[0][static_cast<std::size_t>(at & mask)] = left[i];
            thruLine[1][static_cast<std::size_t>(at & mask)] = right[i];
            thruLeft[i] = thruLine[0][static_cast<std::size_t>((at - kLatency) & mask)];
            thruRight[i] = thruLine[1][static_cast<std::size_t>((at - kLatency) & mask)];
        }

        engine.process(left, right, left, right, frames, transport, controls);

        // A gesture in a MASTER render is the engine's (6.7): the line gives way to it.
        if (masterOverride && !gestureInRender)
        {
            std::memcpy(left, thruLeft, static_cast<std::size_t>(frames) * sizeof(float));
            if (right != left)
                std::memcpy(right, thruRight, static_cast<std::size_t>(frames) * sizeof(float));
        }

        // The live output (6.6.6): hold to hear live and the monitor trim, each gliding over 10 ms. At rest (nothing
        // held, no trim) the engine's output passes untouched, bit for bit.
        if (liveMix != 0.0f || liveTarget != 0.0f || trimGain != 1.0f || trimTarget != 1.0f)
        {
            const float step = static_cast<float>(1000.0 / (kLiveFadeMs * sampleRate));
            for (int i = 0; i < frames; ++i)
            {
                liveMix = liveMix < liveTarget ? std::min(liveTarget, liveMix + step) : std::max(liveTarget, liveMix - step);
                trimGain = trimGain < trimTarget ? std::min(trimTarget, trimGain + step) : std::max(trimTarget, trimGain - step);
                const float tape = 1.0f - liveMix;
                left[i] = (tape * left[i] + liveMix * thruLeft[i]) * trimGain;
                if (right != left)
                    right[i] = (tape * right[i] + liveMix * thruRight[i]) * trimGain;
            }
        }
        written += frames;
    }

    void Processor::finishRender(RenderDetector detector) noexcept
    {
        // 6.8.4: after a MASTER render in which the speed moved, a sticky note.
        const bool moved = speedMovedInRender;
        if (renderRole == static_cast<int>(ExportRole::Master) && moved)
            notes.fetch_or(kNoteSpeedNotRendered, std::memory_order_acq_rel);

        // The export print's capture ends here: the host left offline mode, re-prepared, reset or released the Deck
        // (6.8.3 step 6). The writer drains what is left and writes the print.
        print.endCapture();

        // 6.8.4, after an EFFECT render: slowed audio still waiting behind the read head was cut from FL's file, and a
        // speed-up that starved played at 1.00x from there on. The head is where the render left it: behind the last
        // sound if the host stopped calling at the song's end or during the play-out of 6.6.5 (every caller comes here
        // before the engine is reset), past it once the play-out ended, so then nothing was cut.
        if (renderRole == static_cast<int>(ExportRole::Effect))
        {
            const CorridorStatus& s = engine.status();
            const double head = toDouble(engine.readPosition());
            const double unplayed = static_cast<double>(effectLastSound + 1) - head;
            if (effectLastSound >= 0 && s.tapeRequested && unplayed > 0.01 * sampleRate)
            {
                const double rate = s.requestedRate > 0.0 ? s.requestedRate : 1.0;
                effectCutSeconds.store(unplayed / sampleRate / rate, std::memory_order_relaxed);
                notes.fetch_or(kNoteEffectBacklogCut, std::memory_order_acq_rel);
            }
            if (effectStarved)
            {
                effectStarvedBar.store(std::max(0.0, effectStarvedPpq) / std::max(1e-9, effectBeatsPerBar) + 1.0,
                                       std::memory_order_relaxed);
                notes.fetch_or(kNoteEffectStarved, std::memory_order_acq_rel);
            }
            effectLastSound = -1;
            effectStarved = false;
        }
        masterOverride = false;
        speedMovedInRender = false;
        push({Event::Kind::RenderEnded, static_cast<int>(detector), moved ? 1 : 0, engine.written(), 0.0});
    }

    void Processor::publishBlock(int frames, int channels, const DeckControls& controls, const DeckTransport& transport,
                                 bool bypassed) noexcept
    {
        const CorridorStatus& s = engine.status();
        if (frames > 0)
            ++blocks;

        DeckBlockStatus b;
        b.blocks = blocks;
        b.written = engine.written();
        b.lastBlockSize = frames;
        b.channels = channels;
        b.engineState = static_cast<std::int32_t>(s.state);
        b.tapeRequested = s.tapeRequested ? 1 : 0;
        b.stateSince = s.stateSince;
        b.ringReady = s.ringReady ? 1 : 0;
        b.playing = s.playing ? 1 : 0;
        b.offline = s.offline ? 1 : 0;
        b.crossfading = s.crossfading ? 1 : 0;
        b.lookaheadPending = s.lookaheadPending ? 1 : 0;
        b.speedClamped = s.speedClamped ? 1 : 0;
        b.lastDiscontinuity = s.lastDiscontinuity;
        b.restLag = s.restLag;
        b.lag = s.lag;
        b.bank = s.bank;
        b.corridor = s.corridor;
        b.requestedRate = s.requestedRate;
        b.playedRate = s.playedRate;
        b.sagStartedAt = s.sagStartedAt;
        b.sagLength = s.sagLength;
        b.starts = s.starts;
        b.stops = s.stops;
        b.seeks = s.seeks;
        b.returns = s.returns;
        b.ringFulls = s.ringFulls;
        b.sags = s.sags;
        b.ringsAdopted = s.ringsAdopted;
        b.floorReads = s.floorReads;
        b.wallViolations = s.wallViolations;
        b.speedCents = controls.speedCents;
        b.tapeEngaged = controls.tape ? 1 : 0;
        b.bypassed = bypassed ? 1 : 0;
        b.masterOverride = masterOverride && !gestureInRender ? 1 : 0;
        b.hostTempoValid = transport.hasTempo ? 1 : 0;
        b.hostBpm = transport.bpm;
        b.ppqValid = transport.hasPpq ? 1 : 0;
        b.looping = transport.looping ? 1 : 0;
        b.ppq = transport.ppq;
        b.rendering = detection.rendering() ? 1 : 0;
        b.renderDetector = static_cast<std::int32_t>(detection.detector());
        b.renders = renders;
        b.renderStartedAt = renderStartedAt;
        b.lastRenderDetector = lastRenderDetector;
        b.gaps = gaps;
        b.resets = hostResets;
        b.allocations = common::countedAllocations();
        b.appliedLookaheadSeconds = appliedLookahead;
        b.appliedReportLookahead = appliedReport ? 1 : 0;
        b.desiredLatency = desiredLatency.load(std::memory_order_relaxed);

        // MS3, for the window (T3.07).
        b.loopStatus = static_cast<std::int32_t>(s.loopStatus);
        b.loopSource = static_cast<std::int32_t>(s.loopSource);
        b.loopCause = static_cast<std::int32_t>(s.loopCause);
        b.loopFitsRing = s.loopFitsRing ? 1 : 0;
        b.loopTempoSteady = s.loopTempoSteady ? 1 : 0;
        b.slipReady = s.slipReady ? 1 : 0;
        b.notRepeating = s.notRepeating ? 1 : 0;
        b.lastSpliceRefused = s.lastSpliceRefused ? 1 : 0;
        b.loopBeats = s.loopBeats;
        b.loopSamples = s.loopSamples;
        b.primingLeft = s.primingLeft;
        b.nextSpliceIn = s.nextSpliceIn;
        b.splices = s.splices;
        b.refusals = s.refusals;
        b.reprimes = s.reprimes;
        b.lastSpliceAt = s.lastSpliceAt;
        b.lastSpliceCorrelation = s.lastSpliceCorrelation;
        b.heardKnown = s.heard.known ? 1 : 0;
        b.heardHasPpq = s.heard.hasPpq ? 1 : 0;
        b.heardPpq = s.heard.ppq;
        b.beatsPerBar = controls.beatsPerBar;
        b.preRoll = s.preRoll;
        b.preRollLeft = s.preRollLeft;
        b.lookahead = s.lookahead;
        b.preRolls = s.preRolls;
        b.preRollLoop = s.preRollLoop ? 1 : 0;
        b.lookaheadCapped = s.lookaheadCapped ? 1 : 0;
        b.reachMaxRate = s.reachMaxRate;
        b.reachUnlimited = s.reachUnlimited ? 1 : 0;
        b.gesture = static_cast<std::int32_t>(s.gesture);
        b.bankLeft = s.bankLeft;
        b.ringFullIn = s.ringFullIn;
        b.gestureFactor = s.gestureFactor;
        b.gestureLeft = s.gestureLeft;
        b.bendFactor = s.bendFactor;
        b.returnBeatsLeft = s.returnBeatsLeft;
        b.returnIn = s.returnIn;
        b.returnPending = s.returnPending ? 1 : 0;
        b.hearLive = liveTarget > 0.0f ? 1 : 0;
        b.gestureStops = s.gestureStops;
        b.gestureStarts = s.gestureStarts;
        b.dips = s.dips;
        b.lateStarts = s.lateStarts;
        b.lastLate = s.lastLate;
        b.monitorTrimDb = trimTarget < 1.0f ? 20.0 * std::log10(static_cast<double>(trimTarget)) : 0.0;
        blockStatus.store(b);

        if (frames > 0 && b.engineState != lastEngineState)
        {
            push({Event::Kind::State, lastEngineState, b.engineState, s.stateSince, 0.0});
            lastEngineState = b.engineState;
        }
        if (s.ringsAdopted != lastRingsAdopted)
        {
            lastRingsAdopted = s.ringsAdopted;
            push({Event::Kind::RingAdopted, 0, 0, engine.written(), static_cast<double>(s.corridor) / sampleRate});
        }
        if (s.loopCheck.at >= 0 && (s.loopCheck.count != lastLoopChecks || s.loopCheck.at != lastLoopCheckAt))
        {
            // Each comparison of a pass with the one before goes to the log in full: why a loop was or was not taken.
            const auto& check = s.loopCheck;
            lastLoopChecks = check.count;
            lastLoopCheckAt = check.at;
            push({Event::Kind::LoopCheck, check.confirmed ? 1 : 0, static_cast<std::int32_t>(check.wraps), check.at, check.best});
            push({Event::Kind::LoopCheckSpan, static_cast<std::int32_t>(check.at - check.from), check.exactUsable ? 1 : 0,
                  check.wholeLag, check.lambda});
            for (std::size_t k = 0; k < check.c.size(); ++k)
                push({Event::Kind::LoopCheckLag, static_cast<std::int32_t>(k), static_cast<std::int32_t>(check.c.size()), check.wholeLag,
                      check.c[k]});
            if (check.wideBest > -1.5)
                push({Event::Kind::LoopCheckWide, check.wideOffset, 0, check.wholeLag, check.wideBest});
        }
    }

    //==============================================================================================
    // Events and the timer (message thread)

    void Processor::push(const Event& e) noexcept
    {
        if (eventFifo.getFreeSpace() < 1)
        {
            droppedEvents.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        const auto scope = eventFifo.write(1);
        if (scope.blockSize1 > 0)
            events[static_cast<std::size_t>(scope.startIndex1)] = e;
        else if (scope.blockSize2 > 0)
            events[static_cast<std::size_t>(scope.startIndex2)] = e;
    }

    void Processor::drainEvents()
    {
        // juce::AbstractFifo has one reader: the timer drains on the message thread, releaseResources on the thread the
        // host deactivates from, the destructor last. None of them is the audio thread, so they may wait for each other.
        const std::lock_guard<std::mutex> lock(eventDrainMutex);
        const int ready = eventFifo.getNumReady();
        if (ready > 0)
        {
            const auto scope = eventFifo.read(ready);
            for (int i = 0; i < scope.blockSize1; ++i)
                logEvent(events[static_cast<std::size_t>(scope.startIndex1 + i)]);
            for (int i = 0; i < scope.blockSize2; ++i)
                logEvent(events[static_cast<std::size_t>(scope.startIndex2 + i)]);
        }
        if (const auto dropped = droppedEvents.exchange(0, std::memory_order_relaxed); dropped > 0)
            common::Log::write(prefix() + juce::String(static_cast<juce::int64>(dropped)) + " events were not logged (the queue was full)");
    }

    void Processor::logEvent(const Event& e)
    {
        const juce::String at = " at w=" + juce::String(e.w);
        juce::String text;
        switch (e.kind)
        {
        case Event::Kind::RenderStarted:
            text = juce::String("render detected by ") + detectorName(e.a) + at + ", " + roleName(e.b) + " role"
                   + (e.b == static_cast<int>(ExportRole::Master) ? ": FL's file gets the delayed input" : ": FL's file gets TAPE");
            break;
        case Event::Kind::RenderEnded:
            text = juce::String("render ended (") + detectorName(e.a) + ")" + at + (e.b != 0 ? ", the speed moved during it" : "");
            break;
        case Event::Kind::RenderUpgraded:
            text = juce::String("render now known from ") + detectorName(e.a) + at;
            break;
        case Event::Kind::Gap:
            text = "a gap of " + juce::String(e.x * 1000.0, 1) + " ms in the host's calls, treated as a seek" + at;
            break;
        case Event::Kind::HostReset:
            text = "host reset, treated as a seek" + at;
            break;
        case Event::Kind::State:
            text = juce::String("state ") + stateName(e.a) + " -> " + stateName(e.b) + at;
            break;
        case Event::Kind::RingAdopted:
            text = "ring in use: " + juce::String(e.x, 1) + " s" + at;
            break;
        case Event::Kind::LateNote:
            text = juce::String("note: ") + common::notifications::kLateRenderDetectionNote;
            break;
        case Event::Kind::CaptureStarted:
            text = "export print: capture started" + at
                   + (e.x >= 0.0 ? ", input presentation latency " + juce::String(static_cast<juce::int64>(e.x)) + " samples"
                                 : juce::String(", no input presentation latency"));
            break;
        case Event::Kind::PlayOut:
            text = "the transport stopped" + at + " in the EFFECT render: TAPE plays out " + juce::String(e.x, 2)
                   + " s of slowed audio, then stops";
            break;
        case Event::Kind::LoopCheck:
            text = "loop check" + at + ": correlation " + juce::String(e.x, 4) + " with the pass before (0.9 or more confirms), wrap "
                   + juce::String(e.b) + (e.a != 0 ? ": loop confirmed" : ": no match");
            break;
        case Event::Kind::LoopCheckSpan:
            text = "loop check window: " + juce::String(e.a) + " samples, one loop back is " + juce::String(e.w)
                   + " samples whole, Lambda " + juce::String(e.x, 3) + (e.b != 0 ? "" : ", the exact lag was not usable");
            break;
        case Event::Kind::LoopCheckWide:
            text = "loop check, wide search: the best match is " + juce::String(e.x, 4) + " at " + juce::String(e.w + e.a) + " samples back ("
                   + juce::String(e.a) + " from one loop)";
            break;
        case Event::Kind::LoopCheckLag:
            text = "loop check lag " + (e.a == e.b - 1 ? juce::String("Lambda (exact)") : juce::String(e.w + e.a - (e.b - 2) / 2))
                   + ": " + (e.x < -1.5 ? juce::String("not measured") : "correlation " + juce::String(e.x, 4));
            break;
        }
        common::Log::write(prefix() + text);
    }

    void Processor::logExportResult()
    {
        // Each change of the export print's state is logged once, and PRINT INCOMPLETE raises a notification (8.8).
        const PrintService::ExportResult r = print.exportResult();
        const int status = static_cast<int>(r.status);
        if (r.status == PrintService::ExportResult::Status::None
            || (r.render == loggedExportRender && status == loggedExportStatus && r.provisional == loggedExportProvisional))
            return;
        loggedExportRender = r.render;
        loggedExportStatus = status;
        loggedExportProvisional = r.provisional;
        auto headText = [&r] {
            switch (r.head)
            {
            case PrintService::HeadSource::PresentationLatency: return "by the presentation latency";
            case PrintService::HeadSource::Ppq: return "by the PPQ";
            case PrintService::HeadSource::None: break;
            }
            return "not trimmed";
        };
        juce::String text = "export print (render " + juce::String(static_cast<juce::int64>(r.render)) + "): ";
        switch (r.status)
        {
        case PrintService::ExportResult::Status::Capturing:
            text << (r.provisional ? "provisional print " + r.file.getFullPathName() + ", " + juce::String(r.frames) + " frames"
                                   : juce::String("capturing"));
            break;
        case PrintService::ExportResult::Status::Done:
        case PrintService::ExportResult::Status::Incomplete:
            text << (r.status == PrintService::ExportResult::Status::Done ? "done " : "incomplete ") << r.file.getFullPathName()
                 << ", " << juce::String(r.frames) << " frames from " << juce::String(r.sourceFrames) << ", head "
                 << juce::String(r.headFrames) << " " << headText();
            if (r.status == PrintService::ExportResult::Status::Incomplete)
                text << "; " << r.message;
            break;
        case PrintService::ExportResult::Status::Skipped:
        case PrintService::ExportResult::Status::Failed:
            text << (r.status == PrintService::ExportResult::Status::Skipped ? "skipped: " : "failed: ") << r.message;
            break;
        case PrintService::ExportResult::Status::None:
            break;
        }
        if (!r.notes.isEmpty())
            text << " (" << r.notes.joinIntoString("; ") << ")";
        common::Log::write(prefix() + text);
        if (r.status == PrintService::ExportResult::Status::Incomplete)
            common::notifications::show("PRINT INCOMPLETE", r.message);
    }

    void Processor::timerCallback()
    {
        drainEvents();
        // The lines other threads logged wait in the log's queue (JUCE's assertions on the audio thread among them):
        // they go into the file here, on the message thread (6.11, 11.3).
        common::Log::drain();

        // A latency change applies while stopped (6.13); JUCE tells the host (restartComponent with kLatencyChanged).
        const int latency = desiredLatency.load(std::memory_order_relaxed);
        if (latency != getLatencySamples())
        {
            setLatencySamples(latency);
            common::Log::write(prefix() + "latency reported: " + juce::String(latency) + " samples");
        }

        // 9.7 (T3.06): a file loaded into the Print panel, or changed on disk since, is analysed on the worker. The
        // panel's file is also looked at about once a second (two stat calls when it is unchanged), so a file FL
        // exported over again is analysed again without being dropped again.
        if (const std::uint64_t change = print.changeCount(); change != lastPrintChange)
        {
            lastPrintChange = change;
            analysisFollowTicks = 0;
            const PrintService::SourceInfo source = print.source();
            if (source.state == PrintService::SourceInfo::State::Loading || source.state == PrintService::SourceInfo::State::Ready)
                analysis.follow(source.file);
            logExportResult();
        }
        else if (++analysisFollowTicks >= kAnalysisFollowTicks)
        {
            analysisFollowTicks = 0;
            const PrintService::SourceInfo source = print.source();
            if (source.state == PrintService::SourceInfo::State::Ready)
                analysis.follow(source.file);
        }
    }

    AnalysisService::FileResult Processor::printAnalysis() const
    {
        return analysis.resultFor(print.source().file);
    }

    juce::String Processor::prefix() const
    {
        return "deck #" + juce::String(instance) + ": ";
    }

    //==============================================================================================
    // Settings

    bool Processor::tapeSelectedLocked() const noexcept
    {
        return stored.mode == DeckMode::Tape && !resumePending;
    }

    void Processor::publishSettingsLocked()
    {
        tapeSelected.store(tapeSelectedLocked(), std::memory_order_release);
        exportRole.store(static_cast<int>(stored.exportRole), std::memory_order_relaxed);
        glideMs.store(stored.glideMs, std::memory_order_relaxed);
        lookaheadSeconds.store(stored.lookaheadSec, std::memory_order_relaxed);
        reportLookahead.store(stored.reportLookahead, std::memory_order_relaxed);
        stopMs.store(stored.stopMs, std::memory_order_relaxed);
        startMs.store(stored.startMs, std::memory_order_relaxed);
        dipRatio.store(stored.dipRatio, std::memory_order_relaxed);
        dipBeats.store(stored.dipBeats, std::memory_order_relaxed);
        bendRangePct.store(stored.bendRangePct, std::memory_order_relaxed);
        returnQuant.store(static_cast<int>(returnQuantOf(stored.returnQuant)), std::memory_order_relaxed);
        // The loop control (6.6.4): AUTO, OFF, or TYPED with its bars (4 until a length is typed).
        LoopTracker::Setting loop = LoopTracker::Setting::Auto;
        if (stored.loopSlip == DeckSettings::LoopSlip::Off)
            loop = LoopTracker::Setting::Off;
        else if (stored.loopSlip == DeckSettings::LoopSlip::Typed)
            loop = LoopTracker::Setting::Typed;
        loopSetting.store(static_cast<int>(loop), std::memory_order_relaxed);
        typedLoopBars.store(static_cast<double>(stored.loopBars.value_or(4)), std::memory_order_relaxed);
        monitorTrimDb.store(stored.monitorTrimDb, std::memory_order_relaxed);
        const bool armed = stored.printArmed && !resumePending && !armingSuspended;
        printArmedForAudio.store(armed, std::memory_order_release);
        print.setExportSetup(exportSetupLocked());
        // Armed after the last prepare: the capture FIFO is made now, so a render found without a new prepare is still
        // captured (a prepare makes it otherwise, 6.8.3).
        if (armed && preparedRate.load() > 0.0)
            print.ensureCaptureFifo(preparedRate.load());
    }

    PrintService::ExportSetup Processor::exportSetupLocked() const
    {
        // 6.8.5 and 6.14: what names and files the next export's print.
        PrintService::ExportSetup setup;
        setup.project = stored.projectName;
        if (juce::File::isAbsolutePath(stored.printFolder))
            setup.folder = juce::File(stored.printFolder);
        if (stored.tempoRef == DeckSettings::TempoRef::Original)
            setup.sourceBpm = stored.sourceBpm;
        else
            setup.sourceBpm = stored.originalBpm;
        if (!setup.sourceBpm.has_value() && stored.manualForce)
            setup.sourceBpm = stored.manualBpm;
        if (stored.key.isNotEmpty())
            setup.sourceKey = keys::parseKey(stored.key.toStdString());
        setup.tuningCents = stored.tuningCents;
        return setup;
    }

    PrintService::Config Processor::printConfig(AnalysisService& analysisService)
    {
        PrintService::Config config;
        config.analysis = &analysisService;
       #if SPOOL_TEST_FEATURES
        // Development builds: SPOOL_TEST_SETTINGS names the settings file the tests use instead of the user's.
        const juce::String path = juce::SystemStats::getEnvironmentVariable("SPOOL_TEST_SETTINGS", {});
        if (juce::File::isAbsolutePath(path))
        {
            config.settingsFile = juce::File(path);
            config.settingsMutexName = "Local\\Spool.Settings.test-" + juce::String::toHexString(path.hashCode64());
        }
       #endif
        return config;
    }

    void Processor::notePresentationLatency(bool input, int busIndex, std::int64_t samples) noexcept
    {
        // 6.8.3 step 5, source 1 (M7): only the main input's value; the output's is the device's latency.
        if (!input || busIndex != 0 || samples < 0)
            return;
        presentationLatencyAt.store(0.0, std::memory_order_release);
        presentationLatencySamples.store(samples, std::memory_order_release);
        presentationLatencyAt.store(wallSeconds(), std::memory_order_release);
    }

    std::int64_t Processor::freshPresentationLatency(double now) const noexcept
    {
        // The time is read on both sides of the value: a value stored meanwhile is not taken with another's time.
        for (int attempt = 0; attempt < 3; ++attempt)
        {
            const double before = presentationLatencyAt.load(std::memory_order_acquire);
            const std::int64_t samples = presentationLatencySamples.load(std::memory_order_acquire);
            const double after = presentationLatencyAt.load(std::memory_order_acquire);
            if (before != after)
                continue;
            if (before <= 0.0 || samples < 0 || now - before > kPresentationLatencyFreshSeconds)
                return -1;
            return samples;
        }
        return -1;
    }

    bool Processor::titleReadAllowedLocked() const
    {
        // Never during a project load (6.8.5, M28): not before the first prepare, and not until kTitleSettleSeconds after
        // the construction, a state restore or the first prepare.
        return prepares > 0 && wallSeconds() - loadedAt >= kTitleSettleSeconds;
    }

    bool Processor::prefillProjectName()
    {
        if (!onMessageThread())
            return false;
        {
            const std::lock_guard<std::mutex> lock(settingsMutex);
            if (stored.projectName.isNotEmpty() || !titleReadAllowedLocked())
                return false;
        }
        const juce::String title = PrintService::flMainWindowTitle();
        const std::optional<juce::String> name = PrintService::projectNameFromTitle(title);
        if (!name.has_value())
            return false;
        {
            const std::lock_guard<std::mutex> lock(settingsMutex);
            if (stored.projectName.isNotEmpty())
                return false;
            stored.projectName = *name;
            publishSettingsLocked();
        }
        common::Log::write(prefix() + "project name '" + *name + "' taken from FL's window title");
        return true;
    }

    void Processor::parameterValueChanged(int parameterIndex, float newValue)
    {
        // 6.7: a rising edge of stop, dip or return is latched here, on whatever thread set the parameter, so a switch
        // on and off again before the next block is still a press.
        const bool on = newValue >= 0.5f;
        if (parameterIndex == stop->getParameterIndex())
            gestureLatch.note(GestureLatch::Trigger::Stop, on);
        else if (parameterIndex == dip->getParameterIndex())
            gestureLatch.note(GestureLatch::Trigger::Dip, on);
        else if (parameterIndex == returnParam->getParameterIndex())
            gestureLatch.note(GestureLatch::Trigger::Return, on);
    }

    void Processor::parameterGestureChanged(int, bool)
    {
    }

    void Processor::requestRingLocked()
    {
        // 6.6.1: the ring is built the first time TAPE is selected, and again when its size or the rate changes. A Deck
        // that stays in THRU as an Inspector costs no memory. A build that failed (out of memory) is no request kept:
        // the next call asks again (TAPE chosen again, a prepare, a restore or any setting), and the window shows RING
        // FAILED until a build succeeds.
        const double fs = preparedRate.load();
        if (!(fs > 0.0) || !tapeSelectedLocked())
            return;
        const std::int64_t frames = CorridorEngine::ringFramesFor(stored.ringSec, fs);
        if (frames == ringRequestedFrames && !ringWorker.failed())
            return;
        ringRequestedFrames = frames;
        ++ringRequests;
       #if SPOOL_TEST_FEATURES
        if (failRingBuilds > 0)
        {
            --failRingBuilds;
            ringWorker.request(kUnbuildableRingFrames);
            return;
        }
       #endif
        ringWorker.request(frames);
    }

   #if SPOOL_TEST_FEATURES
    void Processor::failRingBuildsForTest(int count)
    {
        const std::lock_guard<std::mutex> lock(settingsMutex);
        failRingBuilds = std::max(0, count);
    }
   #endif

    Placement Processor::placementLocked() const
    {
        switch (stored.placement)
        {
        case PlacementSetting::Master: return Placement::Master;
        case PlacementSetting::Track: return Placement::Track;
        case PlacementSetting::Auto: break;
        }
        if (!trackNameKnown)
            return Placement::Unknown;
        // FL names its master track "Master" (measure M28).
        return hostTrackName.trim().equalsIgnoreCase("Master") ? Placement::Master : Placement::Track;
    }

    void Processor::setMode(DeckMode mode)
    {
        {
            const std::lock_guard<std::mutex> lock(settingsMutex);
            stored.mode = mode;
            resumePending = false;
            publishSettingsLocked();
            requestRingLocked();
        }
        markStateChanged();
        common::Log::write(prefix() + "mode " + (mode == DeckMode::Tape ? "TAPE" : "THRU"));
    }

    void Processor::resumeTape()
    {
        {
            const std::lock_guard<std::mutex> lock(settingsMutex);
            if (!resumePending)
                return;
            resumePending = false;
            publishSettingsLocked();
            requestRingLocked();
        }
        markStateChanged();
        common::Log::write(prefix() + "TAPE resumed");
    }

    void Processor::markStateChanged()
    {
        // A stored setting changed by the user: the host marks the project modified (JUCE's setDirty), as it does for
        // a parameter edit. A restored state changes nothing the user did, so setStateInformation does not call this.
        updateHostDisplay(juce::AudioProcessorListener::ChangeDetails{}.withNonParameterStateChanged(true));
    }

    void Processor::requestReturn() noexcept
    {
        returnRequested.store(true, std::memory_order_release);
    }

    void Processor::requestReprime() noexcept
    {
        reprimeRequested.store(true, std::memory_order_release);
    }

    void Processor::setHearLive(bool on) noexcept
    {
        hearLiveHeld.store(on, std::memory_order_release);
    }

    void Processor::setGestureSwitch(GestureButton button, bool on)
    {
        juce::AudioParameterChoice* parameter = button == GestureButton::Stop ? stop : button == GestureButton::Dip ? dip : returnParam;
        if (isOn(*parameter) == on)
            return;
        parameter->beginChangeGesture();
        setSwitch(*parameter, on);
        parameter->endChangeGesture();
    }

    void Processor::pressGesture(GestureButton button)
    {
        // 6.7: Dip and Return act on the rising edge, which the latch keeps until the next block even when the switch
        // is off again by then. One gesture, so the host records the press as automation.
        juce::AudioParameterChoice* parameter = button == GestureButton::Stop ? stop : button == GestureButton::Dip ? dip : returnParam;
        parameter->beginChangeGesture();
        setSwitch(*parameter, true);
        setSwitch(*parameter, false);
        parameter->endChangeGesture();
    }

    bool Processor::gestureSwitch(GestureButton button) const
    {
        const juce::AudioParameterChoice* parameter = button == GestureButton::Stop ? stop : button == GestureButton::Dip ? dip : returnParam;
        return isOn(*parameter);
    }

    void Processor::beginBend(double amount)
    {
        if (!std::exchange(bendHeld, true))
            bend->beginChangeGesture();
        bend->setPlain(std::clamp(amount, -1.0, 1.0));
    }

    void Processor::endBend()
    {
        if (!std::exchange(bendHeld, false))
            return;
        bend->setPlain(0.0);
        bend->endChangeGesture();
    }

    void Processor::setSpeedCents(double cents)
    {
        if (speedGestureOpen)
        {
            dragSpeedCents(cents);
            return;
        }
        windowSpeed.store(SpeedParameter::normalisedFor(cents), std::memory_order_relaxed);
        speed->beginChangeGesture();
        speed->setCents(cents);
        speed->endChangeGesture();
    }

    void Processor::beginSpeedGesture()
    {
        if (std::exchange(speedGestureOpen, true))
            return;
        windowGesture.store(true, std::memory_order_release);
        speed->beginChangeGesture();
    }

    void Processor::dragSpeedCents(double cents)
    {
        windowSpeed.store(SpeedParameter::normalisedFor(cents), std::memory_order_relaxed);
        speed->setCents(cents);
    }

    void Processor::endSpeedGesture()
    {
        if (!std::exchange(speedGestureOpen, false))
            return;
        speed->endChangeGesture();
        windowGesture.store(false, std::memory_order_release);
    }

    bool Processor::applySettings(const juce::var& patch, juce::StringArray* problems)
    {
        const auto* object = patch.getDynamicObject();
        if (object == nullptr)
            return false;
        {
            const std::lock_guard<std::mutex> lock(settingsMutex);
            DeckSettings next = stored;
            next.apply(patch, problems);
            // The parameters' values change through the parameters, never here.
            next.speedCents = stored.speedCents;
            next.bypass = stored.bypass;
            next.stop = stored.stop;
            next.dip = stored.dip;
            next.bend = stored.bend;
            next.returnOn = stored.returnOn;
            stored = std::move(next);
            if (object->hasProperty("mode"))
                resumePending = false;
            if (object->hasProperty("printArmed"))
                armingSuspended = false;
            publishSettingsLocked();
            requestRingLocked();
        }
        markStateChanged();
        common::Log::write(prefix() + "settings changed: " + json::write(patch));
        return true;
    }

    void Processor::clearNotes(std::uint32_t mask) noexcept
    {
        notes.fetch_and(~mask, std::memory_order_acq_rel);
    }

    float Processor::takeOutputPeak() noexcept
    {
        return outputPeak.exchange(0.0f, std::memory_order_relaxed);
    }

    juce::String Processor::trackName() const
    {
        const std::lock_guard<std::mutex> lock(settingsMutex);
        return hostTrackName;
    }

    bool Processor::effectivePrintArmed() const
    {
        const std::lock_guard<std::mutex> lock(settingsMutex);
        return stored.printArmed && !resumePending && !armingSuspended;
    }

    DeckSettings Processor::settings() const
    {
        const std::lock_guard<std::mutex> lock(settingsMutex);
        DeckSettings s = stored;
        s.speedCents = speed->cents();
        s.bypass = isOn(*bypass);
        s.stop = isOn(*stop);
        s.dip = isOn(*dip);
        s.bend = bend->plain();
        s.returnOn = isOn(*returnParam);
        return s;
    }

    DeckStatus Processor::status() const
    {
        DeckStatus st;
        st.block = blockStatus.load();
        st.sampleRate = preparedRate.load();
        st.maxBlock = preparedBlock.load();
        const double speedNow = speed->cents();
        {
            const std::lock_guard<std::mutex> lock(settingsMutex);
            st.mode = static_cast<std::int32_t>(stored.mode);
            st.tapeEffective = tapeSelectedLocked() ? 1 : 0;
            st.resumePending = resumePending ? 1 : 0;
            st.resumeCents = speedNow;
            st.resumeArmed = stored.printArmed ? 1 : 0;
            st.exportRole = static_cast<std::int32_t>(stored.exportRole);
            st.placementSetting = static_cast<std::int32_t>(stored.placement);
            st.placement = static_cast<std::int32_t>(placementLocked());
            st.trackNameKnown = trackNameKnown ? 1 : 0;
            st.bpmManual = (stored.manualForce || st.block.hostTempoValid == 0) ? 1 : 0;
            st.effectiveBpm = st.bpmManual != 0 ? stored.manualBpm : st.block.hostBpm;
            st.ringRequests = ringRequests;
            st.lookaheadSeconds = stored.lookaheadSec;
            st.reportLookahead = stored.reportLookahead ? 1 : 0;
        }
        st.notificationSeen = common::notifications::renderNotificationSeen() ? 1 : 0;
        st.speedCents = speedNow;
        st.standingWarning = (st.tapeEffective != 0 && !isOn(*bypass) && speedNow != 0.0 && st.notificationSeen == 0) ? 1 : 0;
        st.notes = notes.load(std::memory_order_acquire);
        st.speedAutomated = speedAutomated.load(std::memory_order_relaxed) ? 1 : 0;
        st.latencySamples = getLatencySamples();
        st.ringFailed = ringWorker.failed() ? 1 : 0;
        st.tailSeconds = tailSeconds.load();
        st.ringsBuilt = ringWorker.built();
        st.allocationCounter = common::allocationCounterBuilt() ? 1 : 0;
        st.effectCutSeconds = effectCutSeconds.load(std::memory_order_relaxed);
        st.effectStarvedBar = effectStarvedBar.load(std::memory_order_relaxed);

        // The export print (6.8.3).
        st.printArmed = printArmedForAudio.load(std::memory_order_acquire) ? 1 : 0;
        const PrintService::ExportResult exported = print.exportResult();
        st.exportStatus = static_cast<std::int32_t>(exported.status);
        st.exportProvisional = exported.provisional ? 1 : 0;
        st.exportHead = static_cast<std::int32_t>(exported.head);
        st.exportRender = exported.render;
        st.exportFrames = exported.frames;
        st.exportSourceFrames = exported.sourceFrames;
        st.exportHeadFrames = exported.headFrames;
        st.exportMissingFrames = exported.missingFrames;
        st.exportDroppedFrames = exported.droppedFrames;
       #if SPOOL_TEST_FEATURES
        st.captureWaits = print.captureWaitsForTest();
       #endif
        return st;
    }

    double Processor::stripTotalCents() const
    {
        const double speedNow = speed->cents();
        const DeckBlockStatus block = blockStatus.load();
        const std::lock_guard<std::mutex> lock(settingsMutex);
        if (stored.tempoRef == DeckSettings::TempoRef::Original || !stored.originalBpm.has_value())
            return speedNow;
        const double hostBpm = (stored.manualForce || block.hostTempoValid == 0) ? stored.manualBpm : block.hostBpm;
        return units::centsFromRatio(hostBpm / *stored.originalBpm) + speedNow;
    }

    PrintService::PrintRequest Processor::makePrintRequest()
    {
        // 6.8.5: an empty project field takes the name in FL's title at a file print (M28).
        prefillProjectName();
        const double total = stripTotalCents();
        const DeckBlockStatus block = blockStatus.load();
        // The key detected in the Print panel's file (9.2, 9.7; T3.06), read before the settings lock.
        const std::optional<analysis::KeyResult> detected = analysis.keyFor(print.source().file);
        PrintService::PrintRequest request;
        const std::lock_guard<std::mutex> lock(settingsMutex);
        request.speedsCents.push_back(total);
        request.speedsCents.insert(request.speedsCents.end(), stored.printSpeeds.begin(), stored.printSpeeds.end());
        request.project = stored.projectName;
        if (juce::File::isAbsolutePath(stored.printFolder))
            request.folder = juce::File(stored.printFolder);
        request.besideSource = stored.printBeside;
        const double hostBpm = (stored.manualForce || block.hostTempoValid == 0) ? stored.manualBpm : block.hostBpm;
        if (stored.tempoRef == DeckSettings::TempoRef::Original)
            request.sourceBpm = stored.sourceBpm.value_or(hostBpm);
        else
            request.sourceBpm = stored.originalBpm.value_or(0.0);
        if (stored.key.isNotEmpty())
            request.sourceKey = keys::parseKey(stored.key.toStdString());
        request.tuningCents = stored.tuningCents;
        // A typed key always wins; without one the detected key and its tuning name the print (9.2).
        if (!request.sourceKey.has_value() && detected.has_value())
        {
            request.sourceKey = detected->best.key;
            request.tuningCents = detected->tuning.appliedCents();
        }
        return request;
    }

    //==============================================================================================
    // State (11.2)

    void Processor::getStateInformation(juce::MemoryBlock& destData)
    {
        DeckStateData state;
        {
            const std::lock_guard<std::mutex> lock(settingsMutex);
            DeckSettings s = stored;
            s.speedCents = speed->cents();
            s.bypass = isOn(*bypass);
            s.stop = isOn(*stop);
            s.dip = isOn(*dip);
            s.bend = bend->plain();
            s.returnOn = isOn(*returnParam);
            const juce::String text = s.toJson();
            state.version = stateVersion;
            state.settings = juce::MemoryBlock(text.toRawUTF8(), text.getNumBytesAsUTF8());
            state.link = linkChunk;
            state.others = otherChunks;
        }
        destData = writeDeckState(state);
    }

    void Processor::setStateInformation(const void* data, int sizeInBytes)
    {
        juce::String problem;
        const auto state = readDeckState(data, static_cast<std::size_t>(std::max(0, sizeInBytes)), problem);
        if (!state.has_value())
        {
            common::Log::write(prefix() + "state ignored: " + problem);
            return;
        }

        juce::StringArray problems;
        std::optional<DeckSettings> restored;
        if (state->settings.has_value())
            restored = DeckSettings::fromJson(juce::String::fromUTF8(static_cast<const char*>(state->settings->getData()),
                                                                    static_cast<int>(state->settings->getSize())),
                                              &problems);
        if (!restored.has_value())
        {
            problems.add("no readable SETT chunk: the defaults are used");
            restored = DeckSettings{};
        }

        bool waitsForResume = false;
        // A state restore is part of a project load: FL's title may still name the previous project (6.8.5, M28).
        loadedAt = wallSeconds();
        {
            const std::lock_guard<std::mutex> lock(settingsMutex);
            stored = *restored;
            // 11.2: a Deck saved in TAPE reopens in THRU with its resume button, unless restoreTape; one saved in THRU
            // keeps its speed as a calculator value and its print arming off.
            resumePending = stored.mode == DeckMode::Tape && !stored.restoreTape;
            armingSuspended = stored.mode == DeckMode::Thru;
            stateVersion = state->version >= 1 ? state->version : kDeckStateVersion;
            linkChunk = state->link.value_or(defaultLinkChunk());
            otherChunks = state->others;
            publishSettingsLocked();
            requestRingLocked();
            waitsForResume = resumePending;
        }

        // The parameters. JUCE's controller ignores these while a state is restored, so no edits reach the host; the
        // host reads the values back afterwards.
        windowSpeed.store(SpeedParameter::normalisedFor(restored->speedCents), std::memory_order_relaxed);
        speed->setCents(restored->speedCents);
        setSwitch(*bypass, restored->bypass);
        // Restoring the gesture switches presses nothing (6.7): the latch follows their levels muted.
        gestureLatch.mute();
        setSwitch(*stop, restored->stop);
        setSwitch(*dip, restored->dip);
        setSwitch(*returnParam, restored->returnOn);
        gestureLatch.note(GestureLatch::Trigger::Stop, restored->stop);
        gestureLatch.note(GestureLatch::Trigger::Dip, restored->dip);
        gestureLatch.note(GestureLatch::Trigger::Return, restored->returnOn);
        gestureLatch.unmute();
        bend->setPlain(restored->bend);

        common::Log::write(prefix() + "state restored: " + (restored->mode == DeckMode::Tape ? "TAPE" : "THRU")
                           + (waitsForResume ? " (reopened in THRU, resume offered)" : "") + ", speed "
                           + juce::String(units::formatCents(restored->speedCents)) + " c"
                           + (problems.isEmpty() ? juce::String() : "; " + problems.joinIntoString("; ")));
    }

    //==============================================================================================
    // The rest of juce::AudioProcessor

    juce::AudioProcessorParameter* Processor::getBypassParameter() const
    {
        return bypass;
    }

    void Processor::updateTrackProperties(const TrackProperties& properties)
    {
        // FL 26.2 sends the name and colour at construction and at every change, and repeats unchanged calls in bursts
        // of up to 28 (6.6.6, measure M28): only a change is taken in and logged.
        const bool known = properties.name.has_value();
        const juce::String name = properties.name.value_or(juce::String());
        {
            const std::lock_guard<std::mutex> lock(settingsMutex);
            if (trackPropertiesSeen && known == trackNameKnown && name == hostTrackName
                && properties.colourARGB == hostTrackColour)
                return;
            trackPropertiesSeen = true;
            trackNameKnown = known;
            hostTrackName = name;
            hostTrackColour = properties.colourARGB;
        }
        const juce::String colour = properties.colourARGB.has_value()
                                        ? "0x" + juce::String::toHexString(*properties.colourARGB).paddedLeft('0', 8).toUpperCase()
                                        : juce::String("not given");
        common::Log::write(prefix() + "track name " + (known ? "'" + name + "'" : juce::String("not given")) + ", colour "
                           + colour);
    }

    juce::VST3ClientExtensions* Processor::getVST3ClientExtensions()
    {
        // IAudioPresentationLatency in every build, and the test channel in development builds (Vst3Extensions.h).
        return vst3Extensions.get();
    }

    juce::AudioProcessorEditor* Processor::createEditor()
    {
        return new Editor(*this);
    }

    bool Processor::hasEditor() const
    {
        return true;
    }

    const juce::String Processor::getName() const
    {
        return JucePlugin_Name;
    }

    bool Processor::acceptsMidi() const
    {
        return false;
    }

    bool Processor::producesMidi() const
    {
        return false;
    }

    bool Processor::isMidiEffect() const
    {
        return false;
    }

    double Processor::getTailLengthSeconds() const
    {
        return tailSeconds.load();
    }

    int Processor::getNumPrograms()
    {
        // JUCE asks for at least one program, and its VST3 wrapper then shows a one-entry program list, which
        // Steinberg's validator wants named. There are no presets (6.13).
        return 1;
    }

    int Processor::getCurrentProgram()
    {
        return 0;
    }

    void Processor::setCurrentProgram(int)
    {
    }

    const juce::String Processor::getProgramName(int)
    {
        return "Default";
    }

    void Processor::changeProgramName(int, const juce::String&)
    {
    }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new spool::deck::Processor();
}
