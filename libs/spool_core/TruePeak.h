#pragma once

#include <array>
#include <vector>

// The true peak of a source (DESIGN 6.8.2, 6.8.5): the Print panel shows a loaded file's true peak, and the
// print tile shows it beside the print's own peak, so overs that were already in the master are visible as
// such. Resampling turns inter-sample peaks into sample peaks (4.4), so the true peak, not the sample peak, is
// what predicts a print's peak.
//
// The meter oversamples 4x, as ITU-R BS.1770-4 Annex 2 does, with its own interpolator: a Kaiser-windowed sinc
// of 16 zero crossings per side (32 taps per phase, 80 dB), each phase normalised to unity gain at DC. The
// peak is the largest magnitude over the samples and the three points between each pair. Like any 4x meter it
// can read low for content near the source's Nyquist, by up to cos(pi f / 4 fs): 0.47 dB at 20 kHz in 48 kHz.
//
// process() allocates nothing after construction. It is for a worker (file loading), not the audio thread.

namespace spool
{
    class TruePeakMeter
    {
    public:
        static constexpr int kOversampling = 4;
        static constexpr int kZeroCrossings = 16;  // per side
        static constexpr int kTaps = 2 * kZeroCrossings;

        // 1 or more channels. Throws std::invalid_argument for 0.
        explicit TruePeakMeter(int channels);

        // channels[c][0 .. frames) for each channel.
        void process(const float* const* channels, int frames);

        // The end of the source: the interpolated points of its last frames, against zeros after it.
        void finish();

        // Linear peaks over every channel so far: the largest |sample|, and the largest |value| over the
        // samples and the 4x points between them (at least the sample peak).
        [[nodiscard]] double samplePeak() const noexcept { return samplePeak_; }
        [[nodiscard]] double truePeak() const noexcept { return truePeak_ > samplePeak_ ? truePeak_ : samplePeak_; }

        void reset();

    private:
        void processChannel(int channel, const float* input, int frames);

        int channels_;
        // Each channel's last kTaps - 1 input samples (zeros before the first).
        std::vector<std::vector<float>> history_;
        std::vector<float> work_;
        // The interpolator: phase k (1 .. 3) gives the value k / 4 of the way from sample n - Z to n - Z + 1.
        std::array<std::array<float, kTaps>, kOversampling - 1> phases_{};
        double samplePeak_ = 0.0;
        double truePeak_ = 0.0;
        bool finished_ = false;
    };
}
