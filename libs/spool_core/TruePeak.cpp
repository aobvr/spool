#include "spool_core/TruePeak.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>

namespace spool
{
    namespace
    {
        constexpr double kAttenuationDb = 80.0;

        double besselI0(double x) noexcept
        {
            const double quarterSquare = 0.25 * x * x;
            double term = 1.0;
            double sum = 1.0;
            for (int k = 1; k < 1000; ++k)
            {
                term *= quarterSquare / (static_cast<double>(k) * static_cast<double>(k));
                sum += term;
                if (term <= sum * 1e-17)
                    break;
            }
            return sum;
        }

        // The Kaiser-windowed sinc prototype with Z zero crossings per side, at u samples from its centre.
        double prototype(double u, int zeroCrossings, double beta) noexcept
        {
            const double v = u / zeroCrossings;
            if (std::abs(v) >= 1.0)
                return 0.0;
            const double sinc = u == 0.0 ? 1.0 : std::sin(std::numbers::pi * u) / (std::numbers::pi * u);
            return sinc * besselI0(beta * std::sqrt(1.0 - v * v)) / besselI0(beta);
        }
    }

    TruePeakMeter::TruePeakMeter(int channels) : channels_(channels)
    {
        if (channels < 1)
            throw std::invalid_argument("TruePeakMeter needs at least one channel");

        // Phase k: the point k / 4 of the way from sample n - Z to sample n - Z + 1, from the kTaps samples
        // n - 2Z + 1 .. n; tap j holds sample n - 2Z + 1 + j, at distance (Z - 1 - j) + k / 4 from the point.
        const double beta = 0.1102 * (kAttenuationDb - 8.7);
        for (int k = 1; k < kOversampling; ++k)
        {
            const double phase = static_cast<double>(k) / kOversampling;
            double sum = 0.0;
            std::array<double, kTaps> c{};
            for (int j = 0; j < kTaps; ++j)
            {
                c[static_cast<std::size_t>(j)] = prototype(static_cast<double>(kZeroCrossings - 1 - j) + phase, kZeroCrossings, beta);
                sum += c[static_cast<std::size_t>(j)];
            }
            for (int j = 0; j < kTaps; ++j)
                phases_[static_cast<std::size_t>(k - 1)][static_cast<std::size_t>(j)] =
                    static_cast<float>(c[static_cast<std::size_t>(j)] / sum);
        }

        // Every buffer the meter uses, sized once: nothing after this allocates.
        history_.assign(static_cast<std::size_t>(channels_), std::vector<float>(kTaps - 1, 0.0f));
        work_.assign(static_cast<std::size_t>(kTaps - 1 + kPieceFrames), 0.0f);
        reset();
    }

    void TruePeakMeter::reset()
    {
        for (auto& history : history_)
            std::fill(history.begin(), history.end(), 0.0f);
        samplePeak_ = 0.0;
        truePeak_ = 0.0;
        finished_ = false;
    }

    void TruePeakMeter::process(const float* const* channels, int frames)
    {
        if (frames <= 0 || finished_)
            return;
        // A piece at a time: each piece carries the channel's history into the next, so the cut changes nothing.
        for (int c = 0; c < channels_; ++c)
            for (int at = 0; at < frames; at += kPieceFrames)
                processChannel(c, channels[c] + at, std::min(kPieceFrames, frames - at));
    }

    void TruePeakMeter::finish()
    {
        if (finished_)
            return;
        // Z zeros after the end bring the points between the last samples into the window.
        constexpr std::array<float, kZeroCrossings> zeros{};
        for (int c = 0; c < channels_; ++c)
            processChannel(c, zeros.data(), kZeroCrossings);
        finished_ = true;
    }

    void TruePeakMeter::processChannel(int channel, const float* input, int frames)
    {
        // The window: the channel's history, then the new samples (frames <= kPieceFrames, so it fits work_).
        auto& history = history_[static_cast<std::size_t>(channel)];
        const std::size_t keep = kTaps - 1;
        float* const work = work_.data();
        std::copy(history.begin(), history.end(), work);
        std::copy(input, input + frames, work + keep);

        float samplePeak = static_cast<float>(samplePeak_);
        float truePeak = static_cast<float>(truePeak_);
        for (int n = 0; n < frames; ++n)
        {
            const float* x = work + n; // the kTaps samples ending at the new one
            samplePeak = std::max(samplePeak, std::abs(input[n]));
            for (const auto& h : phases_)
            {
                float y = 0.0f;
                for (int j = 0; j < kTaps; ++j)
                    y += h[static_cast<std::size_t>(j)] * x[j];
                truePeak = std::max(truePeak, std::abs(y));
            }
        }
        samplePeak_ = samplePeak;
        truePeak_ = truePeak;

        // The window's last kTaps - 1 samples are the next piece's history.
        std::copy(work + frames, work + frames + keep, history.begin());
    }
}
