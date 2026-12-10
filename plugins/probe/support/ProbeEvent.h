#pragma once

#include <cstdint>
#include <type_traits>

namespace spool::probe
{
    // One record of what the host did to a probe instance (DESIGN 13.2). Records are written by any
    // thread, the audio thread included, into a lock-free queue (EventQueue.h) and turned into log
    // lines by the instance's writer thread (ProbeWriter.h). So a record is plain data of a fixed
    // size: no pointers, no strings, nothing to free.

    // Monotonic time in nanoseconds: std::chrono::steady_clock, which is QueryPerformanceCounter on
    // Windows. Every module and every process on the PC reads the same counter, so lines written by
    // the instrument, the effect and FL's command-line render can be merged by time. Lock-free.
    std::int64_t nowNs() noexcept;

    // The calling thread's operating-system id (GetCurrentThreadId: read from the thread's own
    // block, no system call). Lock-free.
    std::uint32_t currentThreadId() noexcept;

    enum class EventType : std::uint8_t
    {
        none = 0,
        construct,           // the processor's constructor
        destruct,            // the processor's destructor
        prepare,             // prepareToPlay: VST3 setActive(true)
        release,             // releaseResources: VST3 setActive(false)
        reset,               // reset: VST3 setProcessing(false)
        nonRealtime,         // setNonRealtime: VST3 setupProcessing, and JUCE's per-block call
        getState,            // getStateInformation
        setState,            // setStateInformation
        getTail,             // getTailLengthSeconds: VST3 getTailSamples
        param,               // a parameter value changed (host automation, the window, a restore)
        gesture,             // a parameter gesture began or ended (the window's controls)
        latency,             // the probe reported a new latency (setLatencySamples)
        block,               // one processBlock call
        midi,                // one MIDI event of a block
        click,               // a click found in the effect's input
        captureStart,        // the capture WAV starts at this input sample
        captureStop,         // the capture WAV ends at this input sample
        presentationLatency, // VST3 IAudioPresentationLatency::setAudioPresentationLatencySamples
        program,             // setCurrentProgram
        layout,              // processorLayoutsChanged (bus channel counts)
        componentHandler,    // VST3ClientExtensions::setIComponentHandler
        hostApplication      // VST3ClientExtensions::setIHostApplication
    };

    // Bits of Block::flags.
    enum BlockFlag : std::uint16_t
    {
        flagPlaying       = 1u << 0,
        flagRecording     = 1u << 1,
        flagLooping       = 1u << 2,   // the host's cycle is active (VST3 kCycleActive)
        flagOffline       = 1u << 3,   // isNonRealtime() during the block (VST3 kOffline)
        flagBypassed      = 1u << 4,   // the probe's own bypass parameter is on
        flagOutputActive  = 1u << 5,   // the block's output was not silent
        flagHasPosition   = 1u << 6,   // the host's play head returned a position
        flagBpmValid      = 1u << 7,   // kTempoValid
        flagPpqValid      = 1u << 8,   // kProjectTimeMusicValid
        flagBarValid      = 1u << 9,   // kBarPositionValid
        flagLoopValid     = 1u << 10,  // kCycleValid
        flagTimeSigValid  = 1u << 11,  // kTimeSigValid
        flagHostTimeValid = 1u << 12,  // kSystemTimeValid
        flagMidiTruncated = 1u << 13,  // more MIDI events than the block's records could hold
        flagClicksEmitted = 1u << 14   // the probe put clicks into this block's output
    };

    // Bits of Click::valid.
    enum ClickFlag : std::uint8_t
    {
        clickPpqValid = 1u << 0,
        clickBpmValid = 1u << 1,
        clickPlaying  = 1u << 2
    };

    struct ConstructPayload
    {
        std::int32_t instance;
        std::uint8_t isInstrument;
    };

    struct PreparePayload
    {
        double sampleRate;
        double tailSeconds;
        std::int32_t maxBlock;
        std::int32_t latency;
        std::uint8_t offline;
        std::uint8_t inChannels;
        std::uint8_t outChannels;
    };

    struct NonRealtimePayload
    {
        std::uint32_t seq;      // counts this instance's setNonRealtime calls from 1
        std::uint8_t value;
        std::uint8_t previous;
    };

    struct StatePayload
    {
        std::int64_t size;
        std::int32_t version;
        std::uint8_t ok;        // setState: the data was the probe's own and was applied
        std::uint8_t playing;   // the transport state of the last block before the call
    };

    struct TailPayload
    {
        double seconds;         // what the probe answered; infinity for an infinite tail
    };

    struct ParamPayload
    {
        std::int32_t index;
        float value;            // normalised
        std::uint8_t fromSetState;
    };

    struct GesturePayload
    {
        std::int32_t index;
        std::uint8_t starting;
    };

    struct LatencyPayload
    {
        double sampleRate;
        std::int32_t samples;
        std::int32_t choice;
        std::uint8_t reason;    // 0 prepare, 1 parameter moved, 2 state restored
    };

    struct BlockPayload
    {
        std::int64_t sample;        // the probe's own count of samples since the last prepare
        std::int64_t hostSamples;   // the host's project time in samples
        std::uint64_t hostTimeNs;   // the host's system time, when valid
        std::int64_t captureTotal;  // stereo frames pushed to the capture FIFO since construction
        double bpm;
        double ppq;
        double barPpq;              // PPQ of the last bar start
        double loopStart;
        double loopEnd;
        std::int32_t numSamples;
        std::uint32_t snrSeq;       // the setNonRealtime call JUCE made for this block, 0 if none
        std::int32_t latency;       // the latency the probe applied to this block's output
        std::int32_t captured;      // frames of this block pushed to the capture FIFO
        float inPeak;
        float outPeak;
        std::uint16_t flags;        // BlockFlag bits
        std::uint16_t midiCount;    // MIDI events in the block's input
        std::uint8_t timeSigNumerator;
        std::uint8_t timeSigDenominator;
        std::uint8_t inChannels;
        std::uint8_t outChannels;
    };

    struct MidiPayload
    {
        std::int64_t blockSample;   // BlockPayload::sample of the block the event arrived in
        std::int32_t offset;        // sample offset inside that block
        std::uint8_t bytes[3];
        std::uint8_t size;
    };

    struct ClickPayload
    {
        std::int64_t sample;        // the input sample of the peak, counted like BlockPayload::sample
        std::int64_t blockSample;   // the first sample of the block the peak arrived in
        double ppq;                 // that block's PPQ and tempo
        double bpm;
        float peak;                 // the peak sample and its two neighbours
        float before;
        float after;
        std::uint8_t valid;         // ClickFlag bits
    };

    // A capture WAV is always stereo float (a mono input is written to both channels).
    struct CapturePayload
    {
        std::int64_t sample;        // the first (start) or one past the last (stop) captured sample
        double sampleRate;
        std::int32_t channels;      // the input's channel count when the capture started
        std::uint32_t id;           // counts this instance's captures from 1
        std::uint8_t overflow;      // stop only: the capture FIFO was full, so the capture ended
    };

    struct PresentationLatencyPayload
    {
        std::int32_t direction;     // VST3 BusDirection: 0 input, 1 output
        std::int32_t bus;
        std::uint32_t samples;
    };

    struct ProgramPayload
    {
        std::int32_t index;
    };

    struct LayoutPayload
    {
        std::int32_t inChannels;
        std::int32_t outChannels;
    };

    union EventPayload
    {
        ConstructPayload construct;
        PreparePayload prepare;
        NonRealtimePayload nonRealtime;
        StatePayload state;
        TailPayload tail;
        ParamPayload param;
        GesturePayload gesture;
        LatencyPayload latency;
        BlockPayload block;
        MidiPayload midi;
        ClickPayload click;
        CapturePayload capture;
        PresentationLatencyPayload presentationLatency;
        ProgramPayload program;
        LayoutPayload layout;
    };

    struct Event
    {
        std::int64_t t;             // nowNs() when the call arrived
        std::uint32_t tid;          // currentThreadId() of the calling thread
        EventType type;
        std::uint8_t messageThread; // 1 if JUCE's message thread made the call
        std::uint16_t reserved;
        EventPayload u;
    };

    inline constexpr int captureChannels = 2;

    static_assert (std::is_trivially_copyable_v<Event>);
    static_assert (sizeof (Event) <= 128, "keep queue records small");

    // A zeroed record of the given type, stamped with the time and the calling thread.
    inline Event makeEvent (EventType type, bool onMessageThread) noexcept
    {
        Event e {};
        e.t = nowNs();
        e.tid = currentThreadId();
        e.type = type;
        e.messageThread = onMessageThread ? 1 : 0;
        return e;
    }
}
