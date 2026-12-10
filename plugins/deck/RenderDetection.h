#pragma once

#include "DeckStatus.h"

#include <cstdint>

namespace spool::deck
{
    // Knowing that an export is happening (DESIGN 6.8.4, rev-pu PU1). The MASTER role needs the Deck to know it is
    // rendering, and FL says so only when the wrapper option "Notify about rendering mode" is on, so three detectors
    // are used:
    //
    //   1. the offline flag (the host's process mode): at once, and it ends when a block arrives without it;
    //   2. process() on the message thread (FL may render on its main thread, measure M1): at once;
    //   3. calls arriving at least 1.5 times faster than the wall clock, sustained for 2 s of audio. Late by design:
    //      up to 2 s of TAPE output can be at the head of FL's file, and the Deck says so.
    //
    // Detectors 2 and 3 count only while the transport plays (a render plays; stopped output is the delayed input in
    // every mode anyway). Renders they find end when the transport stops, or at reset(): the host re-prepared,
    // released or reset the plugin. Between those, a pause in the calls (a slow plugin elsewhere in the render) does not
    // end them. The flag takes over a render found another way.
    //
    // Detector 3's run: from a call on, the audio of the calls that follow is added up; when it falls behind 1.5 times
    // the wall time since the run's first call, the run starts again at the latest call. Real-time playback, which
    // runs at 1.00x with bursts no longer than a host buffer, never builds a run of 2 s. A render at 1.5x or faster
    // builds one in 2 s of audio.
    //
    // Pure arithmetic, no clock of its own (the caller passes the wall time), allocation-free: for the audio thread.
    class RenderDetection
    {
    public:
        static constexpr double kFastFactor = 1.5;
        static constexpr double kFastAudioSeconds = 2.0;

        struct Call
        {
            int samples = 0;              // calls with no samples are ignored
            double sampleRate = 48000.0;
            bool offlineFlag = false;
            bool onMessageThread = false;
            bool playing = false;         // the host's transport at the call
            double wallSeconds = 0.0;     // a monotonic clock at the call's start
        };

        struct Result
        {
            bool rendering = false;
            RenderDetector detector = RenderDetector::None;
            bool started = false;                       // a render began at this call
            bool ended = false;                         // a render ended at this call (before it)
            RenderDetector endedDetector = RenderDetector::None;
            bool upgraded = false;                      // the flag took over a render found another way
        };

        // The host re-prepared, released or reset the plugin: a render under way ends. Returns its detector (None if
        // there was none); the fast-call run starts again.
        RenderDetector reset() noexcept;

        Result update(const Call& call) noexcept;

        [[nodiscard]] bool rendering() const noexcept { return detector_ != RenderDetector::None; }
        [[nodiscard]] RenderDetector detector() const noexcept { return detector_; }

        // Detector 3's run, for tests: the audio seconds counted so far.
        [[nodiscard]] double runAudioSeconds() const noexcept { return runAudio_; }

    private:
        struct Pace
        {
            bool fast = false;        // 2 s of audio have arrived at 1.5x or faster
            bool fellBehind = false;  // the run started again at this call
        };

        Pace trackPace(const Call& call) noexcept;

        RenderDetector detector_ = RenderDetector::None;
        bool wasPlaying_ = false;
        bool runActive_ = false;
        double runStart_ = 0.0;   // wall seconds of the run's first call
        double runAudio_ = 0.0;   // audio seconds of the run's calls before the current one
    };
}
