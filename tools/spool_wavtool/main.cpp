// spool_wavtool: the command-line tool over spool_testaudio (PLAN T1.02 and 2.3).
//
//   spool_wavtool compare --ref a.wav --test b.wav --lowpass 18000 --align subsample --json out.json
//
// Run it without arguments, or with "help", for every command and option. Exit codes: 0 done (and
// within the thresholds, if any were given), 1 a threshold was not met, 2 a usage or file error.

#include "spool_testaudio/Clicks.h"
#include "spool_testaudio/Compare.h"
#include "spool_testaudio/Json.h"
#include "spool_testaudio/Levels.h"
#include "spool_testaudio/Pitch.h"
#include "spool_testaudio/Sidebands.h"
#include "spool_testaudio/Signals.h"
#include "spool_testaudio/Wav.h"

#include "spool_core/CharConv.h"
#include "spool_core/PrintWriter.h"
#include "spool_core/Units.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <format>
#include <fstream>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace ta = spool::testaudio;
namespace print = spool::print;
namespace units = spool::units;

namespace
{
    constexpr int kExitOk = 0;
    constexpr int kExitThresholdFailed = 1;
    constexpr int kExitError = 2;

    constexpr std::string_view kHelp = R"(spool_wavtool: measure and make WAV files for the Spool tests.

  spool_wavtool compare --ref <a.wav> --test <b.wav> [options]
      The residual of test - ref: low-pass both (optional), align the test to the reference
      (optional), and measure the difference where both are valid.
        --lowpass <hz>          the measurement low-pass's passband edge (0 or absent: none)
        --transition <hz>       its transition width (2000)
        --attenuation <db>      its stopband attenuation (140)
        --align <mode>          none, integer or subsample (none)
        --max-lag <frames>      search lags within +/- this many frames only
        --expect-lag <frames>   centre that search on this lag instead of 0 (needs --max-lag);
                                a steady tone delayed by more than half its period needs it
        --skip-start <frames>   leave this many more frames out at the start
        --skip-end <frames>     and at the end
        --max-rms-db <db>       fail (exit 1) if the rms residual is above this (dBFS)
        --max-peak-db <db>      fail (exit 1) if the peak residual is above this (dBFS)
        --relative              the thresholds are in dB relative to the reference instead
        --json <out.json>       write the report

  spool_wavtool info <file.wav> [--json <out.json>]
      Format, rate, channels, length, header completeness, and each channel's level.

  spool_wavtool fundamental <file.wav> [--channel <n>] [--min-hz <hz>] [--max-hz <hz>]
                [--expect-hz <hz> [--search-cents <c>]] [--begin <frame>] [--end <frame>] [--json <out>]
      The strongest partial in the range, fitted as a sine (frequency, amplitude, phase).

  spool_wavtool clicks <file.wav> [--channel <n>] [--threshold-db <db>] [--highpass <hz>]
                [--transition <hz>] [--merge-ms <ms>] [--json <out.json>]
      Clicks: sample-to-sample steps of the high-passed signal at or above the threshold (-80 dBFS;
      high-pass 18000 Hz). Every channel unless --channel is given.

  spool_wavtool sidebands <file.wav> --partial <hz> [--channel <n>] [--min-offset <hz>]
                [--max-offset <hz>] [--begin <frame>] [--end <frame>] [--json <out.json>]
      The strongest line each side of a partial, in dBc.

  spool_wavtool print --in <a.wav> --out <b.wav> <speed> [--format <f>] [--overs <rule>]
                [--trim-db <db>] [--json <out.json>]
      The Deck's print of a file (DESIGN 6.8.1, 6.8.5), made by the Deck's own code: spool_core's
      print::Resampler (the 128-tap print kernel) and print::PrintFile, as the Deck's file print
      (plugins\deck\PrintService.cpp) runs them, so the output is the Deck's print bit for bit
      (tests\flchecks, print_parity). ceil(N / r) frames at the source's rate; mono or stereo WAV in.
        <speed>                 one of: --cents <c> (the Deck's stored unit; r = 2^(c / 1200)),
                                --from-bpm <a> --to-bpm <b> (c = 1200 log2(b / a), as a typed RESULT),
                                or --ratio <r> (r as given; the Deck goes through cents)
        --format <f>            float32 or int24 (float32)
        --overs <rule>          int24 only: trim or float, the Deck's 24-bit rule for a print that
                                would clip (trim): a dry pass finds the exact peak, then the print is
                                trimmed by the overshoot or written as 32-bit float
        --trim-db <db>          this trim instead of the rule, in tenths of a dB as a print's name states
                                it ("[24b -2.3dB]" is 2.3); with float32 it scales the floats the same
                                way, for a reference to compare with a trimmed 24-bit print
      Refused (exit 2), as by the Deck: a speed of exactly 0 c, rates outside 0.25 .. 4. And an output
      that exists: prints are never overwritten.

  spool_wavtool diff --a <x.wav> --b <y.wav> [--skip-start <frames>] [--skip-end <frames>]
                [--json <out.json>]
      Exact equality of the samples, frame by frame from frame 0 over the frames both files have
      (less the skips): how many frames differ, the first and last that do, the largest difference,
      and the length difference (b - a). Formats may differ; rates and channel counts may not.
      Exit 0 when every compared frame is equal, 1 when one differs.

  spool_wavtool generate --out <file.wav> [options]
      Test material: the sum of the parts asked for.
        --format <f>            float32, float64, int24 or int16 (float32)
        --rate <hz>             (48000)
        --seconds <s> | --frames <n>   (1 second)
        --channels <n>          (1)
        --sine <hz>[:<amp>]     a sine (amplitude 0.5), on every channel; repeatable
        --random-partials <n>   n partials, log-spread over --min-hz .. --max-hz (30 .. 18000), together
                                at --rms (0.2; peaks reach about four times the rms); each channel
                                has its own (seed + channel)
        --noise <amp>           uniform white noise (not delayed)
        --seed <n>              (1)
        --delay <samples>       delay the sines and partials, by a fraction of a sample if wanted
        --fade <samples>        silence, then a raised-cosine fade of this length, at each end; the
                                fades move with --delay
        --click <frame>:<dbfs>[:<channel>]  add a one-sample click, on every channel or on the
                                one given (from 0); repeatable

JSON reports write dB values of an exact null as null (JSON has no -inf) and say "exact": true.
)";

    struct UsageError : std::runtime_error
    {
        using std::runtime_error::runtime_error;
    };

    std::filesystem::path pathFromUtf8(const std::string& text)
    {
        return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(text.data()), text.size()));
    }

    std::string utf8(const std::filesystem::path& path)
    {
        const std::u8string text = path.u8string();
        return std::string(reinterpret_cast<const char*>(text.data()), text.size());
    }

    double parseNumber(std::string_view text, std::string_view what)
    {
        double value = 0.0;
        const auto [end, error] = spool::fromChars(text.data(), text.data() + text.size(), value);
        if (error != std::errc() || end != text.data() + text.size() || !std::isfinite(value))
            throw UsageError(std::format("{}: '{}' is not a number", what, text));
        return value;
    }

    std::int64_t parseInteger(std::string_view text, std::string_view what)
    {
        std::int64_t value = 0;
        const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
        if (error != std::errc() || end != text.data() + text.size())
            throw UsageError(std::format("{}: '{}' is not a whole number", what, text));
        return value;
    }

    // "--name value" options (some repeatable), "--flag" switches and positional arguments.
    class Args
    {
    public:
        Args(const std::vector<std::string>& args, std::set<std::string> flags)
        {
            for (std::size_t i = 0; i < args.size(); ++i)
            {
                const std::string& a = args[i];
                if (a.starts_with("--"))
                {
                    const std::string name = a.substr(2);
                    if (flags.contains(name))
                    {
                        flags_.insert(name);
                        continue;
                    }
                    if (i + 1 >= args.size())
                        throw UsageError(std::format("--{} needs a value", name));
                    values_[name].push_back(args[++i]);
                }
                else
                {
                    positional_.push_back(a);
                }
            }
        }

        std::optional<std::string> get(const std::string& name)
        {
            used_.insert(name);
            const auto it = values_.find(name);
            if (it == values_.end())
                return std::nullopt;
            if (it->second.size() > 1)
                throw UsageError(std::format("--{} is given more than once", name));
            return it->second.front();
        }

        std::vector<std::string> all(const std::string& name)
        {
            used_.insert(name);
            const auto it = values_.find(name);
            return it == values_.end() ? std::vector<std::string>{} : it->second;
        }

        std::string require(const std::string& name)
        {
            auto v = get(name);
            if (!v)
                throw UsageError(std::format("--{} is required", name));
            return *v;
        }

        std::optional<double> number(const std::string& name)
        {
            const auto v = get(name);
            return v ? std::optional<double>(parseNumber(*v, "--" + name)) : std::nullopt;
        }

        double number(const std::string& name, double fallback)
        {
            return number(name).value_or(fallback);
        }

        std::optional<std::int64_t> integer(const std::string& name)
        {
            const auto v = get(name);
            return v ? std::optional<std::int64_t>(parseInteger(*v, "--" + name)) : std::nullopt;
        }

        std::size_t count(const std::string& name, std::size_t fallback)
        {
            const auto v = integer(name);
            if (!v)
                return fallback;
            if (*v < 0)
                throw UsageError(std::format("--{} cannot be negative", name));
            return static_cast<std::size_t>(*v);
        }

        bool flag(const std::string& name) const { return flags_.contains(name); }

        // The single positional argument (the file of info, fundamental, clicks, sidebands).
        std::string onePositional(std::string_view what)
        {
            if (positional_.size() != 1)
                throw UsageError(std::format("give one {}", what));
            positionalUsed_ = true;
            return positional_.front();
        }

        // Every option was understood.
        void finish() const
        {
            for (const auto& [name, values] : values_)
                if (!used_.contains(name))
                    throw UsageError(std::format("unknown option --{}", name));
            if (!positionalUsed_ && !positional_.empty())
                throw UsageError(std::format("unexpected argument '{}'", positional_.front()));
        }

    private:
        std::map<std::string, std::vector<std::string>> values_;
        std::set<std::string> flags_;
        std::vector<std::string> positional_;
        std::set<std::string> used_;
        bool positionalUsed_ = false;
    };

    void writeText(const std::filesystem::path& path, const std::string& text)
    {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        if (!out)
            throw std::runtime_error(std::format("cannot create {}", utf8(path)));
        out << text;
        out.close();
        if (!out)
            throw std::runtime_error(std::format("cannot write {}", utf8(path)));
    }

    std::string db(double value)
    {
        if (std::isinf(value))
            return value < 0.0 ? "-inf" : "+inf";
        return std::format("{:.2f}", value);
    }

    void writeFileInfo(ta::JsonWriter& json, const std::filesystem::path& path, const ta::WavFile& file)
    {
        json.beginObject();
        json.member("path", utf8(path));
        json.member("format", ta::formatName(file.format));
        json.member("sample_rate", file.audio.sampleRate);
        json.member("channels", static_cast<std::uint64_t>(file.audio.channelCount()));
        json.member("frames", static_cast<std::uint64_t>(file.audio.frames()));
        json.member("seconds", static_cast<double>(file.audio.frames()) / file.audio.sampleRate);
        json.member("header_complete", file.headerComplete);
        json.key("header_problem");
        if (file.headerComplete)
            json.null();
        else
            json.value(file.headerProblem);
        json.endObject();
    }

    void printFile(std::string_view role, const std::filesystem::path& path, const ta::WavFile& file)
    {
        std::printf("%-10s %s: %s, %.0f Hz, %zu ch, %zu frames%s\n", std::string(role).c_str(), utf8(path).c_str(),
                    std::string(ta::formatName(file.format)).c_str(), file.audio.sampleRate,
                    file.audio.channelCount(), file.audio.frames(),
                    file.headerComplete ? "" : (", INCOMPLETE HEADER: " + file.headerProblem).c_str());
    }

    std::size_t channelIndex(Args& args, const ta::WavFile& file)
    {
        const std::size_t channel = args.count("channel", 0);
        if (channel >= file.audio.channelCount())
            throw UsageError(std::format("--channel {}: the file has {} channels", channel, file.audio.channelCount()));
        return channel;
    }

    std::optional<std::filesystem::path> jsonPath(Args& args)
    {
        const auto p = args.get("json");
        return p ? std::optional<std::filesystem::path>(pathFromUtf8(*p)) : std::nullopt;
    }

    int runCompare(Args& args)
    {
        const auto refPath = pathFromUtf8(args.require("ref"));
        const auto testPath = pathFromUtf8(args.require("test"));
        ta::CompareOptions options;
        options.lowpassHz = args.number("lowpass", 0.0);
        options.lowpassTransitionHz = args.number("transition", options.lowpassTransitionHz);
        options.lowpassAttenuationDb = args.number("attenuation", options.lowpassAttenuationDb);
        if (const auto mode = args.get("align"))
        {
            const auto parsed = ta::parseAlignMode(*mode);
            if (!parsed)
                throw UsageError(std::format("--align {}: use none, integer or subsample", *mode));
            options.align = *parsed;
        }
        if (const auto maxLag = args.integer("max-lag"))
        {
            if (*maxLag < 0)
                throw UsageError("--max-lag cannot be negative");
            options.maxLag = static_cast<std::ptrdiff_t>(*maxLag);
        }
        if (const auto expectedLag = args.integer("expect-lag"))
        {
            if (options.maxLag < 0)
                throw UsageError("--expect-lag needs --max-lag, the half width of the search around it");
            options.expectedLag = static_cast<std::ptrdiff_t>(*expectedLag);
        }
        options.skipStart = args.count("skip-start", 0);
        options.skipEnd = args.count("skip-end", 0);
        const auto maxRms = args.number("max-rms-db");
        const auto maxPeak = args.number("max-peak-db");
        const bool relative = args.flag("relative");
        const auto out = jsonPath(args);
        args.finish();

        const ta::WavFile reference = ta::readWav(refPath);
        const ta::WavFile test = ta::readWav(testPath);
        if (reference.audio.sampleRate != test.audio.sampleRate)
            throw std::runtime_error(std::format("the sample rates differ: {} and {} Hz", reference.audio.sampleRate,
                                                 test.audio.sampleRate));
        if (reference.audio.channelCount() != test.audio.channelCount())
            throw std::runtime_error(std::format("the channel counts differ: {} and {}",
                                                 reference.audio.channelCount(), test.audio.channelCount()));

        const ta::Comparison c = ta::compare(reference.audio, test.audio, options);
        const double rms = relative ? c.overall.rmsDbRelative() : c.overall.rmsDb();
        const double peak = relative ? c.overall.peakDbRelative() : c.overall.peakDb();
        const bool pass = (!maxRms || rms <= *maxRms) && (!maxPeak || peak <= *maxPeak);

        printFile("reference", refPath, reference);
        printFile("test", testPath, test);
        if (c.lowpassTaps > 0)
            std::printf("low-pass   %.0f Hz passband, %zu taps\n", options.lowpassHz, c.lowpassTaps);
        if (options.align != ta::AlignMode::None)
            std::printf("alignment  %s: the test is %.9f samples late (whole %td, parabola %.6f, correlation %.9f)\n",
                        std::string(ta::alignModeName(options.align)).c_str(), c.alignment.lag,
                        c.alignment.integerLag, c.alignment.parabolicLag, c.alignment.correlation);
        if (c.wholeSampleShift)
            std::printf("           the whole-sample shift nulls at least as well as the refined %.9f\n",
                        c.alignment.refinedLag);
        std::printf("compared   frames %zu .. %zu (%zu)\n", c.range.begin, c.range.end, c.range.size());
        if (c.overall.exact())
            std::printf("residual   exact: every compared sample is equal (-inf dB)\n");
        else
            std::printf("residual   peak %s dBFS (%s dBr), rms %s dBFS (%s dBr)\n", db(c.overall.peakDb()).c_str(),
                        db(c.overall.peakDbRelative()).c_str(), db(c.overall.rmsDb()).c_str(),
                        db(c.overall.rmsDbRelative()).c_str());
        for (std::size_t ch = 0; ch < c.channels.size(); ++ch)
            std::printf("  ch %zu     peak %s dBFS, rms %s dBFS, gain %+.6f dB\n", ch,
                        db(c.channels[ch].residual.peakDb()).c_str(), db(c.channels[ch].residual.rmsDb()).c_str(),
                        c.channels[ch].gainDb);
        if (maxRms || maxPeak)
            std::printf("result     %s\n", pass ? "PASS" : "FAIL");

        if (out)
        {
            ta::JsonWriter json;
            json.beginObject();
            json.member("tool", "spool_wavtool");
            json.member("command", "compare");
            json.member("report_version", 1);
            json.key("reference");
            writeFileInfo(json, refPath, reference);
            json.key("test");
            writeFileInfo(json, testPath, test);
            ta::writeComparisonJson(json, c, options);
            json.key("thresholds");
            json.beginObject();
            json.member("relative", relative);
            json.key("max_rms_db");
            maxRms ? json.value(*maxRms) : json.null();
            json.key("max_peak_db");
            maxPeak ? json.value(*maxPeak) : json.null();
            json.endObject();
            json.member("pass", pass);
            json.endObject();
            writeText(*out, json.str());
        }
        return pass ? kExitOk : kExitThresholdFailed;
    }

    int runInfo(Args& args)
    {
        const auto path = pathFromUtf8(args.onePositional("WAV file"));
        const auto out = jsonPath(args);
        args.finish();
        const ta::WavFile file = ta::readWav(path);
        printFile("file", path, file);
        std::vector<ta::Level> levels;
        for (std::size_t ch = 0; ch < file.audio.channelCount(); ++ch)
        {
            levels.push_back(ta::measureLevel(file.audio.channels[ch]));
            std::printf("  ch %zu     peak %s dBFS at frame %zu, rms %s dBFS\n", ch, db(levels.back().peakDb()).c_str(),
                        levels.back().peakIndex, db(levels.back().rmsDb()).c_str());
        }
        if (out)
        {
            ta::JsonWriter json;
            json.beginObject();
            json.member("tool", "spool_wavtool");
            json.member("command", "info");
            json.key("file");
            writeFileInfo(json, path, file);
            json.key("channels");
            json.beginArray();
            for (const auto& level : levels)
            {
                json.beginObject();
                json.member("peak_dbfs", level.peakDb());
                json.member("peak_frame", static_cast<std::uint64_t>(level.peakIndex));
                json.member("rms_dbfs", level.rmsDb());
                json.endObject();
            }
            json.endArray();
            json.endObject();
            writeText(*out, json.str());
        }
        return kExitOk;
    }

    int runFundamental(Args& args)
    {
        const auto path = pathFromUtf8(args.onePositional("WAV file"));
        ta::FundamentalOptions options;
        options.minHz = args.number("min-hz", options.minHz);
        options.maxHz = args.number("max-hz", options.maxHz);
        options.expectedHz = args.number("expect-hz", 0.0);
        options.searchCents = args.number("search-cents", options.searchCents);
        options.begin = args.count("begin", 0);
        options.end = args.count("end", ta::kToEnd);
        const auto out = jsonPath(args);
        const ta::WavFile file = ta::readWav(path);
        const std::size_t channel = channelIndex(args, file);
        args.finish();

        const ta::Fundamental f = ta::estimateFundamental(file.audio.channels[channel], file.audio.sampleRate, options);
        std::printf("fundamental %.9f Hz, amplitude %s dBFS, phase %.6f rad, fit residual %s dB%s\n", f.fit.hz,
                    db(ta::amplitudeToDb(f.fit.amplitude)).c_str(), f.fit.phaseRadians, db(f.fit.residualDb).c_str(),
                    f.fit.converged ? "" : " (NOT CONVERGED)");
        if (options.expectedHz > 0.0)
            std::printf("            %+.6f cents from %.6f Hz\n", f.centsFromExpected, options.expectedHz);
        if (out)
        {
            ta::JsonWriter json;
            json.beginObject();
            json.member("tool", "spool_wavtool");
            json.member("command", "fundamental");
            json.key("file");
            writeFileInfo(json, path, file);
            json.member("channel", static_cast<std::uint64_t>(channel));
            json.member("begin", static_cast<std::uint64_t>(f.fit.range.begin));
            json.member("end", static_cast<std::uint64_t>(f.fit.range.end));
            json.member("hz", f.fit.hz);
            json.member("amplitude", f.fit.amplitude);
            json.member("phase_radians", f.fit.phaseRadians);
            json.member("dc", f.fit.dc);
            json.member("residual_db", f.fit.residualDb);
            json.member("converged", f.fit.converged);
            json.member("peak_hz", f.peakHz);
            json.key("expected_hz");
            options.expectedHz > 0.0 ? json.value(options.expectedHz) : json.null();
            json.key("cents_from_expected");
            options.expectedHz > 0.0 ? json.value(f.centsFromExpected) : json.null();
            json.endObject();
            writeText(*out, json.str());
        }
        return kExitOk;
    }

    int runClicks(Args& args)
    {
        const auto path = pathFromUtf8(args.onePositional("WAV file"));
        ta::ClickOptions options;
        options.thresholdDb = args.number("threshold-db", options.thresholdDb);
        options.highpassHz = args.number("highpass", options.highpassHz);
        options.transitionHz = args.number("transition", options.transitionHz);
        options.mergeMs = args.number("merge-ms", options.mergeMs);
        const auto out = jsonPath(args);
        const ta::WavFile file = ta::readWav(path);
        std::vector<std::size_t> channels;
        if (args.integer("channel"))
            channels.push_back(channelIndex(args, file));
        else
            for (std::size_t ch = 0; ch < file.audio.channelCount(); ++ch)
                channels.push_back(ch);
        args.finish();

        ta::JsonWriter json;
        json.beginObject();
        json.member("tool", "spool_wavtool");
        json.member("command", "clicks");
        json.key("file");
        writeFileInfo(json, path, file);
        json.member("threshold_db", options.thresholdDb);
        json.member("highpass_hz", options.highpassHz);
        json.key("clicks");
        json.beginArray();
        std::size_t total = 0;
        for (std::size_t ch : channels)
        {
            const auto clicks = ta::detectClicks(file.audio.channels[ch], file.audio.sampleRate, options);
            total += clicks.size();
            for (const ta::Click& click : clicks)
            {
                std::printf("click      ch %zu, frame %zu (%.6f s), step %s dBFS\n", ch, click.index,
                            static_cast<double>(click.index) / file.audio.sampleRate, db(click.stepDb()).c_str());
                json.beginObject();
                json.member("channel", static_cast<std::uint64_t>(ch));
                json.member("frame", static_cast<std::uint64_t>(click.index));
                json.member("seconds", static_cast<double>(click.index) / file.audio.sampleRate);
                json.member("step_dbfs", click.stepDb());
                json.member("first_frame", static_cast<std::uint64_t>(click.first));
                json.member("last_frame", static_cast<std::uint64_t>(click.last));
                json.endObject();
            }
        }
        json.endArray();
        json.member("count", static_cast<std::uint64_t>(total));
        json.endObject();
        std::printf("clicks     %zu at or above %s dBFS\n", total, db(options.thresholdDb).c_str());
        if (out)
            writeText(*out, json.str());
        return kExitOk;
    }

    int runSidebands(Args& args)
    {
        const auto path = pathFromUtf8(args.onePositional("WAV file"));
        const double partialHz = parseNumber(args.require("partial"), "--partial");
        ta::SidebandOptions options;
        options.minOffsetHz = args.number("min-offset", options.minOffsetHz);
        options.maxOffsetHz = args.number("max-offset", options.maxOffsetHz);
        options.begin = args.count("begin", 0);
        options.end = args.count("end", ta::kToEnd);
        const auto out = jsonPath(args);
        const ta::WavFile file = ta::readWav(path);
        const std::size_t channel = channelIndex(args, file);
        args.finish();

        const ta::SidebandMeasurement m =
            ta::measureSidebands(file.audio.channels[channel], file.audio.sampleRate, partialHz, options);
        std::printf("partial    %.3f Hz, %s dBFS\n", m.partial.hz, db(m.partial.dbc).c_str());
        std::printf("lower      %.3f Hz, %s dBc\n", m.lower.hz, db(m.lower.dbc).c_str());
        std::printf("upper      %.3f Hz, %s dBc\n", m.upper.hz, db(m.upper.dbc).c_str());
        std::printf("total      %s dBc (bin %.4f Hz)\n", db(m.totalDbc).c_str(), m.binHz);
        if (out)
        {
            ta::JsonWriter json;
            json.beginObject();
            json.member("tool", "spool_wavtool");
            json.member("command", "sidebands");
            json.key("file");
            writeFileInfo(json, path, file);
            json.member("channel", static_cast<std::uint64_t>(channel));
            json.member("partial_hz", m.partial.hz);
            json.member("partial_dbfs", m.partial.dbc);
            json.member("lower_hz", m.lower.hz);
            json.member("lower_dbc", m.lower.dbc);
            json.member("upper_hz", m.upper.hz);
            json.member("upper_dbc", m.upper.dbc);
            json.member("strongest_dbc", m.strongestDbc);
            json.member("total_dbc", m.totalDbc);
            json.member("bin_hz", m.binHz);
            json.endObject();
            writeText(*out, json.str());
        }
        return kExitOk;
    }

    int runGenerate(Args& args)
    {
        const auto outPath = pathFromUtf8(args.require("out"));
        const std::string formatText = args.get("format").value_or("float32");
        const auto format = ta::parseFormatName(formatText);
        if (!format)
            throw UsageError(std::format("--format {}: use float32, float64, int24 or int16", formatText));
        const double rate = args.number("rate", 48000.0);
        if (!(rate > 0.0))
            throw UsageError("--rate must be positive");
        const auto framesOption = args.integer("frames");
        const auto seconds = args.number("seconds");
        if (framesOption && seconds)
            throw UsageError("give --seconds or --frames, not both");
        if (framesOption && *framesOption < 0)
            throw UsageError("--frames cannot be negative");
        const std::size_t frames = framesOption ? static_cast<std::size_t>(*framesOption)
                                                : static_cast<std::size_t>(std::llround(seconds.value_or(1.0) * rate));
        const std::size_t channels = args.count("channels", 1);
        if (channels == 0)
            throw UsageError("--channels must be at least 1");

        std::vector<ta::Partial> sines;
        for (const std::string& s : args.all("sine"))
        {
            const auto colon = s.find(':');
            ta::Partial p;
            p.hz = parseNumber(std::string_view(s).substr(0, colon), "--sine");
            p.amplitude = colon == std::string::npos ? 0.5 : parseNumber(std::string_view(s).substr(colon + 1), "--sine");
            sines.push_back(p);
        }
        const std::size_t randomCount = args.count("random-partials", 0);
        const double minHz = args.number("min-hz", 30.0);
        const double maxHz = args.number("max-hz", 18000.0);
        const double rms = args.number("rms", 0.2);
        const auto seed = static_cast<std::uint64_t>(args.count("seed", 1));
        const double noise = args.number("noise", 0.0);
        const double delay = args.number("delay", 0.0);
        const double fade = args.number("fade", 0.0);
        if (fade < 0.0 || 4.0 * fade >= static_cast<double>(frames) + 1.0)
            throw UsageError("--fade must be positive and shorter than a quarter of the length");
        struct ClickAt
        {
            std::size_t frame = 0;
            double amplitude = 0.0;
            std::optional<std::size_t> channel;  // every channel when empty
        };
        std::vector<ClickAt> clicks;
        for (const std::string& c : args.all("click"))
        {
            const auto colon = c.find(':');
            if (colon == std::string::npos)
                throw UsageError(std::format("--click {}: use <frame>:<dbfs>[:<channel>]", c));
            const auto frame = parseInteger(std::string_view(c).substr(0, colon), "--click");
            if (frame < 0 || static_cast<std::size_t>(frame) >= frames)
                throw UsageError(std::format("--click {}: the frame is outside the file", c));
            const auto second = c.find(':', colon + 1);
            ClickAt click;
            click.frame = static_cast<std::size_t>(frame);
            click.amplitude =
                ta::dbToAmplitude(parseNumber(std::string_view(c).substr(colon + 1, second == std::string::npos
                                                                                        ? std::string::npos
                                                                                        : second - colon - 1),
                                              "--click"));
            if (second != std::string::npos)
            {
                const auto channel = parseInteger(std::string_view(c).substr(second + 1), "--click");
                if (channel < 0 || static_cast<std::size_t>(channel) >= channels)
                    throw UsageError(std::format("--click {}: the channel is outside the file", c));
                click.channel = static_cast<std::size_t>(channel);
            }
            clicks.push_back(click);
        }
        args.finish();

        // With --fade F the material sits in a gate that starts F samples in and ends F samples
        // before the end, and fades over F samples; the gate moves with the delay.
        ta::Gate gate;
        double start = 0.0;
        if (fade > 0.0)
        {
            gate = {static_cast<double>(frames) - 2.0 * fade, fade, fade};
            start = fade;
        }

        ta::Audio audio;
        audio.sampleRate = rate;
        for (std::size_t ch = 0; ch < channels; ++ch)
        {
            std::vector<ta::Partial> parts = sines;
            if (randomCount > 0)
            {
                const auto random = ta::randomPartials(randomCount, minHz, maxHz, rms, seed + ch);
                parts.insert(parts.end(), random.begin(), random.end());
            }
            std::vector<double> x = ta::partials(frames, rate, parts, start + delay, gate);
            if (noise > 0.0)
            {
                const auto n = ta::whiteNoise(frames, noise, seed + 1000 + ch);
                for (std::size_t i = 0; i < frames; ++i)
                    x[i] += n[i];
            }
            for (const ClickAt& click : clicks)
                if (!click.channel || *click.channel == ch)
                    x[click.frame] += click.amplitude;
            audio.channels.push_back(std::move(x));
        }
        const std::size_t clipped = ta::writeWav(outPath, audio, *format);
        std::printf("wrote      %s: %s, %.0f Hz, %zu ch, %zu frames%s\n", utf8(outPath).c_str(), formatText.c_str(), rate,
                    channels, frames, clipped > 0 ? std::format(", {} samples clipped", clipped).c_str() : "");
        return kExitOk;
    }

    // ---- print: the Deck's print of a file ----
    //
    // The Deck's file print (plugins\deck\PrintService.cpp, runOne) decodes the source with JUCE's readers and
    // pushes it in pieces through spool_core's print::Resampler into a print::PrintFile, after a dry pass for the
    // 24-bit rule. This is the same sequence on the same code. The decode is spool_testaudio's: for WAV it gives the
    // same floats as JUCE's (float32 as stored; an n-bit integer s as s / 2^(n-1), exact in float), so the files
    // are the same bit for bit. tests\flchecks' print_parity test holds the two to that.

    // The pieces the Deck pushes (PrintService.cpp's kPieceFrames; the resampler's output does not depend on them)
    // and the highest rate it takes (its kMaxSampleRate).
    constexpr int kPrintPieceFrames = 65536;
    constexpr double kPrintMaxSampleRate = 768000.0;

    // PrintWriter.cpp's trimGain(): the gain of a 24-bit trim of `tenths` tenths of a dB, by the same expression,
    // so a trim given with --trim-db is the Deck's to the bit.
    double trimGain(int tenths)
    {
        return std::pow(10.0, -tenths / 200.0);
    }

    // Scales float frames on their way to the file: --trim-db with float32 output, a reference for a trimmed
    // 24-bit print. (The Deck writes float prints as they are; only its 24-bit samples take a gain.)
    class GainSink final : public print::FrameSink
    {
    public:
        GainSink(print::FrameSink& next, double gain, int channels) : next_(next), gain_(gain), channels_(channels) {}

        bool write(const float* const* channels, int frames) override
        {
            const float* scaled[2] = {nullptr, nullptr};
            for (int c = 0; c < channels_; ++c)
            {
                auto& buffer = buffers_[c];
                buffer.resize(static_cast<std::size_t>(frames));
                for (int i = 0; i < frames; ++i)
                    buffer[static_cast<std::size_t>(i)] = static_cast<float>(static_cast<double>(channels[c][i]) * gain_);
                scaled[c] = buffer.data();
            }
            return next_.write(scaled, frames);
        }

    private:
        print::FrameSink& next_;
        double gain_;
        int channels_;
        std::vector<float> buffers_[2];
    };

    std::string dbfsText(double linear)
    {
        return linear > 0.0 ? std::format("{:+.1f} dBFS", 20.0 * std::log10(linear)) : std::string("-inf dBFS");
    }

    int runPrint(Args& args)
    {
        const auto inPath = pathFromUtf8(args.require("in"));
        const auto outPath = pathFromUtf8(args.require("out"));
        const auto centsText = args.get("cents");
        const auto ratioOption = args.number("ratio");
        const auto fromBpm = args.number("from-bpm");
        const auto toBpm = args.number("to-bpm");
        const std::string formatText = args.get("format").value_or("float32");
        const auto oversText = args.get("overs");
        const auto trimDb = args.number("trim-db");
        const auto out = jsonPath(args);
        args.finish();

        // The speed, given once.
        const int speeds = (centsText ? 1 : 0) + (ratioOption ? 1 : 0) + ((fromBpm || toBpm) ? 1 : 0);
        if (speeds != 1)
            throw UsageError("give the speed once: --cents, --ratio, or --from-bpm with --to-bpm");
        if (fromBpm.has_value() != toBpm.has_value())
            throw UsageError("--from-bpm and --to-bpm go together");
        double cents = 0.0;
        double ratio = 0.0;
        if (centsText)
        {
            // The Deck stores cents and prints at 2^(c / 1200) (PrintService::startPrint).
            cents = parseNumber(*centsText, "--cents");
            ratio = units::ratioFromCents(cents);
        }
        else if (ratioOption)
        {
            ratio = *ratioOption;
            cents = units::centsFromRatio(ratio);
        }
        else
        {
            if (!(*fromBpm > 0.0) || !(*toBpm > 0.0))
                throw UsageError("--from-bpm and --to-bpm must be above 0");
            // A typed RESULT: the Deck holds c = 1200 log2(to / from) and prints at 2^(c / 1200).
            cents = units::centsFromRatio(*toBpm / *fromBpm);
            ratio = units::ratioFromCents(cents);
        }

        // The format and the 24-bit rule.
        print::SampleFormat format = print::SampleFormat::Float32;
        if (formatText == "int24")
            format = print::SampleFormat::Int24;
        else if (formatText != "float32")
            throw UsageError(std::format("--format {}: use float32 or int24", formatText));
        print::OversRule overs = print::OversRule::Trim;
        if (oversText)
        {
            if (format != print::SampleFormat::Int24)
                throw UsageError("--overs is for --format int24");
            if (*oversText == "float")
                overs = print::OversRule::Float;
            else if (*oversText != "trim")
                throw UsageError(std::format("--overs {}: use trim or float", *oversText));
            if (trimDb)
                throw UsageError("give --overs or --trim-db, not both");
        }
        int trimTenths = 0;
        if (trimDb)
        {
            const double tenths = *trimDb * 10.0;
            if (!(tenths >= 0.0 && tenths <= 2000.0) || std::abs(tenths - std::round(tenths)) > 1e-6)
                throw UsageError("--trim-db is a trim of 0 to 200 dB in whole tenths, as a print's name states it "
                                 "(\"[24b -2.3dB]\" is 2.3)");
            trimTenths = static_cast<int>(std::lround(tenths));
        }

        // The Deck's refusals (6.8.2 step 3; the parameter's range).
        switch (print::checkRate(ratio))
        {
        case print::RateCheck::Ok:
            break;
        case print::RateCheck::Unity:
            throw std::runtime_error("nothing to print at 1.00x (a speed of exactly 0 c), as the Deck says");
        case print::RateCheck::OutOfRange:
            throw std::runtime_error(std::format("the speed {} c (ratio {}) is out of range: prints take -2400 to +2400 c",
                                                 cents, ratio));
        }

        if (outPath.extension() != ".wav")
            throw UsageError("--out must name a .wav file");
        std::error_code ec;
        if (std::filesystem::exists(outPath, ec))
            throw std::runtime_error(std::format("{} exists: prints are never overwritten", utf8(outPath)));

        // The source, as the Deck takes it.
        const ta::WavFile in = ta::readWav(inPath);
        if (!in.headerComplete)
            throw std::runtime_error(std::format("{}: the header is incomplete ({})", utf8(inPath), in.headerProblem));
        const std::size_t channels = in.audio.channelCount();
        if (channels != 1 && channels != 2)
            throw std::runtime_error(std::format("prints are mono or stereo: {} has {} channels", utf8(inPath), channels));
        const double whole = std::round(in.audio.sampleRate);
        if (!(whole >= 1.0 && whole <= kPrintMaxSampleRate) || std::abs(in.audio.sampleRate - whole) > 1e-6)
            throw std::runtime_error(std::format("unsupported sample rate: {} Hz", in.audio.sampleRate));
        const std::size_t frames = in.audio.frames();
        if (frames == 0)
            throw std::runtime_error(std::format("{} has no audio", utf8(inPath)));
        const int channelCount = static_cast<int>(channels);
        std::vector<float> samples[2];
        for (std::size_t c = 0; c < channels; ++c)
        {
            samples[c].resize(frames);
            std::transform(in.audio.channels[c].begin(), in.audio.channels[c].end(), samples[c].begin(),
                           [](double v) { return static_cast<float>(v); });
        }

        // The whole source through a resampler into a sink, in the Deck's pieces.
        auto stream = [&](print::Resampler& resampler, print::FrameSink& sink) {
            for (std::size_t at = 0; at < frames; at += kPrintPieceFrames)
            {
                const int count = static_cast<int>(std::min<std::size_t>(kPrintPieceFrames, frames - at));
                const float* from[2] = {samples[0].data() + at, (channels == 2 ? samples[1].data() : samples[0].data()) + at};
                if (!resampler.push(from, count, sink))
                    return false;
            }
            return resampler.finish(sink);
        };

        // 24-bit: a dry pass finds the print's exact extremes and the rule decides (6.8.5), unless a trim is given.
        print::Int24Decision decision;
        decision.format = format;
        if (trimDb)
        {
            decision.trimTenthsDb = trimTenths;
            decision.gain = trimGain(trimTenths);
        }
        else if (format == print::SampleFormat::Int24)
        {
            print::Resampler dry(ratio, channelCount);
            print::NullSink nothing;
            stream(dry, nothing);
            decision = print::decideInt24(dry.maxSample(), dry.minSample(), overs);
        }

        const std::int64_t expected = print::outputFrames(static_cast<std::int64_t>(frames), ratio);
        if (!print::fitsInWav(expected, decision.format, channelCount))
            throw std::runtime_error("the print would be longer than a WAV file can hold (4 GiB)");

        std::filesystem::path folder = outPath.parent_path();
        if (folder.empty())
            folder = std::filesystem::current_path();
        std::filesystem::create_directories(folder);

        print::PrintFile file;
        if (!file.open(folder, utf8(outPath.stem()),
                       {static_cast<std::uint32_t>(whole), channelCount, decision.format, decision.gain}))
            throw std::runtime_error(file.error());
        print::Resampler resampler(ratio, channelCount);
        bool streamed = false;
        if (decision.format == print::SampleFormat::Float32 && trimTenths > 0)
        {
            GainSink scaled(file, decision.gain, channelCount);
            streamed = stream(resampler, scaled);
        }
        else
        {
            streamed = stream(resampler, file);
        }
        if (!streamed)
        {
            const std::string why = file.error().empty() ? std::string("the print could not be written") : file.error();
            file.discard();
            throw std::runtime_error(why);
        }
        if (!file.finish())
            throw std::runtime_error(file.error());
        if (!std::filesystem::equivalent(file.finalPath(), outPath, ec))
            throw std::runtime_error(std::format("{} appeared during the print, so the print is {}", utf8(outPath),
                                                 utf8(file.finalPath())));

        const double peak = resampler.peak() * decision.gain;
        std::string note;
        if (decision.wouldClip())
            note = decision.format == print::SampleFormat::Int24
                       ? std::format("24-bit would clip by {}.{} dB: trimmed by {}.{} dB", decision.clipTenthsDb() / 10,
                                     decision.clipTenthsDb() % 10, decision.trimTenthsDb / 10, decision.trimTenthsDb % 10)
                       : std::format("24-bit would clip by {}.{} dB: written as 32-bit float", decision.clipTenthsDb() / 10,
                                     decision.clipTenthsDb() % 10);
        else if (trimDb)
            note = std::format("trimmed by {}.{} dB as given", trimTenths / 10, trimTenths % 10);
        else if (decision.format == print::SampleFormat::Float32 && peak > 1.0)
            note = std::format("peak {}: 32-bit float keeps the overs", dbfsText(peak));
        const char* formatName = decision.format == print::SampleFormat::Int24 ? "int24" : "float32";

        printFile("source", inPath, in);
        std::printf("speed      %+.6f c, ratio %.12f\n", cents, ratio);
        std::printf("print      %s: %s, %.0f Hz, %zu ch, %lld frames (ceil(N / r) = %lld), peak %s\n",
                    utf8(file.finalPath()).c_str(), formatName, whole, channels,
                    static_cast<long long>(file.framesWritten()), static_cast<long long>(expected), dbfsText(peak).c_str());
        if (!note.empty())
            std::printf("note       %s\n", note.c_str());

        if (out)
        {
            ta::JsonWriter json;
            json.beginObject();
            json.member("tool", "spool_wavtool");
            json.member("command", "print");
            json.member("report_version", 1);
            json.key("input");
            writeFileInfo(json, inPath, in);
            json.key("output");
            json.beginObject();
            json.member("path", utf8(file.finalPath()));
            json.member("format", formatName);
            json.member("sample_rate", whole);
            json.member("channels", static_cast<std::uint64_t>(channels));
            json.member("frames", static_cast<std::int64_t>(file.framesWritten()));
            json.endObject();
            json.key("speed");
            json.beginObject();
            json.member("cents", cents);
            // The same number as text, for readers whose JSON numbers lose digits (Windows PowerShell's).
            json.member("cents_text", std::format("{}", cents));
            json.member("ratio", ratio);
            json.key("from_bpm");
            fromBpm ? json.value(*fromBpm) : json.null();
            json.key("to_bpm");
            toBpm ? json.value(*toBpm) : json.null();
            json.endObject();
            json.member("expected_frames", static_cast<std::int64_t>(expected));
            json.member("kernel", "print");
            json.member("peak", peak);
            json.member("untrimmed_peak", resampler.peak());
            json.member("trim_tenths_db", decision.trimTenthsDb);
            json.member("clip_db", decision.clipDb);
            json.member("clipped_samples", static_cast<std::uint64_t>(file.clippedSamples()));
            json.member("note", note);
            json.endObject();
            writeText(*out, json.str());
        }
        return kExitOk;
    }

    // ---- diff: exact equality of the samples ----

    int runDiff(Args& args)
    {
        const auto aPath = pathFromUtf8(args.require("a"));
        const auto bPath = pathFromUtf8(args.require("b"));
        const std::size_t skipStart = args.count("skip-start", 0);
        const std::size_t skipEnd = args.count("skip-end", 0);
        const auto out = jsonPath(args);
        args.finish();

        const ta::WavFile a = ta::readWav(aPath);
        const ta::WavFile b = ta::readWav(bPath);
        if (a.audio.sampleRate != b.audio.sampleRate)
            throw std::runtime_error(std::format("the sample rates differ: {} and {} Hz", a.audio.sampleRate, b.audio.sampleRate));
        if (a.audio.channelCount() != b.audio.channelCount())
            throw std::runtime_error(std::format("the channel counts differ: {} and {}", a.audio.channelCount(),
                                                 b.audio.channelCount()));
        const std::size_t common = std::min(a.audio.frames(), b.audio.frames());
        if (skipStart + skipEnd >= common)
            throw std::runtime_error(std::format("nothing to compare: the files share {} frames", common));
        const std::size_t begin = skipStart;
        const std::size_t end = common - skipEnd;

        std::size_t differing = 0;
        std::optional<std::size_t> first;
        std::size_t last = 0;
        double largest = 0.0;
        std::size_t largestFrame = 0;
        std::size_t largestChannel = 0;
        for (std::size_t n = begin; n < end; ++n)
        {
            bool differs = false;
            for (std::size_t c = 0; c < a.audio.channelCount(); ++c)
            {
                const double x = a.audio.channels[c][n];
                const double y = b.audio.channels[c][n];
                if (x == y)
                    continue;
                differs = true;  // NaN against anything counts as a difference
                const double d = std::abs(y - x);
                if (d > largest)
                {
                    largest = d;
                    largestFrame = n;
                    largestChannel = c;
                }
            }
            if (differs)
            {
                ++differing;
                if (!first)
                    first = n;
                last = n;
            }
        }
        const bool identical = differing == 0;
        const auto lengthDifference = static_cast<std::int64_t>(b.audio.frames()) - static_cast<std::int64_t>(a.audio.frames());

        printFile("a", aPath, a);
        printFile("b", bPath, b);
        std::printf("compared   frames %zu .. %zu (%zu); b is %lld frames %s than a\n", begin, end, end - begin,
                    static_cast<long long>(std::llabs(lengthDifference)), lengthDifference < 0 ? "shorter" : "longer");
        if (identical)
            std::printf("identical  every compared frame is equal\n");
        else
            std::printf("different  %zu frames differ, from frame %zu to %zu; the largest difference is %s dBFS at frame %zu, "
                        "channel %zu\n",
                        differing, *first, last, db(ta::amplitudeToDb(largest)).c_str(), largestFrame, largestChannel);

        if (out)
        {
            ta::JsonWriter json;
            json.beginObject();
            json.member("tool", "spool_wavtool");
            json.member("command", "diff");
            json.member("report_version", 1);
            json.key("a");
            writeFileInfo(json, aPath, a);
            json.key("b");
            writeFileInfo(json, bPath, b);
            json.key("compared");
            json.beginObject();
            json.member("begin", static_cast<std::uint64_t>(begin));
            json.member("end", static_cast<std::uint64_t>(end));
            json.member("frames", static_cast<std::uint64_t>(end - begin));
            json.endObject();
            json.member("length_difference", lengthDifference);
            json.member("identical", identical);
            json.member("differing_frames", static_cast<std::uint64_t>(differing));
            json.key("first_differing_frame");
            first ? json.value(static_cast<std::uint64_t>(*first)) : json.null();
            json.key("last_differing_frame");
            first ? json.value(static_cast<std::uint64_t>(last)) : json.null();
            json.member("max_abs_difference", largest);
            json.key("max_abs_difference_dbfs");
            identical ? json.null() : json.value(ta::amplitudeToDb(largest));
            json.key("max_abs_difference_frame");
            identical ? json.null() : json.value(static_cast<std::uint64_t>(largestFrame));
            json.key("max_abs_difference_channel");
            identical ? json.null() : json.value(static_cast<std::uint64_t>(largestChannel));
            json.endObject();
            writeText(*out, json.str());
        }
        return identical ? kExitOk : kExitThresholdFailed;
    }

    int run(const std::vector<std::string>& argv)
    {
        if (argv.empty() || argv.front() == "help" || argv.front() == "--help" || argv.front() == "-h")
        {
            std::fputs(kHelp.data(), stdout);
            return argv.empty() ? kExitError : kExitOk;
        }
        const std::string& command = argv.front();
        const std::vector<std::string> rest(argv.begin() + 1, argv.end());
        if (command == "compare")
        {
            Args args(rest, {"relative"});
            return runCompare(args);
        }
        Args args(rest, {});
        if (command == "info")
            return runInfo(args);
        if (command == "fundamental")
            return runFundamental(args);
        if (command == "clicks")
            return runClicks(args);
        if (command == "sidebands")
            return runSidebands(args);
        if (command == "generate")
            return runGenerate(args);
        if (command == "print")
            return runPrint(args);
        if (command == "diff")
            return runDiff(args);
        throw UsageError(std::format("unknown command '{}'", command));
    }

    int guardedRun(const std::vector<std::string>& argv)
    {
        try
        {
            return run(argv);
        }
        catch (const UsageError& e)
        {
            std::fprintf(stderr, "spool_wavtool: %s (run 'spool_wavtool help' for usage)\n", e.what());
        }
        catch (const std::exception& e)
        {
            std::fprintf(stderr, "spool_wavtool: error: %s\n", e.what());
        }
        return kExitError;
    }
}

#ifdef _WIN32
// The arguments as UTF-16, so paths outside the ANSI code page survive; held as UTF-8 inside.
int wmain(int argc, wchar_t** argv)
{
    std::vector<std::string> args;
    for (int i = 1; i < argc; ++i)
        args.push_back(utf8(std::filesystem::path(argv[i])));
    return guardedRun(args);
}
#else
int main(int argc, char** argv)
{
    return guardedRun(std::vector<std::string>(argv + 1, argv + argc));
}
#endif
