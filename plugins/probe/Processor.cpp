#include "Processor.h"

#include "Editor.h"
#include "ProbeVst3.h"
#include "support/WavFile.h"
#include "support/Win32Probe.h"

#include <algorithm>
#include <cmath>

namespace spool::probe
{
    namespace
    {
        // Instances of this module (the instrument and the effect are separate modules, each with
        // its own count; the log file names also carry the kind and the process id).
        std::atomic<int> instanceCounter { 0 };

        // Set while setStateInformation applies the stored values, so their parameter records are
        // marked as a restore rather than automation.
        thread_local bool restoringState = false;

        constexpr bool isInstrument = JucePlugin_IsSynth != 0;

        bool onMessageThread() noexcept
        {
            return juce::MessageManager::existsAndIsCurrentThread();
        }

        template <std::size_t N>
        juce::StringArray toStringArray (const std::array<std::string_view, N>& names)
        {
            juce::StringArray result;

            for (const auto name : names)
                result.add (juce::String (std::string (name)));

            return result;
        }

        juce::StringArray latencyNames()
        {
            juce::StringArray result;

            for (const auto& choice : latencyChoices)
                result.add (juce::String (std::string (choice.name)));

            return result;
        }

        ProbeIdentity makeIdentity (int instance)
        {
            ProbeIdentity identity;
            identity.isInstrument = isInstrument;
            identity.instance = instance;
            identity.pluginName = JucePlugin_Name;
            identity.pluginVersion = JucePlugin_VersionString;
            identity.juceVersion = juce::SystemStats::getJUCEVersion().toStdString();
            identity.hostDescription = juce::PluginHostType().getHostDescription();

            // The VST3 ParamIDs as JUCE's wrapper makes them (JUCE_FORCE_USE_LEGACY_PARAM_IDS off,
            // JUCE_USE_STUDIO_ONE_COMPATIBLE_PARAMETERS at its default of 1), so the report can tell
            // whether FL keeps an automation link by index or by ID (M12).
            for (int i = 0; i < numParams; ++i)
            {
                ParamInfo info;
                info.id = paramId (i);
                info.name = paramName (i);
                info.vstId = juce::VST3ClientExtensions::convertJuceParameterId (juce::String (info.id), true);
                info.steps = paramSteps (i);
                identity.params.push_back (std::move (info));
            }

            return identity;
        }
    }

    //==============================================================================================

    // The instrument has a stereo output only; the effect stereo in and out (mono accepted).
    juce::AudioProcessor::BusesProperties Processor::makeBuses()
    {
        if constexpr (isInstrument)
            return BusesProperties().withOutput ("Output", juce::AudioChannelSet::stereo(), true);
        else
            return BusesProperties()
                       .withInput ("Input", juce::AudioChannelSet::stereo(), true)
                       .withOutput ("Output", juce::AudioChannelSet::stereo(), true);
    }

    Processor::Processor()
        : AudioProcessor (makeBuses()),
          instance (++instanceCounter)
    {
        const auto addChoice = [this] (int index, const juce::StringArray& names)
        {
            auto* parameter = new juce::AudioParameterChoice (juce::ParameterID { juce::String (paramId (index)), 1 },
                                                              juce::String (paramName (index)), names, 0);
            addParameter (parameter);
            params.push_back (parameter);
            return parameter;
        };

        addChoice (latencyParam, latencyNames());
        addChoice (tailParam, toStringArray (tailChoices));
        addChoice (signalParam, toStringArray (signalChoices));
        addChoice (captureParam, toStringArray (offOnChoices));
        addChoice (tagParam, toStringArray (tagChoices));

        for (int index = firstSlotParam; index < firstSlotParam + numSlots; ++index)
        {
            auto* parameter = new juce::AudioParameterFloat (juce::ParameterID { juce::String (paramId (index)), 1 },
                                                             juce::String (paramName (index)),
                                                             juce::NormalisableRange<float> (0.0f, 1.0f), 0.0f);
            addParameter (parameter);
            params.push_back (parameter);
        }

        bypass = addChoice (bypassParam, toStringArray (offOnChoices));
        jassert ((int) params.size() == numParams);

        for (auto* parameter : params)
            parameter->addListener (this);

        // The writer starts its thread here but creates no file until the instance is used
        // (DESIGN 11.4 rule 8: scanners construct plugins only to read them).
        writer = std::make_shared<ProbeWriter> (makeIdentity (instance), win32::probeDirectory());
        extensions = makeVst3Extensions (writer);

        auto e = makeEvent (EventType::construct, onMessageThread());
        e.u.construct.instance = instance;
        e.u.construct.isInstrument = isInstrument ? 1 : 0;
        push (e);

        startTimerHz (20);
    }

    Processor::~Processor()
    {
        stopTimer();

        for (auto* parameter : params)
            parameter->removeListener (this);

        push (makeEvent (EventType::destruct, onMessageThread()));

        extensions.reset();
        writer.reset(); // the last drain, then the writer thread is joined
    }

    //==============================================================================================
    // Lifecycle

    void Processor::prepareToPlay (double newSampleRate, int maximumExpectedSamplesPerBlock)
    {
        auto e = makeEvent (EventType::prepare, onMessageThread());
        e.u.prepare.sampleRate = newSampleRate;
        e.u.prepare.maxBlock = maximumExpectedSamplesPerBlock;
        e.u.prepare.latency = getLatencySamples();
        e.u.prepare.tailSeconds = tailSecondsFor (choiceOf (tailParam));
        e.u.prepare.offline = isNonRealtime() ? 1 : 0;
        e.u.prepare.inChannels = (std::uint8_t) std::clamp (getTotalNumInputChannels(), 0, 255);
        e.u.prepare.outChannels = (std::uint8_t) std::clamp (getTotalNumOutputChannels(), 0, 255);
        push (e);

        if (capturing)
        {
            auto stop = makeEvent (EventType::captureStop, onMessageThread());
            stop.u.capture.sample = samplesProcessed;
            stop.u.capture.id = captureId;
            push (stop);
            capturing = false;
        }

        sampleRate = newSampleRate;

        // Room for the longest latency choice at this rate, so every choice works at once.
        const auto capacity = (int) std::ceil (maxLatencySeconds * std::max (newSampleRate, 1.0)) + 2;

        if (capacity != delayCapacity.load (std::memory_order_relaxed))
        {
            delayLine.assign ((std::size_t) capacity * 2, 0.0f);
            delayCapacity.store (capacity, std::memory_order_relaxed);
        }
        else
        {
            std::fill (delayLine.begin(), delayLine.end(), 0.0f);
        }

        preparedRate.store (newSampleRate, std::memory_order_relaxed);
        delayWrite = 0;
        samplesProcessed = 0;
        wasPlaying = false;
        lastTailChoice = -1;
        tonePhase = 0.0;
        captureRetryAt = 0;
        clickGrid.reset();
        clickDetector.reset();
        voices.prepare (newSampleRate);

        writer->ensureCaptureFifo();
        applyLatency (0);
    }

    void Processor::releaseResources()
    {
        push (makeEvent (EventType::release, onMessageThread()));

        if (capturing)
        {
            auto stop = makeEvent (EventType::captureStop, onMessageThread());
            stop.u.capture.sample = samplesProcessed;
            stop.u.capture.id = captureId;
            push (stop);
            capturing = false;
        }
    }

    // JUCE's VST3 wrapper maps setProcessing(false) to reset(), and does nothing for
    // setProcessing(true), which is therefore not visible to the probe.
    void Processor::reset()
    {
        push (makeEvent (EventType::reset, onMessageThread()));
    }

    // Called by JUCE from the host's setupProcessing, and before every block with the block's
    // process mode. The writer keeps only setupProcessing calls and mode switches (see
    // ProbeWriter::handleBlock); processBlock marks the per-block call through lastNonRealtimeCall.
    void Processor::setNonRealtime (bool isNonRealtimeNow) noexcept
    {
        const auto previous = isNonRealtime();
        AudioProcessor::setNonRealtime (isNonRealtimeNow);

        auto e = makeEvent (EventType::nonRealtime, onMessageThread());
        const auto seq = nonRealtimeCalls.fetch_add (1, std::memory_order_relaxed) + 1;
        e.u.nonRealtime.seq = seq;
        e.u.nonRealtime.value = isNonRealtimeNow ? 1 : 0;
        e.u.nonRealtime.previous = previous ? 1 : 0;
        lastNonRealtimeCall.store (((std::uint64_t) seq << 32) | e.tid, std::memory_order_release);
        push (e);
    }

    bool Processor::isBusesLayoutSupported (const BusesLayout& layouts) const
    {
        const auto& out = layouts.getMainOutputChannelSet();

        if (out != juce::AudioChannelSet::mono() && out != juce::AudioChannelSet::stereo())
            return false;

        if constexpr (isInstrument)
            return layouts.getMainInputChannelSet().isDisabled();
        else
            return layouts.getMainInputChannelSet() == out;
    }

    void Processor::processorLayoutsChanged()
    {
        auto e = makeEvent (EventType::layout, onMessageThread());
        e.u.layout.inChannels = getTotalNumInputChannels();
        e.u.layout.outChannels = getTotalNumOutputChannels();
        push (e);
    }

    //==============================================================================================
    // Processing

    int Processor::choiceOf (int index) const noexcept
    {
        return static_cast<juce::AudioParameterChoice*> (params[(std::size_t) index])->getIndex();
    }

    void Processor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
    {
        juce::ScopedNoDenormals noDenormals;

        const auto messageThread = onMessageThread();
        auto blockEvent = makeEvent (EventType::block, messageThread);
        auto& b = blockEvent.u.block;

        const auto n = buffer.getNumSamples();
        const auto numIn = std::min (getTotalNumInputChannels(), buffer.getNumChannels());
        const auto numOut = std::min (getTotalNumOutputChannels(), buffer.getNumChannels());
        const auto blockStart = samplesProcessed;

        // The setNonRealtime call JUCE made for this block: the latest call, if this thread made it.
        const auto lastCall = lastNonRealtimeCall.load (std::memory_order_acquire);
        const auto lastSeq = (std::uint32_t) (lastCall >> 32);

        if ((std::uint32_t) (lastCall & 0xffffffffu) == blockEvent.tid && lastSeq != 0 && lastSeq != lastClaimedNonRealtime)
        {
            b.snrSeq = lastSeq;
            lastClaimedNonRealtime = lastSeq;
        }

        // The host's transport, as JUCE's VST3 wrapper reads it from the ProcessContext. A missing
        // value means its validity flag was clear.
        std::uint16_t flags = 0;
        bool playing = false;
        double bpm = 0.0, ppq = 0.0, barPpq = 0.0;
        int tsNum = 0, tsDen = 0;

        if (auto* head = getPlayHead())
        {
            const auto position = head->getPosition();

            if (position.hasValue())
            {
                flags |= flagHasPosition;
                playing = position->getIsPlaying();

                if (playing)
                    flags |= flagPlaying;

                if (position->getIsRecording())
                    flags |= flagRecording;

                if (position->getIsLooping())
                    flags |= flagLooping;

                if (const auto v = position->getBpm(); v.hasValue())
                {
                    bpm = *v;
                    flags |= flagBpmValid;
                }

                if (const auto v = position->getPpqPosition(); v.hasValue())
                {
                    ppq = *v;
                    flags |= flagPpqValid;
                }

                if (const auto v = position->getPpqPositionOfLastBarStart(); v.hasValue())
                {
                    barPpq = *v;
                    flags |= flagBarValid;
                }

                if (const auto v = position->getLoopPoints(); v.hasValue())
                {
                    b.loopStart = v->ppqStart;
                    b.loopEnd = v->ppqEnd;
                    flags |= flagLoopValid;
                }

                if (const auto v = position->getTimeSignature(); v.hasValue())
                {
                    tsNum = v->numerator;
                    tsDen = v->denominator;
                    flags |= flagTimeSigValid;
                }

                if (const auto v = position->getTimeInSamples(); v.hasValue())
                    b.hostSamples = *v;

                if (const auto v = position->getHostTimeNs(); v.hasValue())
                {
                    b.hostTimeNs = *v;
                    flags |= flagHostTimeValid;
                }
            }
        }

        if (isNonRealtime())
            flags |= flagOffline;

        const auto bypassed = choiceOf (bypassParam) != 0;

        if (bypassed)
            flags |= flagBypassed;

        if (playing && ! wasPlaying)
            clickGrid.reset(); // a start emits the click of the line it starts on

        wasPlaying = playing;
        lastPlaying.store (playing, std::memory_order_relaxed);

        const auto ppqValid = (flags & flagPpqValid) != 0;
        const auto bpmValid = (flags & flagBpmValid) != 0;

        // The effect's input as it arrived: its peak, its clicks, and the capture.
        float inPeak = 0.0f;

        for (int ch = 0; ch < numIn; ++ch)
            inPeak = std::max (inPeak, buffer.getMagnitude (ch, 0, n));

        if (numIn > 0 && n > 0)
        {
            ClickDetector::Context context;
            context.blockSample = blockStart;
            context.ppq = ppq;
            context.bpm = bpm;
            context.valid = (std::uint8_t) ((ppqValid ? clickPpqValid : 0) | (bpmValid ? clickBpmValid : 0)
                                            | (playing ? clickPlaying : 0));

            clickDetector.process (buffer.getReadPointer (0), n, blockStart, context, [this] (const ClickPayload& click)
            {
                auto e = makeEvent (EventType::click, onMessageThread());
                e.u.click = click;
                push (e);
                state.clicksFound.fetch_add (1, std::memory_order_relaxed);
            });
        }

        std::int32_t captured = 0;

        if constexpr (! isInstrument)
            captureBlock (buffer, n, numIn, blockStart, captured);

        // MIDI: every event is logged; the instrument plays it, sample-accurately.
        if constexpr (isInstrument)
        {
            for (int ch = 0; ch < numOut; ++ch)
                buffer.clear (ch, 0, n);

            const auto tailChoice = choiceOf (tailParam);

            if (tailChoice != lastTailChoice)
            {
                voices.setReleaseSeconds (releaseSecondsFor (tailChoice));
                lastTailChoice = tailChoice;
            }
        }

        float* left = numOut > 0 ? buffer.getWritePointer (0) : nullptr;
        float* right = numOut > 1 ? buffer.getWritePointer (1) : nullptr;
        int rendered = 0;
        int midiCount = 0;

        for (const auto metadata : midi)
        {
            ++midiCount;

            if (midiCount <= maxMidiRecordsPerBlock)
            {
                auto e = makeEvent (EventType::midi, messageThread);
                e.u.midi.blockSample = blockStart;
                e.u.midi.offset = metadata.samplePosition;
                e.u.midi.size = (std::uint8_t) std::clamp (metadata.numBytes, 0, 255);

                for (int i = 0; i < 3 && i < metadata.numBytes; ++i)
                    e.u.midi.bytes[i] = metadata.data[i];

                push (e);
            }
            else
            {
                flags |= flagMidiTruncated;
            }

            if constexpr (isInstrument)
            {
                const auto offset = std::clamp (metadata.samplePosition, 0, n);

                if (left != nullptr && ! bypassed && offset > rendered)
                    voices.render (left + rendered, right != nullptr ? right + rendered : nullptr, offset - rendered);

                rendered = std::max (rendered, offset);
                handleMidi (metadata.data, metadata.numBytes);
            }
        }

        if constexpr (isInstrument)
        {
            if (left != nullptr && ! bypassed && n > rendered)
                voices.render (left + rendered, right != nullptr ? right + rendered : nullptr, n - rendered);
        }

        // Clicks or the tone, then the latency delay (also when bypassed: the bypass keeps the
        // reported latency).
        if (! bypassed && numOut > 0)
        {
            const auto barLength = (flags & flagTimeSigValid) != 0 && tsNum > 0 && tsDen > 0
                                       ? (double) tsNum * 4.0 / (double) tsDen : 4.0;
            const auto barOrigin = (flags & flagBarValid) != 0 ? barPpq : 0.0;
            addSignal (buffer, n, numOut, choiceOf (signalParam), playing, ppqValid, bpmValid, ppq, bpm,
                       barLength, barOrigin, flags);
        }

        b.latency = applyDelay (buffer, n, numOut);

        float outPeak = 0.0f;

        for (int ch = 0; ch < numOut; ++ch)
            outPeak = std::max (outPeak, buffer.getMagnitude (ch, 0, n));

        if (outPeak > 1.0e-6f)
            flags |= flagOutputActive;

        if constexpr (isInstrument)
            captureBlock (buffer, n, numOut, blockStart, captured);

        b.sample = blockStart;
        b.bpm = bpm;
        b.ppq = ppq;
        b.barPpq = barPpq;
        b.numSamples = n;
        b.inPeak = inPeak;
        b.outPeak = outPeak;
        b.flags = flags;
        b.midiCount = (std::uint16_t) std::min (midiCount, 65535);
        b.timeSigNumerator = (std::uint8_t) std::clamp (tsNum, 0, 255);
        b.timeSigDenominator = (std::uint8_t) std::clamp (tsDen, 0, 255);
        b.inChannels = (std::uint8_t) std::clamp (numIn, 0, 255);
        b.outChannels = (std::uint8_t) std::clamp (numOut, 0, 255);
        b.captured = captured;
        b.captureTotal = captureFramesPushed;
        push (blockEvent);

        samplesProcessed += n;

        state.blocks.fetch_add (1, std::memory_order_relaxed);
        state.lastBlockSize.store (n, std::memory_order_relaxed);
        state.lastThread.store (blockEvent.tid, std::memory_order_relaxed);
        state.bpm.store (bpm, std::memory_order_relaxed);
        state.ppq.store (ppq, std::memory_order_relaxed);
        state.positionValid.store (ppqValid, std::memory_order_relaxed);
        state.playing.store (playing, std::memory_order_relaxed);
        state.offline.store ((flags & flagOffline) != 0, std::memory_order_relaxed);
        state.capturing.store (capturing, std::memory_order_relaxed);
    }

    void Processor::handleMidi (const std::uint8_t* data, int size) noexcept
    {
        if (size < 3)
            return;

        const auto type = data[0] & 0xf0;
        const auto channel = data[0] & 0x0f;

        if (type == 0x90 && data[2] > 0)
            voices.noteOn (channel, data[1], (float) data[2] / 127.0f);
        else if (type == 0x80 || type == 0x90)
            voices.noteOff (channel, data[1]);
        else if (type == 0xe0)
            voices.pitchBend (channel, data[1] | (data[2] << 7));
        else if (type == 0xb0 && (data[1] == 120 || data[1] == 123))
            voices.allNotesOff (data[1] == 120);
    }

    void Processor::addSignal (juce::AudioBuffer<float>& buffer, int n, int numOut, int signal,
                               bool playing, bool ppqValid, bool bpmValid, double ppq, double bpm,
                               double barLength, double barOrigin, std::uint16_t& flags) noexcept
    {
        if (n <= 0)
            return;

        if (signal == signalTone)
        {
            const auto increment = toneHz / std::max (sampleRate, 1.0);

            for (int i = 0; i < n; ++i)
            {
                const auto sample = toneLevel * (float) std::sin (tonePhase * 6.283185307179586);

                for (int ch = 0; ch < numOut; ++ch)
                    buffer.getWritePointer (ch)[i] += sample;

                tonePhase += increment;
                tonePhase -= std::floor (tonePhase);
            }

            return;
        }

        if ((signal != signalClickBars && signal != signalClickBeats) || ! playing || ! ppqValid || ! bpmValid)
            return;

        const auto spacing = signal == signalClickBeats ? 1.0 : barLength;
        const auto origin = signal == signalClickBeats ? 0.0 : barOrigin;

        clickGrid.process (ppq, bpm, sampleRate, n, spacing, origin, [&] (int offset, double)
        {
            for (int ch = 0; ch < numOut; ++ch)
                buffer.getWritePointer (ch)[offset] += clickLevel;

            flags |= flagClicksEmitted;
        });
    }

    int Processor::applyDelay (juce::AudioBuffer<float>& buffer, int n, int numOut) noexcept
    {
        const auto capacity = delayCapacity.load (std::memory_order_relaxed);

        if (capacity <= 1 || delayLine.size() < (std::size_t) capacity * 2)
            return 0;

        const auto latency = std::clamp (appliedLatency.load (std::memory_order_relaxed), 0, capacity - 1);

        if (n <= 0)
            return latency;

        const auto channels = std::min (numOut, 2);

        for (int ch = 0; ch < channels; ++ch)
        {
            auto* line = delayLine.data() + (std::size_t) ch * (std::size_t) capacity;
            auto* x = buffer.getWritePointer (ch);
            auto w = delayWrite;
            auto r = w - latency;

            if (r < 0)
                r += capacity;

            for (int i = 0; i < n; ++i)
            {
                line[w] = x[i];
                x[i] = line[r];

                if (++w == capacity)
                    w = 0;

                if (++r == capacity)
                    r = 0;
            }
        }

        delayWrite = (int) (((std::int64_t) delayWrite + n) % capacity);
        return latency;
    }

    // The capture (DESIGN 13.2; M4's splice residual, M20): a stereo float WAV of the effect's
    // input (the instrument's output), streamed through the writer. A full FIFO ends the capture
    // with "over"; a new one starts a second later if Capture is still on.
    void Processor::captureBlock (const juce::AudioBuffer<float>& buffer, int n, int numChannels,
                                  std::int64_t blockStart, std::int32_t& captured) noexcept
    {
        auto* fifo = writer->captureFifo();
        const auto wanted = choiceOf (captureParam) != 0 && fifo != nullptr && numChannels > 0 && sampleRate > 0.0;

        if (! wanted)
        {
            if (capturing)
            {
                auto stop = makeEvent (EventType::captureStop, onMessageThread());
                stop.u.capture.sample = blockStart;
                stop.u.capture.id = captureId;
                push (stop);
                capturing = false;
            }

            return;
        }

        if (! capturing)
        {
            if (blockStart < captureRetryAt)
                return;

            capturing = true;
            ++captureId;

            auto start = makeEvent (EventType::captureStart, onMessageThread());
            start.u.capture.sample = blockStart;
            start.u.capture.sampleRate = sampleRate;
            start.u.capture.channels = numChannels;
            start.u.capture.id = captureId;
            push (start);
        }

        if (n <= 0)
            return;

        const float* c0 = buffer.getReadPointer (0);
        const float* c1 = buffer.getReadPointer (numChannels > 1 ? 1 : 0);

        const auto ok = fifo->pushWith ((std::size_t) n * (std::size_t) captureChannels, [c0, c1] (std::size_t i)
        {
            return ((i & 1u) == 0 ? c0 : c1)[i >> 1];
        });

        if (ok)
        {
            captured = n;
            captureFramesPushed += n;
            return;
        }

        auto stop = makeEvent (EventType::captureStop, onMessageThread());
        stop.u.capture.sample = blockStart;
        stop.u.capture.id = captureId;
        stop.u.capture.overflow = 1;
        push (stop);
        capturing = false;
        captureRetryAt = blockStart + (std::int64_t) sampleRate;
    }

    //==============================================================================================
    // Latency, parameters, state

    // On the message thread (the timer) or in prepareToPlay. JUCE tells the host when the value
    // changes (restartComponent with kLatencyChanged); the delay switches at the same moment.
    void Processor::applyLatency (std::uint8_t reason)
    {
        const auto rate = preparedRate.load (std::memory_order_relaxed);
        const auto capacity = delayCapacity.load (std::memory_order_relaxed);

        if (! (rate > 0.0) || capacity <= 1)
            return; // prepareToPlay applies it

        const auto choice = choiceOf (latencyParam);
        const auto samples = std::min (latencySamplesFor (choice, rate), capacity - 1);

        latencyDirty.store (false, std::memory_order_relaxed);
        const auto previous = appliedLatency.exchange (samples, std::memory_order_relaxed);

        // A line for every change, and for every move of the parameter by the host or the window
        // even if the value stays (the prepare line already shows the latency in force).
        if (samples != previous || reason == 1)
        {
            auto e = makeEvent (EventType::latency, onMessageThread());
            e.u.latency.sampleRate = rate;
            e.u.latency.samples = samples;
            e.u.latency.choice = choice;
            e.u.latency.reason = reason;
            push (e);
        }

        setLatencySamples (samples);
    }

    void Processor::timerCallback()
    {
        if (latencyDirty.load (std::memory_order_relaxed))
            applyLatency (latencyMoved.exchange (false, std::memory_order_relaxed) ? 1 : 2);

        logMessageThreadWindows();
    }

    // M28 (PLAN T1.13 step 7): can FL's main window title be read with GetWindowText? On the
    // message thread, which owns FL's main window in FL (M1) and is where the Deck would ask, the
    // titles of the windows this thread owns, read with GetWindowText (it sends WM_GETTEXT, which a
    // window may answer itself) and with InternalGetWindowText (the stored text, which the
    // writer's snapshots read). Logged from the first timer call after the log has opened (an
    // instance a scanner only creates writes nothing, DESIGN 11.4 rule 8), then whenever the list
    // changes, looked at every 5 s.
    void Processor::logMessageThreadWindows()
    {
        const auto now = juce::Time::getMillisecondCounter();

        if (windowTitlesChecked && now - lastWindowTitlesCheck < 5000)
            return;

        if (writer->linesWritten() == 0)
            return; // the log is not open yet

        windowTitlesChecked = true;
        lastWindowTitlesCheck = now;

        std::string list = "[";

        for (const auto& w : win32::ownTopLevelWindowTitles (24))
        {
            if (list.size() > 1)
                list += ',';

            list += "{\"h\":";
            ProbeWriter::appendInteger (list, (std::int64_t) w.handle);
            list += ",\"cls\":";
            ProbeWriter::appendJsonString (list, w.className);
            list += ",\"get\":";
            ProbeWriter::appendJsonString (list, w.answered);
            list += ",\"internal\":";
            ProbeWriter::appendJsonString (list, w.stored);
            list += ",\"same\":";
            list += w.answered == w.stored ? '1' : '0';
            list += '}';
        }

        list += ']';

        if (list == lastWindowTitles)
            return;

        lastWindowTitles = list;
        writer->pushText ("msgWindows", "\"list\":" + list, onMessageThread());
    }

    void Processor::parameterValueChanged (int parameterIndex, float newValue)
    {
        auto e = makeEvent (EventType::param, onMessageThread());
        e.u.param.index = parameterIndex;
        e.u.param.value = newValue;
        e.u.param.fromSetState = restoringState ? 1 : 0;
        push (e);

        if (parameterIndex == latencyParam)
        {
            if (! restoringState)
                latencyMoved.store (true, std::memory_order_relaxed);

            latencyDirty.store (true, std::memory_order_relaxed);
        }
    }

    void Processor::parameterGestureChanged (int parameterIndex, bool gestureIsStarting)
    {
        auto e = makeEvent (EventType::gesture, onMessageThread());
        e.u.gesture.index = parameterIndex;
        e.u.gesture.starting = gestureIsStarting ? 1 : 0;
        push (e);
    }

    void Processor::getStateInformation (juce::MemoryBlock& destData)
    {
        auto e = makeEvent (EventType::getState, onMessageThread());

        {
            juce::MemoryOutputStream stream (destData, false);
            stream.writeInt ((int) stateMagic);
            stream.writeInt (stateVersion);
            stream.writeInt (numParams);

            for (auto* parameter : params)
                stream.writeFloat (parameter->getValue());
        }

        e.u.state.size = (std::int64_t) destData.getSize();
        e.u.state.version = stateVersion;
        e.u.state.ok = 1;
        e.u.state.playing = lastPlaying.load (std::memory_order_relaxed) ? 1 : 0;
        push (e);
    }

    void Processor::setStateInformation (const void* data, int sizeInBytes)
    {
        auto e = makeEvent (EventType::setState, onMessageThread());
        e.u.state.size = sizeInBytes;
        e.u.state.playing = lastPlaying.load (std::memory_order_relaxed) ? 1 : 0;

        if (data != nullptr && sizeInBytes >= 12)
        {
            juce::MemoryInputStream stream (data, (size_t) sizeInBytes, false);
            const auto magic = (std::uint32_t) stream.readInt();
            const auto version = stream.readInt();
            const auto count = stream.readInt();
            e.u.state.version = version;

            if (magic == stateMagic && version >= 1 && count >= 0
                && (std::int64_t) sizeInBytes >= 12 + 4 * (std::int64_t) count)
            {
                restoringState = true;

                for (int i = 0; i < count && i < numParams; ++i)
                    params[(std::size_t) i]->setValueNotifyingHost (juce::jlimit (0.0f, 1.0f, stream.readFloat()));

                restoringState = false;
                e.u.state.ok = 1;
            }
        }

        push (e); // the restored latency choice reaches applyLatency through the parameter listener
    }

    void Processor::updateTrackProperties (const TrackProperties& properties)
    {
        std::string fields = "\"name\":";

        if (properties.name.has_value())
            ProbeWriter::appendJsonString (fields, properties.name->toStdString());
        else
            fields += "null";

        if (properties.colourARGB.has_value())
        {
            fields += ",\"argb\":";
            ProbeWriter::appendInteger (fields, (std::int64_t) *properties.colourARGB);
        }

        writer->pushText ("track", fields, onMessageThread());
    }

    //==============================================================================================

    double Processor::getTailLengthSeconds() const
    {
        const auto seconds = tailSecondsFor (choiceOf (tailParam));

        auto e = makeEvent (EventType::getTail, onMessageThread());
        e.u.tail.seconds = seconds;

        if (writer != nullptr)
            writer->push (e);

        return seconds;
    }

    juce::AudioProcessorParameter* Processor::getBypassParameter() const
    {
        return bypass;
    }

    juce::VST3ClientExtensions* Processor::getVST3ClientExtensions()
    {
        return extensions.get();
    }

    juce::AudioProcessorEditor* Processor::createEditor()
    {
        return new Editor (*this);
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
        return isInstrument;
    }

    bool Processor::producesMidi() const
    {
        return false;
    }

    bool Processor::isMidiEffect() const
    {
        return false;
    }

    int Processor::getNumPrograms()
    {
        // JUCE needs at least one; its VST3 wrapper then shows a one-entry list, which Steinberg's
        // validator wants named (as in the Deck).
        return 1;
    }

    int Processor::getCurrentProgram()
    {
        return 0;
    }

    void Processor::setCurrentProgram (int index)
    {
        auto e = makeEvent (EventType::program, onMessageThread());
        e.u.program.index = index;
        push (e);
    }

    const juce::String Processor::getProgramName (int)
    {
        return "Default";
    }

    void Processor::changeProgramName (int, const juce::String&)
    {
    }

    //==============================================================================================
    // The window's helpers (message thread)

    void Processor::logText (std::string_view type, std::string_view fields)
    {
        writer->pushText (type, fields, onMessageThread());
    }

    std::filesystem::path Processor::dragTestFile()
    {
        const auto& directory = writer->directory();
        std::error_code ec;
        std::filesystem::create_directories (directory, ec);

        const auto path = directory / L"probe-drag-test-140bpm.wav";

        if (std::filesystem::exists (path, ec))
            return path;

        // Two bars at 140 BPM and 48 kHz: a click on every beat (louder on the bar) over a quiet
        // 440 Hz tone, so the file is audible and its beats are findable when FL plays it back.
        constexpr std::uint32_t rate = 48000;
        constexpr double framesPerBeat = 60.0 * rate / 140.0;
        const auto frames = (std::size_t) std::ceil (8.0 * framesPerBeat);
        std::vector<float> data (frames * 2, 0.0f);

        for (std::size_t i = 0; i < frames; ++i)
        {
            const auto tone = 0.063f * (float) std::sin (6.283185307179586 * 440.0 * (double) i / rate);
            data[2 * i] = tone;
            data[2 * i + 1] = tone;
        }

        for (int beat = 0; beat < 8; ++beat)
        {
            const auto i = (std::size_t) std::llround (beat * framesPerBeat);

            if (i < frames)
            {
                const auto click = beat % 4 == 0 ? 0.5f : 0.25f;
                data[2 * i] += click;
                data[2 * i + 1] += click;
            }
        }

        writeFloatWav (path, data.data(), frames, 2, rate);
        return path;
    }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new spool::probe::Processor();
}
