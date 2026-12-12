#pragma once

// What the Deck shows: one snapshot of the processor for its window (T1.10) and for the fake host's scenarios (through
// the development builds' test channel, TestChannel.h). Plain data with fixed-size fields and no JUCE or spool_core
// types, so the fake host, which links neither, can include it.

#include <cstdint>

namespace spool::deck
{
    inline constexpr std::uint32_t kDeckStatusVersion = 1;

    // spool::CorridorState's values (Processor.cpp checks that they match).
    enum class EngineState : std::int32_t
    {
        Idle = 0,  // THRU, bypassed, a MASTER render, or no ring yet ("PREPARING" while TAPE waits for one)
        Stopped,
        Locked,
        Behind,
        Holding,
        Bank,
        Starved,
        RingFull,
        // MS3 (T3.02 to T3.04; the window, T3.07).
        Priming,    // ratio above 1, nothing banked, a loop slip cannot use yet: "1.00x (PRIMING 4 bars - 3.2 s left)"
        Loop,       // loop slip running
        PreRoll,    // silence while a bank fills (the lookahead's, or the loop's pre-roll)
        Gesture,    // a stop, stopped, start, dip or catch-up runs
        Returning,  // a Return waits for the next beat or bar as heard
    };

    enum class DeckMode : std::int32_t
    {
        Thru = 0,
        Tape = 1,
    };

    enum class ExportRole : std::int32_t
    {
        Master = 0,  // in a render: the delayed input, the held speed ignored (6.8.4)
        Effect = 1,  // in a render: what TAPE plays
    };

    // The placement setting (6.14) and the placement in effect (6.6.6).
    enum class PlacementSetting : std::int32_t
    {
        Auto = 0,    // from the track name the host sends, if it sends one
        Master = 1,
        Track = 2,
    };

    enum class Placement : std::int32_t
    {
        Unknown = 0, // AUTO, and no track name has arrived: the window shows the switch
        Master = 1,
        Track = 2,
    };

    // The three render detectors of 6.8.4.
    enum class RenderDetector : std::int32_t
    {
        None = 0,
        OfflineFlag = 1,    // the host's offline flag (FL: "Notify about rendering mode")
        MessageThread = 2,  // process() called on the message thread
        FastCalls = 3,      // calls at least 1.5 times faster than the wall clock for 2 s of audio
    };

    // Sticky notes, the bits of DeckStatus::notes. The window shows them until they are dismissed.
    inline constexpr std::uint32_t kNoteSpeedNotRendered = 1u << 0;    // a MASTER render in which the speed moved
    inline constexpr std::uint32_t kNoteLateRenderDetection = 1u << 1; // only detector 3 found the render, 2 s in
    inline constexpr std::uint32_t kNoteEffectBacklogCut = 1u << 2;    // an EFFECT render ended with slowed audio unplayed
    inline constexpr std::uint32_t kNoteEffectStarved = 1u << 3;       // an EFFECT render's speed-up played at 1.00x

    // The export print's state (PrintService::ExportResult::Status), for the window and the scenarios.
    enum class ExportPrintStatus : std::int32_t
    {
        None = 0,
        Capturing,
        Done,
        Incomplete,
        Skipped,
        Failed,
    };

    // Where the export print's head came from (PrintService::HeadSource; 6.8.3 step 5).
    enum class ExportHeadSource : std::int32_t
    {
        None = 0,
        PresentationLatency,
        Ppq,
    };

    // What the audio thread saw in its last block, published through a sequence lock after every block.
    struct DeckBlockStatus
    {
        std::uint64_t blocks = 0;            // audio blocks (with samples) since prepare
        std::int64_t written = 0;            // w: input samples since prepare
        std::int32_t lastBlockSize = 0;
        std::int32_t channels = 0;

        // The engine (spool::CorridorStatus).
        std::int32_t engineState = 0;        // EngineState
        std::int32_t tapeRequested = 0;      // the engine was asked for TAPE (no ring yet: PREPARING)
        std::int64_t stateSince = 0;         // w at which engineState began
        std::int32_t ringReady = 0;
        std::int32_t playing = 0;
        std::int32_t offline = 0;            // the engine was told this block is part of a render
        std::int32_t crossfading = 0;
        std::int32_t lookaheadPending = 0;   // a lookahead change waits for the transport to stop
        std::int32_t speedClamped = 0;       // CLAMPED: the speed asks for more than 2x
        std::int64_t lastDiscontinuity = 0;  // wD
        std::int64_t restLag = 66;           // d0
        double lag = 0.0;                    // d - d0: BEHIND's and HOLDING's amount, in samples
        double bank = 0.0;                   // d - 66
        std::int64_t corridor = 0;           // C, the ring's usable length; 0 without a ring
        double requestedRate = 1.0;
        double playedRate = 1.0;
        std::int64_t sagStartedAt = -1;
        std::int64_t sagLength = 0;
        std::uint64_t starts = 0;
        std::uint64_t stops = 0;
        std::uint64_t seeks = 0;             // PPQ seeks, host resets and gaps
        std::uint64_t returns = 0;
        std::uint64_t ringFulls = 0;
        std::uint64_t sags = 0;
        std::uint64_t ringsAdopted = 0;
        std::uint64_t floorReads = 0;
        std::uint64_t wallViolations = 0;    // must stay 0

        // What the processor gave the engine.
        double speedCents = 0.0;             // the speed the block used
        std::int32_t tapeEngaged = 0;        // TAPE asked of the engine: mode TAPE, not bypassed, not a MASTER render
        std::int32_t bypassed = 0;
        std::int32_t masterOverride = 0;     // the output is the plain 66-sample delay (a MASTER render found at once)
        std::int32_t hostTempoValid = 0;
        double hostBpm = 0.0;
        std::int32_t ppqValid = 0;
        std::int32_t looping = 0;
        double ppq = 0.0;

        // Render detection (6.8.4).
        std::int32_t rendering = 0;
        std::int32_t renderDetector = 0;     // RenderDetector of the render under way, or None
        std::uint64_t renders = 0;           // renders detected since the instance was made
        std::int64_t renderStartedAt = -1;   // w of the current or last render's first block
        std::int32_t lastRenderDetector = 0; // RenderDetector of the last render
        std::int32_t reserved0 = 0;

        // Discontinuities handed to the engine as seeks (6.6.5).
        std::uint64_t gaps = 0;              // gaps in the host's calls while playing in real time
        std::uint64_t resets = 0;            // host resets (setProcessing(false)) seen

        // Development builds: operator new calls inside processBlock since the module loaded (AllocationCounter.h).
        std::uint64_t allocations = 0;

        // The lookahead the engine has applied, and the latency it implies (6.6.2, 6.13).
        double appliedLookaheadSeconds = 0.0;
        std::int32_t appliedReportLookahead = 0;
        std::int32_t desiredLatency = 66;

        // ---- MS3, for the window (T3.07): spool::CorridorStatus's loop slip, pre-roll, reach and gesture fields, as
        // plain values (the enums as their integers), and what the processor applied to the live output ----

        // Loop slip (6.6.4).
        std::int32_t loopStatus = 0;         // spool::LoopStatus
        std::int32_t loopSource = 0;         // spool::LoopSource
        std::int32_t loopCause = 0;          // spool::LoopCause: why the last loop was dropped
        std::int32_t loopFitsRing = 0;       // Lambda fits the corridor with a second to spare
        std::int32_t loopTempoSteady = 1;    // the tempo held for the whole last pass
        std::int32_t slipReady = 0;
        std::int32_t notRepeating = 0;       // the latest splice was refused: LOOP NOT REPEATING
        std::int32_t lastSpliceRefused = 0;
        double loopBeats = 0.0;              // the loop in beats; 0 when none is known
        double loopSamples = 0.0;            // Lambda
        std::int64_t primingLeft = 0;        // input samples until the first splice is possible
        std::int64_t nextSpliceIn = -1;      // output samples until the next splice; -1: none due
        std::uint64_t splices = 0;
        std::uint64_t refusals = 0;
        std::uint64_t reprimes = 0;
        std::int64_t lastSpliceAt = -1;
        double lastSpliceCorrelation = 0.0;

        // The audio under the read head (the tag table's), and the bar, for "hearing bar 37.2, FL at 38.4" (6.6.1).
        std::int32_t heardKnown = 0;
        std::int32_t heardHasPpq = 0;
        double heardPpq = 0.0;
        double beatsPerBar = 4.0;            // the host's time signature, 4/4 without one

        // PRE-ROLL (6.6.2, 6.6.4) and the lookahead as applied.
        std::int64_t preRoll = 0;            // the latest one, in samples
        std::int64_t preRollLeft = 0;        // output samples until the first note, while in PRE-ROLL
        std::int64_t lookahead = 0;          // LA in samples, as applied
        std::uint64_t preRolls = 0;
        std::int32_t preRollLoop = 0;        // the loop's pre-roll, not the lookahead's silence
        std::int32_t lookaheadCapped = 0;    // a reported lookahead cut to 0.5 s

        // The fader's reach (6.6.3, rev-pu PU16).
        double reachMaxRate = 1.0;           // the fastest rate honoured now
        std::int32_t reachUnlimited = 0;     // loop slip is ready
        std::int32_t gesture = 0;            // spool::GestureKind of the move running
        std::int64_t bankLeft = -1;          // output samples to the near wall at the requested rate; -1: n/a
        std::int64_t ringFullIn = -1;        // output samples to the far wall at the requested rate; -1: n/a

        // Gestures (6.7).
        double gestureFactor = 1.0;
        std::int64_t gestureLeft = -1;       // output samples left in the move's ramp, hold or dip
        double bendFactor = 1.0;
        double returnBeatsLeft = 0.0;        // "RETURN in 0.4 bar"
        std::int64_t returnIn = -1;
        std::int32_t returnPending = 0;
        std::int32_t hearLive = 0;           // the live output is the input (hold to hear live, 6.6.6)
        std::uint64_t gestureStops = 0;
        std::uint64_t gestureStarts = 0;
        std::uint64_t dips = 0;
        std::uint64_t lateStarts = 0;
        double lastLate = 0.0;               // samples the latest start landed late

        // The live output (6.6.6): the monitor trim applied to TAPE's real-time output, in dB.
        double monitorTrimDb = 0.0;
    };

    struct DeckStatus
    {
        std::uint32_t size = sizeof(DeckStatus);
        std::uint32_t version = kDeckStatusVersion;

        DeckBlockStatus block;

        // From the settings and the message thread.
        double sampleRate = 0.0;             // as prepared; 0 before
        std::int32_t maxBlock = 0;
        std::int32_t mode = 0;               // DeckMode as stored (a TAPE save stays TAPE while its resume waits)
        std::int32_t tapeEffective = 0;      // TAPE is selected: mode TAPE and no resume pending
        std::int32_t resumePending = 0;      // reopened from a TAPE save: "TAPE +119.44 c (print armed): resume"
        double resumeCents = 0.0;
        std::int32_t resumeArmed = 0;
        std::int32_t exportRole = 0;         // ExportRole
        std::int32_t placementSetting = 0;   // PlacementSetting
        std::int32_t placement = 0;          // Placement in effect
        std::int32_t trackNameKnown = 0;
        std::int32_t notificationSeen = 0;   // session-wide: a notified render has been seen
        std::int32_t standingWarning = 0;    // the standing export line shows (TAPE, a speed, no notified render yet)
        std::uint32_t notes = 0;             // kNote... bits
        std::int32_t speedAutomated = 0;     // the speed moved during playback without the window
        std::int32_t bpmManual = 0;          // the manual BPM is in use (the host sends no tempo, or "force manual")
        double effectiveBpm = 120.0;         // the host's tempo, or the manual BPM
        double speedCents = 0.0;             // the parameter now (the typed double when it still matches)
        std::int32_t latencySamples = 66;    // reported to the host
        std::int32_t ringFailed = 0;         // the last ring could not be built (out of memory)
        double tailSeconds = 0.0;            // reported to the host, fixed at activation (infinite in TAPE)
        std::uint64_t ringRequests = 0;
        std::uint64_t ringsBuilt = 0;        // rings offered to the engine so far
        double lookaheadSeconds = 0.0;       // the setting
        std::int32_t reportLookahead = 0;
        std::int32_t allocationCounter = 0;  // whether this build counts allocations

        // The EFFECT render notes' figures (6.8.4): kNoteEffectBacklogCut, kNoteEffectStarved.
        double effectCutSeconds = 0.0;       // "N s of slowed audio were cut at the end"
        double effectStarvedBar = 0.0;       // "speed-up played at 1.00x from bar X"

        // The last export print (6.8.3; PrintService::exportResult(), whose tile has the file, notes and messages).
        std::int32_t printArmed = 0;         // the print arming in effect
        std::int32_t exportStatus = 0;       // ExportPrintStatus
        std::int32_t exportProvisional = 0;  // a provisional print exists (after 2 s without calls)
        std::int32_t exportHead = 0;         // ExportHeadSource
        std::uint64_t exportRender = 0;      // the render it belongs to (block.renders counts them)
        std::int64_t exportFrames = 0;       // the print's frames
        std::int64_t exportSourceFrames = 0; // captured frames after the head
        std::int64_t exportHeadFrames = 0;   // frames dropped before the musical start
        std::int64_t exportMissingFrames = 0;// the length check's sum of jumps
        std::int64_t exportDroppedFrames = 0;// frames the capture FIFO could not take
        std::uint64_t captureWaits = 0;      // development builds: times a render waited for room in the FIFO
    };
}
