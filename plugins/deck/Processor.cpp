#include "Processor.h"

#include "Editor.h"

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
        static_assert(std::atomic<double>::is_always_lock_free && std::atomic<float>::is_always_lock_free,
                      "the audio thread reads these");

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

        setLatencySamples(kLatency);
        {
            const std::lock_guard<std::mutex> lock(settingsMutex);
            publishSettingsLocked();
        }
        windowSpeed.store(speed->getValue());

       #if SPOOL_TEST_FEATURES
        testExtensions = makeTestChannelExtensions(*this);
       #endif

        // Nothing is logged or written here: scanners create plugins only to read them (11.4 rule 8).
        startTimerHz(30);
    }

    Processor::~Processor()
    {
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
            engine.prepare(fs, block);
            sampleRate = fs;
            scratchFrames = block;
            thruOut.assign(static_cast<std::size_t>(block) * 2, 0.0f);
            for (auto& line : thruLine)
                line.fill(0.0f);
            written = 0;
            blocks = 0;
            if (const RenderDetector ended = detection.reset(); ended != RenderDetector::None)
                finishRender(ended);
            masterOverride = false;
            havePreviousCall = false;
            previousPlaying = false;
            lastSpeedValue = speed->getValue();
            lastTapeEngaged = false;
            lastEngineState = static_cast<int>(EngineState::Idle);
            lastRingsAdopted = 0;
            hostResetPending.store(false); // the prepare covers it
            returnRequested.store(false);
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
        if (auto* head = getPlayHead())
        {
            if (const auto position = head->getPosition())
            {
                transport.playing = position->getIsPlaying();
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
            renderRole = role;
            lastRenderDetector = static_cast<int>(found.detector);
            const bool atOnce = found.detector != RenderDetector::FastCalls;
            const bool master = role == static_cast<int>(ExportRole::Master);
            masterOverride = master && atOnce;
            push({Event::Kind::RenderStarted, static_cast<int>(found.detector), role, engine.written(), 0.0});
            if (!atOnce && master && lastTapeEngaged && speedCents != 0.0)
            {
                notes.fetch_or(kNoteLateRenderDetection, std::memory_order_acq_rel);
                push({Event::Kind::LateNote, 0, 0, engine.written(), 0.0});
            }
        }
        else if (found.upgraded)
        {
            lastRenderDetector = static_cast<int>(found.detector);
            push({Event::Kind::RenderUpgraded, static_cast<int>(found.detector), role, engine.written(), 0.0});
        }
        const bool rendering = found.rendering;
        if (rendering && speedCents != renderSpeed)
            speedMovedInRender = true;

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

        DeckControls controls;
        controls.speedCents = speedCents;
        // TAPE: the mode, not bypassed (bypass is THRU behind the 10 ms crossfade, 6.13), and not a MASTER render.
        controls.tape = tapeOn && !bypassed && !(rendering && role == static_cast<int>(ExportRole::Master));
        controls.glideMs = glideMs.load(std::memory_order_relaxed);
        controls.returnToRest = returnRequested.exchange(false, std::memory_order_acq_rel);
        controls.discontinuity = discontinuity;
        controls.lookaheadSeconds = lookaheadSeconds.load(std::memory_order_relaxed);
        controls.reportLookahead = reportLookahead.load(std::memory_order_relaxed);
        controls.hostTicksPerBeat = kHostTicksPerBeat;
        transport.offline = rendering;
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

        if (masterOverride)
        {
            std::memcpy(left, thruLeft, static_cast<std::size_t>(frames) * sizeof(float));
            if (right != left)
                std::memcpy(right, thruRight, static_cast<std::size_t>(frames) * sizeof(float));
        }
        written += frames;
    }

    void Processor::finishRender(RenderDetector detector) noexcept
    {
        // 6.8.4: after a MASTER render in which the speed moved, a sticky note.
        const bool moved = speedMovedInRender;
        if (renderRole == static_cast<int>(ExportRole::Master) && moved)
            notes.fetch_or(kNoteSpeedNotRendered, std::memory_order_acq_rel);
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
        b.masterOverride = masterOverride ? 1 : 0;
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
        }
        common::Log::write(prefix() + text);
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

    PrintService::PrintRequest Processor::makePrintRequest() const
    {
        const double total = stripTotalCents();
        const DeckBlockStatus block = blockStatus.load();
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
        setSwitch(*stop, restored->stop);
        setSwitch(*dip, restored->dip);
        setSwitch(*returnParam, restored->returnOn);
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
        return testExtensions.get();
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
