#include "DeckViewModel.h"

#include "common/KeyView.h"
#include "common/Notifications.h"

#include "spool_core/Units.h"

#include <algorithm>
#include <cmath>
#include <format>

namespace spool::deck::view
{
    namespace cs = common::strip;

    namespace
    {
        // ---- small helpers ----

        double sampleRate(const Inputs& in) noexcept
        {
            return in.status.sampleRate > 0.0 && std::isfinite(in.status.sampleRate) ? in.status.sampleRate : 48000.0;
        }

        bool manualInUse(const Inputs& in) noexcept
        {
            return in.settings.manualForce || in.status.block.hostTempoValid == 0;
        }

        double clampBpm(double bpm) noexcept
        {
            return std::clamp(bpm, DeckSettings::kMinBpm, DeckSettings::kMaxBpm);
        }

        std::string bpm(double value)
        {
            return units::formatBpm(value);
        }

        // A number with no more decimals than it needs: "80", "12.5", "0.25".
        std::string plain(double value, int maxDecimals = 2)
        {
            std::string text = units::formatFixed(value, maxDecimals, false);
            if (text.find('.') != std::string::npos)
            {
                while (text.back() == '0')
                    text.pop_back();
                if (text.back() == '.')
                    text.pop_back();
            }
            return text;
        }

        // "14:00", "1:02:05".
        std::string clockText(double seconds)
        {
            if (!(seconds >= 0.0) || !std::isfinite(seconds))
                return "-";
            const long long total = std::llround(seconds);
            if (total >= 3600)
                return std::format("{}:{:02}:{:02}", total / 3600, (total / 60) % 60, total % 60);
            return std::format("{}:{:02}", total / 60, total % 60);
        }

        std::string ringText(const Inputs& in)
        {
            const double fromRing = static_cast<double>(in.status.block.corridor) / sampleRate(in);
            return plain(in.status.block.corridor > 0 ? fromRing : in.settings.ringSec, 1) + " s";
        }

        Edit problem(std::string text)
        {
            Edit e;
            e.problem = std::move(text);
            return e;
        }

        void set(Edit& e, const char* key, const juce::var& value)
        {
            if (!e.settings.isObject())
                e.settings = juce::var(new juce::DynamicObject());
            e.settings.getDynamicObject()->setProperty(key, value);
        }

        Edit setting(const char* key, const juce::var& value)
        {
            Edit e;
            set(e, key, value);
            return e;
        }

        // A new speed, clamped to the parameter's range (8.5), saying so when it was.
        Edit speedTo(double cents)
        {
            Edit e;
            if (std::isnan(cents))
                return problem("not a speed");
            const double clamped = std::clamp(cents, kMinCents, kMaxCents);
            e.speedCents = clamped == 0.0 ? 0.0 : clamped;
            if (clamped != cents)
                e.hint = "clamped to " + units::formatCents(clamped) + " c: Speed spans -2400 .. +2400 c";
            return e;
        }

        cs::Snap snapOf(DeckSettings::Snap snap) noexcept
        {
            switch (snap)
            {
            case DeckSettings::Snap::Semitone: return cs::Snap::Semitone;
            case DeckSettings::Snap::Key: return cs::Snap::Key;
            case DeckSettings::Snap::Off: break;
            }
            return cs::Snap::Off;
        }

        units::FaderSpan spanOf(const Inputs& in) noexcept
        {
            return units::faderSpan(cs::rangeFromName(in.settings.faderRange.toStdString()), units::kDeckWideLowPercent,
                                    in.settings.faderCustomPct);
        }

        std::optional<keys::Key> sourceKey(const Inputs& in)
        {
            if (in.settings.key.trim().isEmpty())
                return std::nullopt;
            return keys::parseKey(in.settings.key.toStdString());
        }

        std::string signedSemitones(int n)
        {
            return n == 0 ? std::string("0 st") : std::format("{:+d} st", n);
        }

        // ---- the corridor state, its badge and its meter (6.6.3, 8.8) ----

        struct Corridor
        {
            Line state;
            std::string badge;
            Tone badgeTone = Tone::Normal;
            std::string meterText;
            bool returnEnabled = false;
        };

        Corridor corridorOf(const Inputs& in)
        {
            Corridor c;
            if (!tapeSelected(in))
                return c;  // THRU: nothing (6.2)

            const auto& b = in.status.block;
            const double fs = sampleRate(in);
            const bool effectRender = b.rendering != 0 && in.status.exportRole == static_cast<int>(ExportRole::Effect);

            if (b.rendering != 0 && !effectRender)
            {
                c.state = {"EXPORT (MASTER): held speed not in FL's file", Tone::Accent};
                c.badge = "EXPORT";
                c.badgeTone = Tone::Accent;
                return c;
            }
            if (b.bypassed != 0)
            {
                c.state = {"BYPASSED: the input, 66 samples late", Tone::Dim};
                return c;
            }
            if (b.tapeEngaged == 0)
            {
                c.state = {"TAPE: waiting for the audio thread", Tone::Dim};
                return c;
            }

            const double lag = b.lag / fs;
            const double bank = b.bank / fs;
            const double rate = b.requestedRate;
            std::string text;
            Tone tone = Tone::Normal;
            switch (static_cast<EngineState>(b.engineState))
            {
            case EngineState::Idle:
                if (b.ringReady == 0)
                {
                    if (in.status.ringFailed != 0)
                    {
                        text = "RING FAILED: not enough memory for a " + ringText(in) + " ring";
                        tone = Tone::Warning;
                        c.badge = "RING FAILED";
                        c.badgeTone = Tone::Warning;
                    }
                    else
                    {
                        text = "PREPARING the " + ringText(in) + " ring";
                        tone = Tone::Dim;
                        c.badge = "PREPARING";
                        c.badgeTone = Tone::Dim;
                    }
                }
                else
                {
                    text = "IDLE";
                    tone = Tone::Dim;
                }
                break;
            case EngineState::Stopped:
                text = "STOPPED: 1.00x";
                c.badge = "STOPPED: 1.00x";
                c.badgeTone = Tone::Dim;
                c.meterText = "at rest, stopped";
                break;
            case EngineState::Locked:
                text = "LOCKED";
                tone = Tone::Good;
                c.badge = "1.00x";
                c.badgeTone = Tone::Dim;
                c.meterText = "at rest";
                break;
            case EngineState::Behind:
            {
                text = "BEHIND " + units::formatFixed(lag, 2, false) + " s";
                const double d = b.lag + static_cast<double>(b.restLag);
                if (b.corridor > 0 && rate < 1.0)
                    text += " - ring full in " + clockText((static_cast<double>(b.corridor) - d) / (1.0 - rate) / fs);
                tone = Tone::Accent;
                c.badge = "TRUE VARISPEED";
                c.badgeTone = Tone::Accent;
                c.meterText = "lag " + units::formatFixed(lag, 2, false) + " s";
                c.returnEnabled = true;
                break;
            }
            case EngineState::Holding:
                text = "HOLDING " + units::formatFixed(lag, 1, false) + " s at 1.00x";
                c.badge = "1.00x";
                c.badgeTone = Tone::Dim;
                c.meterText = "lag " + units::formatFixed(lag, 2, false) + " s";
                c.returnEnabled = true;
                break;
            case EngineState::Bank:
                text = "BANK " + units::formatFixed(bank, 2, false) + " s";
                if (rate > 1.0)
                    text += " = " + units::formatFixed(bank / (rate - 1.0), 1, false) + " s left";
                tone = Tone::Accent;
                c.badge = "TRUE VARISPEED";
                c.badgeTone = Tone::Accent;
                c.meterText = "bank " + units::formatFixed(bank, 2, false) + " s";
                c.returnEnabled = true;
                break;
            case EngineState::Starved:
                text = "1.00x (STARVED) - nothing banked";
                tone = Tone::Warning;
                c.badge = "1.00x (STARVED)";
                c.badgeTone = Tone::Warning;
                c.meterText = "nothing banked";
                break;
            case EngineState::RingFull:
                text = "RING FULL: back to rest";
                tone = Tone::Warning;
                c.badge = "RING FULL";
                c.badgeTone = Tone::Warning;
                c.meterText = "ring full";
                break;
            }
            if (b.speedClamped != 0)
                text += " - CLAMPED at 2.00x";
            if (effectRender)
                text = "EXPORT (EFFECT): " + text;
            c.state = {text, tone};
            return c;
        }

        // ---- the instruction lines (8.7, 6.6.6, 6.8.4) ----

        std::vector<Line> linesOf(const Inputs& in, const View& v)
        {
            std::vector<Line> lines;
            const double speed = in.settings.speedCents;
            const double r = totalRatio(in);
            const double bh = hostBpm(in);
            const double total = units::centsFromRatio(r);
            const bool tape = tapeSelected(in);

            if (tape)
            {
                const double source = sourceBpm(in);
                const double result = source * r;
                if (in.status.placement == static_cast<int>(Placement::Track) && speed != 0.0)
                    lines.push_back({"On a track or bus: a held speed drifts this track "
                                         + units::formatFixed(std::abs(1.0 - r) * 60.0, 2, false)
                                         + " s/min against the others. Use gestures (MS3), or Hosts (MS2).",
                                     Tone::Normal});
                else if (speed == 0.0)
                    lines.push_back({"FL: leave the tempo at " + bpm(bh) + ". TAPE plays at 1.00x until the speed moves.", Tone::Normal});
                else if (r < 1.0)
                    lines.push_back({"FL: leave the tempo at " + bpm(bh) + ". You hear " + bpm(result) + ", true varispeed, falling behind "
                                         + units::formatFixed((1.0 - r) * 60.0, 2, false) + " s per minute; Return catches up.",
                                     Tone::Normal});
                else if (in.status.block.engineState == static_cast<int>(EngineState::Bank))
                    lines.push_back({"FL: leave the tempo at " + bpm(bh) + ". You hear " + bpm(result) + ", true varispeed, from the bank "
                                     "an earlier slow-down left; when it runs out the speed glides back to 1.00x.",
                                     Tone::Normal});
                else
                    lines.push_back({"To hear " + bpm(result) + " live, loop a section or set a lookahead (MS3). Until then a speed-up "
                                     "plays at 1.00x; for the faster file now, drop FL's export on Print.",
                                     Tone::Normal});

                if (speed != 0.0)
                {
                    if (in.settings.exportRole == ExportRole::Effect)
                        lines.push_back({"Export (EFFECT role): FL's file gets what TAPE plays, speed and its automation included.", Tone::Normal});
                    else
                        lines.push_back({"Export: FL's file is the " + bpm(source) + " BPM original. Drop it on Print for the " + bpm(result)
                                             + " BPM file.",
                                         Tone::Normal});
                }
            }
            else if (!atNewTempo(in))
            {
                if (speed == 0.0)
                    lines.push_back({"FL is at " + bpm(bh) + ". Nothing is processed: the strip is a calculator, and Print lives here.", Tone::Normal});
                else
                    lines.push_back({"FL is at " + bpm(bh) + ". Nothing is processed. A print of this project at " + bpm(sourceBpm(in) * r)
                                         + " would be " + units::formatCents(total) + " c: " + v.reading + ".",
                                     Tone::Normal});
            }
            else if (!in.settings.originalBpm.has_value())
            {
                lines.push_back({"FL is at " + bpm(bh) + ". Type the original tempo to read the varispeed that has happened.", Tone::Normal});
            }
            else
            {
                lines.push_back({"FL is at " + bpm(bh) + ", original " + bpm(*in.settings.originalBpm)
                                     + ". Hosts and Resample clips are already varispeeded; this plugin passes audio through. "
                                       "Sampler one-shot channels: set their pitch to "
                                     + units::formatFixed(total, 0, true) + " c. For a pitch shifter on the master (an approximation): "
                                     + units::formatCents(total) + " c.",
                                 Tone::Normal});
            }

            if (in.status.standingWarning != 0)
                lines.push_back({common::notifications::kStandingExportWarning, Tone::Warning});
            if (tape && in.status.speedAutomated != 0 && in.settings.exportRole == ExportRole::Master)
                lines.push_back({common::notifications::kAutomatedSpeedLine, Tone::Normal});
            return lines;
        }

        std::string placementOf(const Inputs& in)
        {
            const bool automatic = in.settings.placement == PlacementSetting::Auto;
            switch (static_cast<Placement>(in.status.placement))
            {
            case Placement::Master: return automatic ? "Master (auto)" : "Master";
            case Placement::Track: return automatic ? "a track or bus (auto)" : "a track or bus";
            case Placement::Unknown: break;
            }
            return "not known: say where";
        }
    }

    // ---- Edit ----

    bool Edit::hasSetting(const char* key) const
    {
        const auto* object = settings.getDynamicObject();
        return object != nullptr && object->hasProperty(key);
    }

    juce::var Edit::setting(const char* key) const
    {
        const auto* object = settings.getDynamicObject();
        return object != nullptr ? object->getProperty(key) : juce::var();
    }

    bool Edit::empty() const
    {
        return !speedCents && !settings.isObject() && !mode && !hzFrom && hint.empty() && problem.empty();
    }

    // ---- the arithmetic ----

    double hostBpm(const Inputs& in) noexcept
    {
        const double host = in.status.block.hostBpm;
        if (manualInUse(in) || !(host > 0.0) || !std::isfinite(host))
            return in.settings.manualBpm;
        return host;
    }

    bool atNewTempo(const Inputs& in) noexcept
    {
        return in.settings.tempoRef == DeckSettings::TempoRef::New;
    }

    bool tapeSelected(const Inputs& in) noexcept
    {
        return in.status.tapeEffective != 0;
    }

    cs::Strip strip(const Inputs& in)
    {
        cs::Strip s;
        s.setting = atNewTempo(in) ? keys::Setting::DeckNewTempo : keys::Setting::DeckOriginalTempo;
        s.cents = in.settings.speedCents;
        s.hostBpm = hostBpm(in);
        s.declaredBpm = atNewTempo(in) ? in.settings.originalBpm : in.settings.sourceBpm;
        s.tuningCents = in.settings.tuningCents;
        s.sourceKey = sourceKey(in);
        return s;
    }

    double totalRatio(const Inputs& in)
    {
        return cs::totalRatio(strip(in));
    }

    double sourceBpm(const Inputs& in) noexcept
    {
        if (atNewTempo(in))
            return in.settings.originalBpm.value_or(0.0);
        return in.settings.sourceBpm.value_or(hostBpm(in));
    }

    // ---- the view ----

    Line stateLine(const Inputs& in)
    {
        return corridorOf(in).state;
    }

    View makeView(const Inputs& in)
    {
        View v;
        const DeckSettings& s = in.settings;
        const auto& b = in.status.block;
        const double fs = sampleRate(in);
        const cs::Strip st = strip(in);
        const double r = cs::totalRatio(st);
        const double bh = hostBpm(in);
        const bool manual = manualInUse(in);
        const bool noTempo = b.hostTempoValid == 0;
        const auto key = sourceKey(in);

        // Header.
        v.tape = tapeSelected(in);
        const Corridor corridor = corridorOf(in);
        v.badge = corridor.badge;
        v.badgeTone = corridor.badgeTone;
        v.state = corridor.state.text;
        v.stateTone = corridor.state.tone;
        if (in.status.resumePending != 0)
            v.resume = "TAPE " + units::formatCents(in.status.resumeCents) + " c" + (in.status.resumeArmed != 0 ? " (print armed)" : "")
                       + ": resume";
        v.latency = units::formatLatency(in.status.latencySamples, in.status.sampleRate);

        // "FL is at" and placement.
        v.newTempo = atNewTempo(in);
        v.newTempoAllowed = !v.tape;
        v.placement = placementOf(in);
        v.placementSetting = s.placement;

        // The BPM row.
        v.manualForce = s.manualForce;
        v.tempoNote = noTempo ? "the host sends no tempo" : "";
        const Tone manualTone = noTempo ? Tone::Warning : Tone::Dim;
        if (!v.newTempo)
        {
            if (s.sourceBpm.has_value())
            {
                v.leftLabel = "SOURCE";
                v.leftValue = bpm(*s.sourceBpm);
                v.leftTag = "TYPED";
            }
            else if (manual)
            {
                v.leftLabel = "HOST";
                v.leftValue = bpm(s.manualBpm);
                v.leftTag = "MANUAL";
                v.leftTagTone = manualTone;
                v.leftSetsManual = true;
                v.sourceIsHost = true;
            }
            else
            {
                v.leftLabel = "SOURCE";
                v.leftValue = bpm(bh);
                v.leftTag = "HOST";
                v.sourceIsHost = true;
            }
            v.rightLabel = "RESULT";
            v.rightValue = bpm(sourceBpm(in) * r);
            v.rightEditable = true;
        }
        else
        {
            v.leftLabel = "ORIGINAL";
            v.leftValue = s.originalBpm.has_value() ? bpm(*s.originalBpm) : std::string();
            v.rightLabel = "HOST";
            v.rightValue = bpm(bh);
            v.rightTag = manual ? "MANUAL" : "HOST";
            v.rightTagTone = manual ? manualTone : Tone::Dim;
            v.rightEditable = manual;
        }

        // The TOTAL row and the Hz pair.
        v.totals = cs::totals(r);
        v.hzFrom = units::formatHz(in.window.hzFrom);
        v.hzTo = units::formatHz(in.window.hzFrom * r);

        // The KEY row.
        v.typedKey = common::typedKeyText(s.key, in.window.notation);
        v.tuning = units::formatFixed(s.tuningCents, 2, true) + " c";
        const common::KeyReading reading = common::readKey(key, r, s.tuningCents, in.window.notation, in.window.keyBoth);
        v.reading = reading.text;
        v.readingBoth = reading.both;
        v.a4 = reading.a4;
        if (cs::landingKnown(st))
        {
            const keys::SpeedSetting setting = cs::speedSetting(st);
            v.landing = keys::landingAdvice(setting, key);
            v.keepTempo = keys::keepTempoAdvice(setting);
            if (v.newTempo && s.snap != DeckSettings::Snap::Off)
            {
                // 8.5: at the new tempo the ratio is fixed by two tempos, so a snap is advice about FL's tempo.
                keys::SpeedSetting at = setting;
                const bool keySnap = s.snap == DeckSettings::Snap::Key;
                if (!keySnap)
                    at.tuningCents = 0.0;
                const double total = keys::totalCentsFor(keys::totalRatio(at), at.tuningCents);
                const int n = keys::nearestSemitone(total);
                const std::string target = keySnap && key.has_value() ? keys::keyName(keys::transpose(*key, n)) : signedSemitones(n);
                if (std::abs(total - 100.0 * n) < keys::kExactCents)
                    v.snapAdvice = "on the grid: exactly " + target;
                else
                    v.snapAdvice = "set FL to " + bpm(keys::landingValue(at, n)) + " for exactly " + target;
            }
        }
        else if (v.newTempo)
        {
            v.landing = "type the original tempo";
        }

        // The SPEED fader.
        const units::FaderSpan span = spanOf(in);
        const auto range = cs::rangeFromName(s.faderRange.toStdString());
        v.faderLow = span.lowPercent;
        v.faderHigh = span.highPercent;
        v.faderStep = span.fineStepPercent;
        v.faderPercent = cs::percentForCents(s.speedCents);
        v.faderText = units::formatPercent(v.faderPercent) + " %";
        v.faderLowText = cs::spanEndText(span.lowPercent);
        v.faderHighText = cs::spanEndText(span.highPercent);
        for (std::size_t i = 0; i < cs::kRangeCount; ++i)
            if (cs::kRanges[i] == range)
                v.rangeIndex = i;
        v.customPercent = plain(s.faderCustomPct, 2);
        if (span.lowPercent < units::kDeckWideLowPercent)
            v.unreachableBelow = units::kDeckWideLowPercent;
        v.snap = s.snap;
        v.glide = plain(s.glideMs, 1);

        // In TAPE the part of the fader that cannot be honoured now is shaded (6.6.3): above 1.00x with nothing banked.
        const double bankSeconds = b.bank / fs;
        if (v.tape && b.bypassed == 0)
        {
            if (bankSeconds < 0.001)
            {
                if (span.highPercent > 0.0)
                {
                    v.shadeFrom = std::max(0.0, span.lowPercent);
                    v.shadeTo = span.highPercent;
                }
            }
            else
            {
                v.bankText = "bank " + units::formatFixed(bankSeconds, 2, false) + " s";
                const double played = units::ratioFromCents(s.speedCents);
                if (played > 1.0)
                    v.bankText += " = " + units::formatFixed(bankSeconds / (played - 1.0), 1, false) + " s at this speed";
            }
        }

        // The corridor meter.
        v.corridorVisible = v.tape;
        v.ringSeconds = static_cast<double>(b.corridor) / fs;
        v.headSeconds = (b.lag + static_cast<double>(b.restLag)) / fs;
        v.restSeconds = static_cast<double>(b.restLag) / fs;
        v.corridorText = corridor.meterText;
        v.ringText = "ring " + ringText(in);
        v.returnEnabled = v.tape && corridor.returnEnabled;
        v.corridorTone = corridor.state.tone;

        // Print.
        v.exportRole = s.exportRole;
        v.project = s.projectName.toStdString();
        const double source = sourceBpm(in);
        v.printSpeeds = cs::speedListText(s.printSpeeds, source);
        const std::string totalText = units::formatCents(units::centsFromRatio(r)) + " c";
        v.printTotal = source > 0.0 ? bpm(source * r) + " BPM (" + totalText + ")" : totalText;

        // The instruction lines and the sticky notes.
        v.lines = linesOf(in, v);
        if ((in.status.notes & kNoteSpeedNotRendered) != 0)
            v.notes.push_back({kNoteSpeedNotRendered, common::notifications::kSpeedNotRenderedNote});
        if ((in.status.notes & kNoteLateRenderDetection) != 0)
            v.notes.push_back({kNoteLateRenderDetection, common::notifications::kLateRenderDetectionNote});
        return v;
    }

    // ---- typing ----

    Edit typeTotal(const Inputs& in, cs::Field field, std::string_view text)
    {
        const auto value = cs::parseNumber(field, text);
        double ratio = 0.0;
        switch (field)
        {
        case cs::Field::Percent:
            if (!value)
                return problem("not a percent: " + std::string(text));
            ratio = units::ratioFromPercent(*value);
            break;
        case cs::Field::Semitones:
            if (!value)
                return problem("not semitones: " + std::string(text));
            ratio = units::ratioFromSemitones(*value);
            break;
        case cs::Field::Cents:
            if (!value)
                return problem("not cents: " + std::string(text));
            ratio = units::ratioFromCents(*value);
            break;
        case cs::Field::Ratio:
            if (!value)
                return problem("not a ratio: " + std::string(text));
            ratio = *value;
            break;
        case cs::Field::Hz:
        case cs::Field::Bpm:
        case cs::Field::Ms:
            return problem("not a total");
        }
        if (!(ratio > 0.0) || !std::isfinite(ratio))
            return problem("a speed is above 0x: " + std::string(text));
        return speedTo(units::offsetForTotal(ratio, cs::tempoRatio(strip(in))));
    }

    Edit typeHzTo(const Inputs& in, std::string_view text)
    {
        const auto to = cs::parseNumber(cs::Field::Hz, text);
        const auto ratio = to ? cs::ratioFromHzPair(in.window.hzFrom, *to) : std::nullopt;
        if (!ratio)
            return problem("not a frequency above 0 Hz: " + std::string(text));
        return speedTo(units::offsetForTotal(*ratio, cs::tempoRatio(strip(in))));
    }

    Edit typeHzFrom(const Inputs&, std::string_view text)
    {
        const auto from = cs::parseNumber(cs::Field::Hz, text);
        if (!from || !(*from > 0.0))
            return problem("not a frequency above 0 Hz: " + std::string(text));
        Edit e;
        e.hzFrom = *from;
        return e;
    }

    Edit chooseHzPreset(const Inputs& in, std::size_t preset)
    {
        if (preset >= units::kHzPairPresets.size())
            return problem("no such pair");
        const auto& p = units::kHzPairPresets[preset];
        Edit e = speedTo(units::offsetForTotal(units::ratioFromHzPair(p.from, p.to), cs::tempoRatio(strip(in))));
        e.hzFrom = p.from;
        return e;
    }

    Edit resetHzFrom(const Inputs&)
    {
        Edit e;
        e.hzFrom = cs::kDefaultHzFrom;
        return e;
    }

    Edit typeResult(const Inputs& in, std::string_view text)
    {
        if (atNewTempo(in))
            return problem("RESULT is for FL at the original tempo");
        const auto typed = cs::parseNumber(cs::Field::Bpm, text);
        if (!typed || !(*typed > 0.0))
            return problem("not a tempo: " + std::string(text));
        return speedTo(units::speedForResultBpm(*typed, sourceBpm(in)));
    }

    Edit typeLeft(const Inputs& in, std::string_view text)
    {
        if (atNewTempo(in))
            return typeOriginal(in, text);
        if (!in.settings.sourceBpm.has_value() && manualInUse(in))
            return typeHostBpm(in, text);
        return typeSource(in, text);
    }

    Edit typeSource(const Inputs&, std::string_view text)
    {
        const auto typed = cs::parseNumber(cs::Field::Bpm, text);
        if (!typed || !(*typed > 0.0))
            return problem("not a tempo: " + std::string(text));
        return setting("sourceBpm", clampBpm(*typed));
    }

    Edit sourceEqualsHost(const Inputs&)
    {
        return setting("sourceBpm", "host");
    }

    Edit typeOriginal(const Inputs&, std::string_view text)
    {
        const auto typed = cs::parseNumber(cs::Field::Bpm, text);
        if (!typed || !(*typed > 0.0))
            return problem("not a tempo: " + std::string(text));
        return setting("originalBpm", clampBpm(*typed));
    }

    Edit originalEqualsHost(const Inputs& in)
    {
        return setting("originalBpm", clampBpm(hostBpm(in)));
    }

    Edit originalHalf(const Inputs& in)
    {
        if (!in.settings.originalBpm.has_value())
            return problem("type the original tempo first");
        return setting("originalBpm", clampBpm(*in.settings.originalBpm / 2.0));
    }

    Edit originalDouble(const Inputs& in)
    {
        if (!in.settings.originalBpm.has_value())
            return problem("type the original tempo first");
        return setting("originalBpm", clampBpm(*in.settings.originalBpm * 2.0));
    }

    Edit typeHostBpm(const Inputs&, std::string_view text)
    {
        const auto typed = cs::parseNumber(cs::Field::Bpm, text);
        if (!typed || !(*typed > 0.0))
            return problem("not a tempo: " + std::string(text));
        return setting("manualBpm", clampBpm(*typed));
    }

    Edit setManualForce(const Inputs&, bool on)
    {
        return setting("manualForce", on);
    }

    Edit typeKey(const Inputs&, std::string_view text)
    {
        const juce::String typed = juce::String(std::string(text)).trim();
        if (typed.isEmpty())
            return setting("key", juce::String());
        const auto key = keys::parseKey(typed.toStdString());
        if (!key)
            return problem("not a key: try \"A min\", \"F#m\" or \"8A\"");
        return setting("key", juce::String(keys::keyName(*key)));
    }

    Edit typeTuning(const Inputs&, std::string_view text)
    {
        const auto cents = cs::parseTuningCents(text);
        if (!cents)
            return problem("not a tuning: type cents (\"+7.85\") or A4 in Hz (\"442 Hz\")");
        return setting("tuningCents", *cents);
    }

    // ---- the fader ----

    Edit faderTo(const Inputs& in, double percent)
    {
        if (!std::isfinite(percent))
            return problem("not a fader position");
        const double position = cs::faderPosition(percent, spanOf(in));
        double cents = cs::centsForPercent(position, kMinCents, kMaxCents);
        if (!atNewTempo(in))
            cents = cs::snappedCents(snapOf(in.settings.snap), strip(in), cents);
        return speedTo(cents);
    }

    Edit faderReset(const Inputs&)
    {
        return speedTo(0.0);
    }

    Edit chooseRange(const Inputs&, std::size_t rangeIndex)
    {
        if (rangeIndex >= cs::kRangeCount)
            return problem("no such range");
        return setting("faderRange", juce::String(std::string(cs::rangeName(cs::kRanges[rangeIndex]))));
    }

    Edit typeCustomRange(const Inputs&, std::string_view text)
    {
        std::string t(text);
        for (const std::string_view prefix : {"+/-", "\xC2\xB1"})  // "+/-" and U+00B1
            if (const auto at = t.find(prefix); at != std::string::npos)
                t.erase(at, prefix.size());
        const auto value = cs::parseNumber(cs::Field::Percent, t);
        if (!value || *value == 0.0)
            return problem("not a span in percent: " + std::string(text));
        Edit e = setting("faderRange", juce::String("custom"));
        set(e, "faderCustomPct", std::clamp(std::abs(*value), 1.0, 100.0));
        return e;
    }

    Edit chooseSnap(const Inputs&, DeckSettings::Snap snap)
    {
        switch (snap)
        {
        case DeckSettings::Snap::Semitone: return setting("snap", "SEMITONE");
        case DeckSettings::Snap::Key: return setting("snap", "KEY");
        case DeckSettings::Snap::Off: break;
        }
        return setting("snap", "OFF");
    }

    Edit typeGlide(const Inputs&, std::string_view text)
    {
        const auto ms = cs::parseNumber(cs::Field::Ms, text);
        if (!ms)
            return problem("not a glide in ms: " + std::string(text));
        return setting("glideMs", std::clamp(*ms, 5.0, 2000.0));
    }

    // ---- modes and the "FL is at" switch ----

    Edit flipToNew(const Inputs& in, FlipAnswer answer)
    {
        if (tapeSelected(in))
            return problem("TAPE needs FL at the original tempo: switch to THRU first");
        if (atNewTempo(in))
            return {};
        Edit e = setting("tempoRef", "NEW");
        if (answer == FlipAnswer::AlreadyThere)
        {
            // ORIGINAL takes the last declared value, or waits to be typed; the speed stays as an extra offset.
            if (!in.settings.originalBpm.has_value())
            {
                if (in.settings.sourceBpm.has_value())
                    set(e, "originalBpm", *in.settings.sourceBpm);
                else
                    e.hint = "type the original tempo";
            }
            return e;
        }
        // About to change FL's tempo: ORIGINAL := Bh and the speed := 0, so the total is the same once FL is at Bh * r.
        const double bh = hostBpm(in);
        const double target = bh * totalRatio(in);
        set(e, "originalBpm", clampBpm(bh));
        e.speedCents = 0.0;
        e.hint = "now set FL's tempo to " + bpm(target);
        e.hintClearsAtBpm = target;
        return e;
    }

    Edit flipToOriginal(const Inputs& in)
    {
        if (!atNewTempo(in))
            return {};
        Edit e = setting("tempoRef", "ORIGINAL");
        const double bh = hostBpm(in);
        if (in.settings.originalBpm.has_value() && *in.settings.originalBpm > 0.0 && bh > 0.0)
        {
            const double bo = *in.settings.originalBpm;
            const Edit speed = speedTo(units::centsFromRatio(bh / bo) + in.settings.speedCents);
            e.speedCents = speed.speedCents;
            e.hint = "set FL back to " + bpm(bo);
            if (!speed.hint.empty())
                e.hint += "; " + speed.hint;
            e.hintClearsAtBpm = bo;
        }
        return e;
    }

    Edit pressMode(const Inputs& in, DeckMode mode)
    {
        Edit e;
        if (mode == DeckMode::Tape && atNewTempo(in))
            e = flipToOriginal(in);  // TAPE forces FL at the original tempo (6.2)
        e.mode = mode;
        return e;
    }

    Edit choosePlacement(const Inputs&, PlacementSetting placement)
    {
        switch (placement)
        {
        case PlacementSetting::Master: return setting("placement", "MASTER");
        case PlacementSetting::Track: return setting("placement", "TRACK");
        case PlacementSetting::Auto: break;
        }
        return setting("placement", "AUTO");
    }

    // ---- print ----

    Edit chooseRole(const Inputs&, ExportRole role)
    {
        return setting("exportRole", role == ExportRole::Effect ? "EFFECT" : "MASTER");
    }

    Edit typeProject(const Inputs&, std::string_view text)
    {
        return setting("projectName", juce::String::fromUTF8(text.data(), static_cast<int>(text.size())).trim());
    }

    Edit typePrintSpeeds(const Inputs& in, std::string_view text)
    {
        const auto list = cs::parseSpeedList(text, sourceBpm(in));
        if (!list)
            return problem("not a list of speeds: type BPMs (\"140 and 110\") or totals (\"+1 st\", \"-5 %\")");
        juce::Array<juce::var> values;
        for (const double c : *list)
            values.add(std::clamp(c, kMinCents, kMaxCents));
        return setting("printSpeeds", juce::var(values));
    }

    std::string tempoFollowHint(const Inputs& in, double previousHostBpm)
    {
        if (atNewTempo(in) || in.settings.speedCents == 0.0)
            return {};
        // 6.2: RESULT moves with FL only while SOURCE is "= host"; a step in TAPE with a speed applies both, whatever
        // SOURCE is.
        const bool resultFollows = !in.settings.sourceBpm.has_value();
        const bool tape = tapeSelected(in);
        if (!resultFollows && !tape)
            return {};
        const double bh = hostBpm(in);
        if (!(previousHostBpm > 0.0) || std::abs(bh - previousHostBpm) < 0.0005)
            return {};
        std::string hint;
        if (resultFollows)
            hint = "RESULT follows FL's tempo; speed held at " + units::formatCents(in.settings.speedCents) + " c";
        if (tape)
            hint += (hint.empty() ? "" : ". ") + std::string("Changing FL's tempo and the Deck's speed at the same time applies both");
        return hint;
    }

    // ---- formats ----

    std::string lengthText(double seconds)
    {
        if (!(seconds >= 0.0) || !std::isfinite(seconds))
            return "-";
        const long long ms = std::llround(seconds * 1000.0);
        return std::format("{}:{:02}.{:03}", ms / 60000, (ms / 1000) % 60, ms % 1000);
    }

    std::string dbfsText(double linear)
    {
        if (!(linear > 0.0) || !std::isfinite(linear))
            return "-inf dBFS";
        return units::formatFixed(20.0 * std::log10(linear), 1, true) + " dBFS";
    }

    std::string bytesText(std::uint64_t bytes)
    {
        constexpr double kKiB = 1024.0;
        const double b = static_cast<double>(bytes);
        if (b < kKiB)
            return std::format("{} B", bytes);
        if (b < kKiB * kKiB)
            return std::format("{:.0f} kB", b / kKiB);
        if (b < kKiB * kKiB * kKiB)
            return std::format("{:.0f} MB", b / (kKiB * kKiB));
        return std::format("{:.1f} GB", b / (kKiB * kKiB * kKiB));
    }
}
