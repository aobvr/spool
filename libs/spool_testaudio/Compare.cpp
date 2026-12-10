#include "spool_testaudio/Compare.h"

#include "spool_testaudio/Filters.h"
#include "spool_testaudio/Json.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace spool::testaudio
{
    namespace
    {
        // delaySignal's kernel half-width, the reach of a fractional shift.
        constexpr int kShiftHalfWidth = 64;

        std::vector<std::span<const double>> spansOf(const std::vector<std::vector<double>>& channels)
        {
            return {channels.begin(), channels.end()};
        }

        // The test moved by a lag: aligned[n] = test(n + lag), a band-limited shift by -lag. The
        // shifted channels are kept in `storage`; a lag of 0 needs none.
        std::vector<std::span<const double>> shiftedBy(std::span<const std::span<const double>> test, double lag,
                                                       std::vector<std::vector<double>>& storage)
        {
            storage.clear();
            if (lag == 0.0)
                return {test.begin(), test.end()};
            for (const auto& ch : test)
                storage.push_back(delaySignal(ch, -lag, kShiftHalfWidth));
            return spansOf(storage);
        }

        // The frames where both are valid for a lag, before the skips. The reference is valid where
        // the low-pass reached only real samples: [half, nr - half). The aligned test sample n reads
        // the filtered test at n - shift - Z .. n - shift + Z - 1 for a fractional lag (shift =
        // floor(-lag), Z the kernel's half width), or at n - shift for a whole one. Empty when
        // end <= begin.
        struct FrameRange
        {
            std::ptrdiff_t begin = 0;
            std::ptrdiff_t end = 0;
        };

        FrameRange validFrames(double lag, std::ptrdiff_t nr, std::ptrdiff_t nt, std::ptrdiff_t half,
                               const CompareOptions& options)
        {
            const auto shift = static_cast<std::ptrdiff_t>(std::floor(-lag));
            const bool fractional = lag != std::floor(lag);
            const std::ptrdiff_t reach = fractional ? kShiftHalfWidth : 0;
            const std::ptrdiff_t testBegin = half + reach + shift;
            const std::ptrdiff_t testEnd = fractional ? nt - half - reach + shift + 1 : nt - half + shift;
            FrameRange range;
            range.begin = std::max({half, testBegin, std::ptrdiff_t{0}}) + static_cast<std::ptrdiff_t>(options.skipStart);
            range.end = std::min(nr - half, testEnd) - static_cast<std::ptrdiff_t>(options.skipEnd);
            return range;
        }

        // The sum over channels and frames [begin, end) of (aligned - reference)^2.
        double squaredResidual(std::span<const std::span<const double>> reference,
                               std::span<const std::span<const double>> aligned, std::ptrdiff_t begin, std::ptrdiff_t end)
        {
            double sum = 0.0;
            for (std::size_t ch = 0; ch < reference.size(); ++ch)
                for (std::ptrdiff_t n = begin; n < end; ++n)
                {
                    const auto i = static_cast<std::size_t>(n);
                    const double d = aligned[ch][i] - reference[ch][i];
                    sum += d * d;
                }
            return sum;
        }

        Comparison compareChannels(std::span<const std::span<const double>> reference,
                                   std::span<const std::span<const double>> test, double sampleRate,
                                   const CompareOptions& options)
        {
            if (reference.empty())
                throw std::invalid_argument("compare: the reference has no channels");
            if (reference.size() != test.size())
                throw std::invalid_argument("compare: the reference and the test have different channel counts");
            if (!(sampleRate > 0.0))
                throw std::invalid_argument("compare: the sample rate must be positive");

            Comparison result;
            result.sampleRate = sampleRate;
            result.referenceFrames = reference.front().size();
            result.testFrames = test.front().size();

            // 1. The measurement low-pass on both signals.
            FirFilter lowpass{{1.0}};
            if (options.lowpassHz > 0.0)
                lowpass = measurementLowpass(sampleRate, {options.lowpassHz, options.lowpassTransitionHz,
                                                          options.lowpassAttenuationDb});
            const bool filtered = !lowpass.isIdentity();
            std::vector<std::vector<double>> referenceFiltered;
            std::vector<std::vector<double>> testFiltered;
            std::vector<std::span<const double>> ref(reference.begin(), reference.end());
            std::vector<std::span<const double>> tst(test.begin(), test.end());
            if (filtered)
            {
                for (const auto& ch : reference)
                    referenceFiltered.push_back(applyFilter(lowpass, ch));
                for (const auto& ch : test)
                    testFiltered.push_back(applyFilter(lowpass, ch));
                ref = spansOf(referenceFiltered);
                tst = spansOf(testFiltered);
                result.lowpassTaps = lowpass.taps.size();
            }
            const auto half = static_cast<std::ptrdiff_t>(filtered ? lowpass.halfLength() : 0);

            // 2. The alignment, on the filtered signals.
            if (options.align != AlignMode::None)
                result.alignment = alignChannels(ref, tst, {options.align, options.maxLag, options.expectedLag});
            const double lag = result.alignment.lag;

            // 3. The test moved by the lag, and 4. the frames where both are valid.
            const auto nr = static_cast<std::ptrdiff_t>(result.referenceFrames);
            const auto nt = static_cast<std::ptrdiff_t>(result.testFrames);
            std::vector<std::vector<double>> shifted;
            std::vector<std::span<const double>> aligned = shiftedBy(tst, lag, shifted);
            FrameRange frames = validFrames(lag, nr, nt, half, options);

            // 4b. A subsample lag next to a whole number: the whole-sample shift is kept instead if its
            // residual, over the frames both shifts leave valid, is no larger. A refined lag can be a
            // hair off a true whole-sample delay (material up to Nyquist); the whole shift then nulls.
            const double whole = std::round(lag);
            if (options.align == AlignMode::Subsample && whole != lag
                && std::abs(lag - whole) < options.wholeSampleTolerance)
            {
                std::vector<std::vector<double>> wholeShifted;
                std::vector<std::span<const double>> wholeAligned = shiftedBy(tst, whole, wholeShifted);
                const FrameRange wholeFrames = validFrames(whole, nr, nt, half, options);
                const std::ptrdiff_t commonBegin = std::max(frames.begin, wholeFrames.begin);
                const std::ptrdiff_t commonEnd = std::min(frames.end, wholeFrames.end);
                if (commonEnd > commonBegin
                    && squaredResidual(ref, wholeAligned, commonBegin, commonEnd)
                           <= squaredResidual(ref, aligned, commonBegin, commonEnd))
                {
                    shifted = std::move(wholeShifted);
                    aligned = whole == 0.0 ? std::vector<std::span<const double>>(tst.begin(), tst.end()) : spansOf(shifted);
                    frames = wholeFrames;
                    result.alignment.lag = whole == 0.0 ? 0.0 : whole; // not -0.0
                    result.wholeSampleShift = true;
                }
            }

            const std::ptrdiff_t begin = frames.begin;
            const std::ptrdiff_t end = frames.end;
            if (end <= begin)
                throw std::invalid_argument("compare: nothing is left to compare once the edges are excluded");
            result.range = {static_cast<std::size_t>(begin), static_cast<std::size_t>(end)};

            // 5. The residual and the levels, channel by channel.
            std::vector<Residual> residuals;
            for (std::size_t ch = 0; ch < ref.size(); ++ch)
            {
                ChannelComparison channel;
                channel.residual = residual(ref[ch], aligned[ch], result.range.begin, result.range.end);
                channel.reference = measureLevel(ref[ch], result.range.begin, result.range.end);
                channel.test = measureLevel(aligned[ch], result.range.begin, result.range.end);
                double cross = 0.0;
                double energy = 0.0;
                for (std::size_t i = result.range.begin; i < result.range.end; ++i)
                {
                    cross += ref[ch][i] * aligned[ch][i];
                    energy += ref[ch][i] * ref[ch][i];
                }
                channel.gainDb = energy > 0.0 ? amplitudeToDb(cross / energy) : 0.0;
                residuals.push_back(channel.residual);
                result.channels.push_back(channel);
            }
            result.overall = combineResiduals(residuals);
            return result;
        }

        void writeLevel(JsonWriter& json, double peak, double rms)
        {
            json.beginObject();
            json.member("peak_dbfs", amplitudeToDb(peak));
            json.member("rms_dbfs", amplitudeToDb(rms));
            json.endObject();
        }

        void writeResidual(JsonWriter& json, const Residual& r, std::size_t channel)
        {
            json.beginObject();
            json.member("exact", r.exact());
            json.member("peak_dbfs", r.peakDb());
            json.member("rms_dbfs", r.rmsDb());
            json.member("peak_dbr", r.peakDbRelative());
            json.member("rms_dbr", r.rmsDbRelative());
            json.member("peak_frame", static_cast<std::uint64_t>(r.peakIndex));
            json.member("peak_channel", static_cast<std::uint64_t>(channel));
            json.endObject();
        }
    }

    Comparison compare(const Audio& reference, const Audio& test, const CompareOptions& options)
    {
        if (reference.sampleRate != test.sampleRate)
            throw std::invalid_argument("compare: the sample rates differ");
        const auto r = spansOf(reference.channels);
        const auto t = spansOf(test.channels);
        return compareChannels(r, t, reference.sampleRate, options);
    }

    Comparison compare(const Samples& reference, const Samples& test, double sampleRate, const CompareOptions& options)
    {
        const std::span<const double> r[1] = {reference.span()};
        const std::span<const double> t[1] = {test.span()};
        return compareChannels(r, t, sampleRate, options);
    }

    void writeComparisonJson(JsonWriter& json, const Comparison& c, const CompareOptions& options)
    {
        json.member("sample_rate", c.sampleRate);

        json.key("frames");
        json.beginObject();
        json.member("reference", static_cast<std::uint64_t>(c.referenceFrames));
        json.member("test", static_cast<std::uint64_t>(c.testFrames));
        json.endObject();

        json.key("lowpass");
        if (c.lowpassTaps == 0)
        {
            json.null();
        }
        else
        {
            json.beginObject();
            json.member("passband_hz", options.lowpassHz);
            json.member("stopband_hz", std::min(options.lowpassHz + options.lowpassTransitionHz, 0.5 * c.sampleRate));
            json.member("attenuation_db", options.lowpassAttenuationDb);
            json.member("taps", static_cast<std::uint64_t>(c.lowpassTaps));
            json.endObject();
        }

        json.key("alignment");
        json.beginObject();
        json.member("mode", alignModeName(options.align));
        json.key("max_lag");
        if (options.maxLag < 0)
            json.null();
        else
            json.value(static_cast<std::int64_t>(options.maxLag));
        json.member("expected_lag", static_cast<std::int64_t>(options.expectedLag));
        json.member("lag", c.alignment.lag);
        json.member("refined_lag", c.alignment.refinedLag);
        json.member("whole_sample_shift", c.wholeSampleShift);
        json.member("integer_lag", static_cast<std::int64_t>(c.alignment.integerLag));
        json.member("parabolic_lag", c.alignment.parabolicLag);
        json.member("correlation", c.alignment.correlation);
        json.member("newton_steps", c.alignment.newtonSteps);
        json.member("windowed", c.alignment.windowed);
        json.endObject();

        json.key("compared");
        json.beginObject();
        json.member("begin", static_cast<std::uint64_t>(c.range.begin));
        json.member("end", static_cast<std::uint64_t>(c.range.end));
        json.member("frames", static_cast<std::uint64_t>(c.range.size()));
        json.endObject();

        std::size_t peakChannel = 0;
        for (std::size_t ch = 0; ch < c.channels.size(); ++ch)
            if (c.channels[ch].residual.peak > c.channels[peakChannel].residual.peak)
                peakChannel = ch;
        json.key("residual");
        writeResidual(json, c.overall, peakChannel);

        json.key("channels");
        json.beginArray();
        for (std::size_t ch = 0; ch < c.channels.size(); ++ch)
        {
            const ChannelComparison& channel = c.channels[ch];
            json.beginObject();
            json.member("channel", static_cast<std::uint64_t>(ch));
            json.key("residual");
            writeResidual(json, channel.residual, ch);
            json.key("reference");
            writeLevel(json, channel.reference.peak, channel.reference.rms);
            json.key("test");
            writeLevel(json, channel.test.peak, channel.test.rms);
            json.member("gain_db", channel.gainDb);
            json.endObject();
        }
        json.endArray();
    }
}
