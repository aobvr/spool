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

#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdio>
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
        --click <frame>:<dbfs>  add a one-sample click; repeatable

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
        const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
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
        std::vector<std::pair<std::size_t, double>> clicks;
        for (const std::string& c : args.all("click"))
        {
            const auto colon = c.find(':');
            if (colon == std::string::npos)
                throw UsageError(std::format("--click {}: use <frame>:<dbfs>", c));
            const auto frame = parseInteger(std::string_view(c).substr(0, colon), "--click");
            if (frame < 0 || static_cast<std::size_t>(frame) >= frames)
                throw UsageError(std::format("--click {}: the frame is outside the file", c));
            clicks.emplace_back(static_cast<std::size_t>(frame),
                                ta::dbToAmplitude(parseNumber(std::string_view(c).substr(colon + 1), "--click")));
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
            for (const auto& [frame, amplitude] : clicks)
                x[frame] += amplitude;
            audio.channels.push_back(std::move(x));
        }
        const std::size_t clipped = ta::writeWav(outPath, audio, *format);
        std::printf("wrote      %s: %s, %.0f Hz, %zu ch, %zu frames%s\n", utf8(outPath).c_str(), formatText.c_str(), rate,
                    channels, frames, clipped > 0 ? std::format(", {} samples clipped", clipped).c_str() : "");
        return kExitOk;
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
