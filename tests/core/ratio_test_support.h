#pragma once

// Helpers for the ratio pipeline tests (T1.06, DESIGN 7.3 and 13.3 "Ratio pipeline"): the scenario of the DSP
// review's model behind 7.3's sideband table (scratch c_pipeline_lp15.py), a driver that runs a RatioPipeline
// over a block partition, and an independent reference of the knot model in the review's own form.

#include "spool_core/RatioPipeline.h"

#include "spool_testaudio/Blocks.h"
#include "spool_testaudio/Sidebands.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <span>
#include <vector>

namespace spool::test::ratio
{
    // The review's scenario: 2.6 s at 48 kHz; the host tempo ramps 140 -> 150 BPM from 0.5 s to 1.5 s; the
    // sidebands are measured from RAMP0 + 0.15 s to RAMP1 - 0.05 s, inside the ramp.
    namespace review
    {
        inline constexpr double kFs = 48000.0;
        inline constexpr std::size_t kTotal = 124800;      // int(2.6 * fs)
        inline constexpr std::size_t kRamp0 = 24000;       // int(0.5 * fs)
        inline constexpr std::size_t kRamp1 = 72000;       // int(1.5 * fs)
        inline constexpr std::size_t kWindowBegin = 31200; // RAMP0 + int(0.15 * fs)
        inline constexpr std::size_t kWindowEnd = 69600;   // RAMP1 - int(0.05 * fs)
        inline constexpr double kSourceBpm = 140.0;        // TEMPO lock against Bs = 140, offset 0

        inline double hostTempo(std::size_t n)
        {
            if (n <= kRamp0)
                return 140.0;
            if (n >= kRamp1)
                return 150.0;
            return 140.0 + 10.0 * static_cast<double>(n - kRamp0) / static_cast<double>(kRamp1 - kRamp0);
        }

        // The Host's knot value in TEMPO lock at offset 0: 1200 log2(Bh / Bs).
        inline double tempoCents(std::size_t n)
        {
            return 1200.0 * std::log2(hostTempo(n) / kSourceBpm);
        }

        // FIXED lock, the offset automated -1200 c over the ramp's second (an octave dive), as the value at
        // each block's start.
        inline double diveCents(std::size_t n)
        {
            const double into = (static_cast<double>(n) - static_cast<double>(kRamp0))
                                / static_cast<double>(kRamp1 - kRamp0);
            return -1200.0 * std::min(1.0, std::max(0.0, into));
        }

        // FL-like blocks: tick edges at 96 PPQ following the ramping tempo, plus 512-sample buffer edges.
        inline std::vector<std::size_t> flBlocks()
        {
            return spool::testaudio::flLikeBlocks(kTotal, kFs, hostTempo, 96, 512);
        }

        // The table's metric (7.3) over the review's window.
        inline spool::testaudio::RateSidebands sidebands(std::span<const double> rate, double partialHz)
        {
            spool::testaudio::RateSidebandOptions options;
            options.begin = kWindowBegin;
            options.end = kWindowEnd;
            return spool::testaudio::rateSidebands(rate, kFs, partialHz, options);
        }
    }

    // What a run of the pipeline produced, one entry per sample.
    struct Run
    {
        std::vector<double> rate;
        std::vector<double> target; // x
        std::vector<double> cents;  // c
        std::vector<bool> settled;
    };

    using ValueAt = std::function<double(std::size_t)>;          // the control value at a block's first sample
    using IsDiscontinuity = std::function<bool(std::size_t)>;    // whether a block starts with a discontinuity

    // Runs a prepared pipeline over the blocks: per block, a knot of valueAt(first sample) (stepTo when
    // isDiscontinuity says so), then one next() per sample.
    inline Run runBlocks(RatioPipeline& pipeline, std::span<const std::size_t> blocks, const ValueAt& valueAt,
                         const IsDiscontinuity& isDiscontinuity = {})
    {
        Run run;
        std::size_t total = 0;
        for (const std::size_t size : blocks)
            total += size;
        run.rate.reserve(total);
        run.target.reserve(total);
        run.cents.reserve(total);
        run.settled.reserve(total);
        std::size_t n0 = 0;
        for (const std::size_t size : blocks)
        {
            if (isDiscontinuity && isDiscontinuity(n0))
                pipeline.stepTo(valueAt(n0));
            else
                pipeline.addKnot(valueAt(n0));
            for (std::size_t j = 0; j < size; ++j)
            {
                run.rate.push_back(pipeline.next());
                run.target.push_back(pipeline.target());
                run.cents.push_back(pipeline.cents());
                run.settled.push_back(pipeline.settled());
            }
            n0 += size;
        }
        return run;
    }

    // A fresh pipeline at fs with D = maxBlock, the Glide and the range, run over the blocks.
    inline Run runFresh(double fs, int maxBlock, double glideMs, std::span<const std::size_t> blocks,
                        const ValueAt& valueAt, const IsDiscontinuity& isDiscontinuity = {}, double minRatio = 0.25,
                        double maxRatio = 4.0)
    {
        RatioPipeline pipeline;
        pipeline.setGlideMs(glideMs);
        pipeline.setRange(minRatio, maxRatio);
        pipeline.prepare(fs, maxBlock);
        return runBlocks(pipeline, blocks, valueAt, isDiscontinuity);
    }

    // The review's model (rate_knots and rate_offset_knots of c_pipeline_lp15.py), written independently of
    // the pipeline: every block start is a knot, the cents are numpy's interp of all knots at n - delay
    // (clamped to the first and last knot outside them), then the two-pole glide from 0 with the 1e-9 c snap.
    // Returns c per sample.
    inline std::vector<double> reviewKnotModel(std::span<const std::size_t> blocks, const ValueAt& valueAt,
                                               std::int64_t delay, double glideMs, double fs)
    {
        std::vector<double> starts;
        std::vector<double> values;
        std::size_t n0 = 0;
        for (const std::size_t size : blocks)
        {
            starts.push_back(static_cast<double>(n0));
            values.push_back(valueAt(n0));
            n0 += size;
        }
        const std::size_t total = n0;
        const double a = 1.0 - std::exp(-6.0 / (glideMs / 1000.0 * fs));
        double y1 = values.front();
        double y2 = values.front();
        std::vector<double> out(total);
        for (std::size_t n = 0; n < total; ++n)
        {
            const double t = static_cast<double>(static_cast<std::int64_t>(n) - delay);
            double x = 0.0;
            if (t <= starts.front())
                x = values.front();
            else if (t >= starts.back())
                x = values.back();
            else
            {
                // numpy: the j with starts[j] <= t < starts[j + 1], then slope * (t - starts[j]) + values[j].
                const auto upper = std::upper_bound(starts.begin(), starts.end(), t);
                const auto j = static_cast<std::size_t>(upper - starts.begin()) - 1;
                const double slope = (values[j + 1] - values[j]) / (starts[j + 1] - starts[j]);
                x = slope * (t - starts[j]) + values[j];
            }
            if (std::abs(x - y1) < 1e-9 && std::abs(x - y2) < 1e-9)
            {
                y1 = x;
                y2 = x;
            }
            else
            {
                y1 += a * (x - y1);
                y2 += a * (y1 - y2);
            }
            out[n] = y2;
        }
        return out;
    }

    // Partitions with a block edge at `edge`: `first` cuts [0, edge), `second` cuts [edge, total).
    inline std::vector<std::size_t> joined(std::vector<std::size_t> first, const std::vector<std::size_t>& second)
    {
        first.insert(first.end(), second.begin(), second.end());
        return first;
    }

    // The largest |a[n] - b[n]|, for exact comparisons (0.0: equal sample for sample). A failure is +infinity, never a
    // small number: spans of different lengths, and a NaN anywhere in either. An infinity counts too, even the same
    // one on both sides (inf - inf is NaN). std::max would skip a NaN, because every comparison with NaN is false.
    inline double maxAbsDifference(std::span<const double> a, std::span<const double> b)
    {
        constexpr double kFailure = std::numeric_limits<double>::infinity();
        if (a.size() != b.size())
            return kFailure;
        double worst = 0.0;
        for (std::size_t n = 0; n < a.size(); ++n)
        {
            const double d = std::abs(a[n] - b[n]);
            if (!(d <= worst)) // also when d is NaN
                worst = std::isnan(d) ? kFailure : d;
        }
        return worst;
    }
}
