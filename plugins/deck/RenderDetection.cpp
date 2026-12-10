#include "RenderDetection.h"

namespace spool::deck
{
    RenderDetector RenderDetection::reset() noexcept
    {
        const RenderDetector ended = detector_;
        detector_ = RenderDetector::None;
        wasPlaying_ = false;
        runActive_ = false;
        runAudio_ = 0.0;
        return ended;
    }

    RenderDetection::Pace RenderDetection::trackPace(const Call& call) noexcept
    {
        Pace pace;
        if (!runActive_)
        {
            runActive_ = true;
            runStart_ = call.wallSeconds;
            runAudio_ = 0.0;
        }
        else if (runAudio_ < kFastFactor * (call.wallSeconds - runStart_))
        {
            // The calls fell behind 1.5x: the run starts again here.
            pace.fellBehind = true;
            runStart_ = call.wallSeconds;
            runAudio_ = 0.0;
        }
        pace.fast = runAudio_ >= kFastAudioSeconds;
        if (call.sampleRate > 0.0)
            runAudio_ += static_cast<double>(call.samples) / call.sampleRate;
        return pace;
    }

    RenderDetection::Result RenderDetection::update(const Call& call) noexcept
    {
        Result result;
        if (call.samples <= 0)
        {
            result.rendering = rendering();
            result.detector = detector_;
            return result;
        }

        const Pace pace = trackPace(call);

        // The end of a render under way: one found by the flag lasts while the flag does; one found otherwise lasts
        // until the transport stops, however slow the render's calls become meanwhile.
        if (detector_ != RenderDetector::None)
        {
            const bool end = detector_ == RenderDetector::OfflineFlag ? !call.offlineFlag : (wasPlaying_ && !call.playing);
            if (end)
            {
                result.ended = true;
                result.endedDetector = detector_;
                detector_ = RenderDetector::None;
                runActive_ = false; // a new run starts with the next call
            }
        }

        // A render starts. Detectors 2 and 3 count only while the transport plays: a render plays, and stopped
        // output is the delayed input in every mode anyway.
        if (call.offlineFlag)
        {
            if (detector_ == RenderDetector::None)
                result.started = true;
            else if (detector_ != RenderDetector::OfflineFlag)
                result.upgraded = true;
            detector_ = RenderDetector::OfflineFlag;
        }
        else if (detector_ == RenderDetector::None && !result.ended && call.playing)
        {
            if (call.onMessageThread)
                detector_ = RenderDetector::MessageThread;
            else if (pace.fast)
                detector_ = RenderDetector::FastCalls;
            result.started = detector_ != RenderDetector::None;
        }

        wasPlaying_ = call.playing;
        result.rendering = rendering();
        result.detector = detector_;
        return result;
    }
}
