#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

#include "ProbeEvent.h"

namespace spool::probe
{
    // Where the probe's clicks go: the grid lines (bars or beats) of the probe's own PPQ that fall
    // inside a block, as sample offsets. A click goes on the first sample at or after its line.
    //
    // Each line is emitted once even when the host's PPQ jitters at block edges (tick-quantised
    // PPQ): a line at or before the last one emitted is skipped, unless the PPQ has jumped back by
    // more than a quarter of a beat (a loop wrap or a seek) or the transport has just started.
    class ClickGrid
    {
    public:
        void reset() noexcept { lastLine = -std::numeric_limits<double>::infinity(); }

        // ppq and bpm: the block's position and tempo; spacing: the grid in quarter notes (1 for
        // beats, the bar length for bars); origin: a PPQ on the grid (0, or the last bar start).
        template <typename Emit>
        void process (double ppq, double bpm, double sampleRate, int numSamples,
                      double spacing, double origin, Emit&& emit) noexcept
        {
            if (! (bpm > 0.0) || ! (sampleRate > 0.0) || ! (spacing > 0.0) || numSamples <= 0
                || ! std::isfinite (ppq) || ! std::isfinite (origin))
                return;

            if (ppq < lastLine - 0.25)
                reset();

            const auto perSample = bpm / (60.0 * sampleRate);
            const auto end = ppq + (double) numSamples * perSample;
            const auto eps = 1.0e-9;

            auto k = std::ceil ((ppq - origin - eps) / spacing);

            for (int guard = 0; guard < 4096; ++guard, k += 1.0)
            {
                const auto line = origin + k * spacing;

                if (line >= end - eps)
                    break;

                if (line <= lastLine + eps)
                    continue;

                // The first sample at or after the line; a line a hair before the block start
                // (PPQ jitter) lands on sample 0.
                auto offset = (int) std::ceil ((line - ppq) / perSample - 1.0e-6);
                offset = std::clamp (offset, 0, numSamples - 1);
                emit (offset, line);
                lastLine = line;
            }
        }

    private:
        double lastLine = -std::numeric_limits<double>::infinity();
    };

    // Finds clicks in a signal: a sample whose magnitude reaches the threshold starts a window of
    // `window` samples in which the largest magnitude is the click's peak; the peak's two
    // neighbours are kept, so the report can tell a single-sample impulse (neighbours near zero,
    // a whole-sample placement) from an interpolated one. After a click, `refractory` samples are
    // ignored, so a resampled impulse's ringing is not counted again.
    //
    // Real-time safe: no allocation, constant work per sample.
    class ClickDetector
    {
    public:
        struct Context
        {
            std::int64_t blockSample = 0;
            double ppq = 0.0;
            double bpm = 0.0;
            std::uint8_t valid = 0;   // ClickFlag bits
        };

        // -16.5 dBFS: the probe's clicks (-6 dBFS) still pass after FL's default channel and mixer
        // gains, while its tone (-30 dBFS) and a few of its notes (-18 dBFS each) stay under it.
        float threshold = 0.15f;
        int window = 16;
        int refractory = 256;

        void reset() noexcept
        {
            hasPending = false;
            previous = 0.0f;
            refractoryEnd = std::numeric_limits<std::int64_t>::min();
        }

        // x: the block's samples; firstSample: the index of x[0] in the probe's sample count.
        // emit receives a ClickPayload for each click whose window closes inside this block.
        template <typename Emit>
        void process (const float* x, int numSamples, std::int64_t firstSample, const Context& context, Emit&& emit) noexcept
        {
            for (int i = 0; i < numSamples; ++i)
            {
                const auto value = x[i];
                const auto magnitude = std::abs (value);
                const auto index = firstSample + i;

                if (hasPending)
                {
                    if (pending.needAfter)
                    {
                        pending.click.after = value;
                        pending.needAfter = false;
                    }

                    if (magnitude > std::abs (pending.click.peak))
                        startPeak (value, index, context);

                    // A window that closes on its peak waits one more sample for the neighbour.
                    if (--pending.remaining <= 0 && ! pending.needAfter)
                    {
                        emit (pending.click);
                        refractoryEnd = pending.click.sample + refractory;
                        hasPending = false;
                    }
                }
                else if (magnitude >= threshold && index >= refractoryEnd)
                {
                    hasPending = true;
                    pending.remaining = window;
                    startPeak (value, index, context);
                }

                previous = value;
            }
        }

    private:
        struct Pending
        {
            ClickPayload click {};
            bool needAfter = false;
            int remaining = 0;
        };

        // The peak's offset inside its block is click.sample - click.blockSample.
        void startPeak (float value, std::int64_t index, const Context& context) noexcept
        {
            pending.click.sample = index;
            pending.click.blockSample = context.blockSample;
            pending.click.ppq = context.ppq;
            pending.click.bpm = context.bpm;
            pending.click.valid = context.valid;
            pending.click.peak = value;
            pending.click.before = previous;
            pending.click.after = 0.0f;
            pending.needAfter = true;
        }

        Pending pending;
        bool hasPending = false;
        float previous = 0.0f;
        std::int64_t refractoryEnd = std::numeric_limits<std::int64_t>::min();
    };
}
