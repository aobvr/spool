#include "DeckViewModel.h"

#include "common/KeyView.h"
#include "common/Notifications.h"

#include "spool_core/CorridorEngine.h"
#include "spool_core/GesturePlan.h"
#include "spool_core/LoopTracker.h"
#include "spool_core/TagTable.h"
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

        // ---- the STEP row (8.5 "Steps") ----

        constexpr const char* kStepTapeLimit = "TAPE plays up to 2x";
        constexpr const char* kStepSpeedLimit = "Speed spans -2400 .. +2400 c";
        constexpr const char* kStepNewTempo = "FL is at the new tempo: change FL's tempo, as the line at the right says";

        // The highest speed a step goes to: 2x while TAPE is in effect (a resume still waiting is THRU), the
        // parameter's top otherwise. The lowest is always the parameter's bottom, kMinCents.
        double stepMaxCents(const Inputs& in) noexcept
        {
            return tapeSelected(in) ? units::centsFromRatio(CorridorEngine::kMaxRatio) : kMaxCents;
        }

        // A speed moved towards its limits: nothing when it would pass one the way it goes; the limit itself within
        // keys::kExactCents of one.
        std::optional<double> withinLimits(const Inputs& in, double cents, int direction) noexcept
        {
            const double top = stepMaxCents(in);
            if (!std::isfinite(cents) || (direction > 0 && cents > top + keys::kExactCents)
                || (direction < 0 && cents < kMinCents - keys::kExactCents))
                return std::nullopt;
            if (std::abs(cents - top) < keys::kExactCents)
                return top;
            if (std::abs(cents - kMinCents) < keys::kExactCents)
                return kMinCents;
            return cents;
        }

        // The speed one step on the snap's grid takes the Deck to; nothing past a limit, and with FL at the new tempo.
        std::optional<double> stepCents(const Inputs& in, int direction)
        {
            if (direction == 0 || atNewTempo(in))
                return std::nullopt;
            return cs::steppedCents(snapOf(in.settings.snap), strip(in), direction > 0 ? 1 : -1, kMinCents, stepMaxCents(in));
        }

        // Where a step goes, as its button says it: "+8 %", "+2 st", "B min (10A) exactly", or "+2 st exactly" with no
        // source key. `total` is the step's total in cents, on the grid.
        std::string stepTarget(const Inputs& in, double total)
        {
            switch (in.settings.snap)
            {
            case DeckSettings::Snap::Off:
            {
                const long long percent = std::llround(units::percentFromRatio(units::ratioFromCents(total)));
                return percent == 0 ? std::string("0 %") : std::format("{:+d} %", percent);
            }
            case DeckSettings::Snap::Semitone:
                return signedSemitones(keys::nearestSemitone(total));
            case DeckSettings::Snap::Key:
                break;
            }
            const int n = keys::nearestSemitone(total + in.settings.tuningCents);
            const auto key = sourceKey(in);
            return (key.has_value() ? keys::keyText(keys::transpose(*key, n), in.window.notation) : signedSemitones(n)) + " exactly";
        }

        // A step button: whether it steps now, and its tooltip, where it goes with RESULT there or why it cannot.
        struct StepButtonView
        {
            bool enabled = false;
            std::string tip;
        };

        StepButtonView stepButtonOf(const Inputs& in, int direction)
        {
            if (atNewTempo(in))
                return {false, kStepNewTempo};
            const auto cents = stepCents(in, direction);
            if (!cents)
                return {false, direction > 0 && tapeSelected(in) ? kStepTapeLimit : kStepSpeedLimit};
            const double total = units::centsFromRatio(cs::tempoRatio(strip(in))) + *cents;
            return {true, std::string(direction > 0 ? "Up to " : "Down to ") + stepTarget(in, total) + ": RESULT "
                              + units::formatBpm(sourceBpm(in) * units::ratioFromCents(total))};
        }

        // ---- MS3's numbers (T3.07) ----

        double beatsPerBarOf(const Inputs& in) noexcept
        {
            const double b = in.status.block.beatsPerBar;
            return b > 0.0 && std::isfinite(b) ? b : 4.0;
        }

        // "4 bars", "1 bar", "6 beats": a loop or a dip in whole bars when it is, else in beats.
        std::string lengthName(double beats, double beatsPerBar)
        {
            const double bars = beats / beatsPerBar;
            if (std::abs(bars - std::round(bars)) < 1e-6 && bars >= 1.0)
                return plain(std::round(bars), 0) + (std::round(bars) == 1.0 ? " bar" : " bars");
            return plain(beats, 2) + (beats == 1.0 ? " beat" : " beats");
        }

        // "4-bar", for "a 4-bar loop".
        std::string lengthAdjective(double beats, double beatsPerBar)
        {
            const double bars = beats / beatsPerBar;
            if (std::abs(bars - std::round(bars)) < 1e-6 && bars >= 1.0)
                return plain(std::round(bars), 0) + "-bar";
            return plain(beats, 2) + "-beat";
        }

        // "0:16": a duration rounded down, so a bank is never promised longer than it lasts.
        std::string clockDown(double seconds)
        {
            if (!(seconds >= 0.0) || !std::isfinite(seconds))
                return "-";
            const long long total = static_cast<long long>(std::floor(seconds + 1e-9));
            if (total >= 3600)
                return std::format("{}:{:02}:{:02}", total / 3600, (total / 60) % 60, total % 60);
            return std::format("{}:{:02}", total / 60, total % 60);
        }

        bool loopKnown(const Inputs& in) noexcept
        {
            const auto& b = in.status.block;
            return b.loopBeats > 0.0 && b.loopSamples > 0.0 && b.loopStatus != static_cast<int>(LoopStatus::None);
        }

        bool loopNotRepeating(const Inputs& in) noexcept
        {
            return in.status.block.notRepeating != 0 || in.status.block.loopStatus == static_cast<int>(LoopStatus::NotRepeating);
        }

        bool loopTooLong(const Inputs& in) noexcept
        {
            const auto status = static_cast<LoopStatus>(in.status.block.loopStatus);
            return loopKnown(in) && in.status.block.loopFitsRing == 0
                   && (status == LoopStatus::Provisional || status == LoopStatus::Confirmed);
        }

        // "hearing bar 37.2, FL at 38.4" (6.6.1): the tag under the read head against the host's position, in bars of
        // the host's time signature. Empty while nothing under the head is tagged.
        std::string hearingOf(const Inputs& in)
        {
            const auto& b = in.status.block;
            if (b.heardKnown == 0)
                return {};
            TagTable::Tag heard;
            heard.known = true;
            heard.hasPpq = b.heardHasPpq != 0;
            heard.ppq = b.heardPpq;
            HostPosition host;
            host.playing = b.playing != 0;
            host.hasPpq = b.ppqValid != 0;
            host.ppq = b.ppq;
            return hearingText(heard, host, beatsPerBarOf(in));
        }

        // The badge while the head moves at its own rate: TRUE VARISPEED while varispeed is heard (6.2, PU16).
        std::string rateBadge(const Inputs& in, Tone& tone)
        {
            const bool varispeed = std::abs(in.status.block.playedRate - 1.0) > 1e-9;
            tone = varispeed ? Tone::Accent : Tone::Dim;
            return varispeed ? "TRUE VARISPEED" : "1.00x";
        }

        // The loop's pre-roll a start at its start would take (6.6.4), in seconds: the known loop's, else a 4-bar
        // loop's at the host's tempo.
        double preRollSecondsFor(const Inputs& in, double loopBeats, double rate)
        {
            const double fs = sampleRate(in);
            const double bh = hostBpm(in);
            if (!(bh > 0.0))
                return 0.0;
            const double beat = 60.0 * fs / bh;
            return std::ceil(CorridorEngine::preRollSamples(loopBeats * beat, beat, rate, fs) - 1e-9) / fs;
        }

        // ---- the analysis of the Print panel's file (9.2 to 9.6; T3.06) ----

        bool keyDetected(const Inputs& in) noexcept
        {
            return in.printAnalysis.state == AnalysisService::FileResult::State::Done && in.printAnalysis.key.valid;
        }

        // "A min (8A) +19.4 c, margin 0.064 over C maj (8B), A4 = 445.0", or with the tuning assumed "A min (8A),
        // margin 0.064 over C maj (8B), A4 = 440 (assumed)" (9.3 step 7, 9.4).
        std::string detectedKeyText(const Inputs& in)
        {
            const analysis::KeyResult& k = in.printAnalysis.key;
            std::string text = keys::keyText(k.best.key, in.window.notation);
            if (k.tuning.applied)
                text += " " + units::formatFixed(k.tuning.cents, 1, true) + " c";
            text += ", margin " + units::formatFixed(k.margin, 3, false) + " over " + keys::keyText(k.second.key, in.window.notation);
            text += k.tuning.applied ? ", " + keys::a4Text(units::equivalentA4Hz(k.tuning.cents)) : std::string(", A4 = 440 (assumed)");
            return text;
        }

        // 9.6's suggestions, at most four: "BPM 140.000 (Deck, file name, 4 bars), 105.000 (3 bars)".
        std::string temposText(const Inputs& in, double deckBpm)
        {
            const auto& a = in.printAnalysis;
            const auto suggestions = analysis::tempoSuggestions(deckBpm > 0.0 ? std::optional<double>(deckBpm) : std::nullopt,
                                                                a.metadataBpm, a.fileNameBpm, a.loopTempos);
            std::string text;
            for (std::size_t i = 0; i < suggestions.size() && i < 4; ++i)
            {
                const auto& s = suggestions[i];
                std::string sources;
                const auto add = [&sources](const std::string& name) { sources += (sources.empty() ? "" : ", ") + name; };
                if ((s.sources & analysis::kFromDeck) != 0)
                    add("Deck");
                if ((s.sources & analysis::kFromMetadata) != 0)
                    add("tag");
                if ((s.sources & analysis::kFromFileName) != 0)
                    add("file name");
                if ((s.sources & analysis::kFromLoop) != 0)
                    add(std::to_string(s.bars) + (s.bars == 1 ? " bar" : " bars"));
                text += (text.empty() ? "BPM " : ", ") + bpm(s.bpm) + " (" + sources + ")";
            }
            return text;
        }

        // ---- the export print's tile (6.8.3, 6.8.5, 8.8; T3.05) ----

        std::vector<Line> exportPrintLines(const Inputs& in)
        {
            using Status = PrintService::ExportResult::Status;
            const PrintService::ExportResult& e = in.exportPrint;
            std::vector<Line> lines;
            const std::string file = e.file.getFileName().toStdString();
            const double seconds = e.sampleRate > 0 ? static_cast<double>(e.frames) / e.sampleRate : 0.0;
            const std::string size = lengthText(seconds) + ", peak " + dbfsText(e.peak);
            switch (e.status)
            {
            case Status::None:
                return lines;
            case Status::Capturing:
                if (e.provisional)
                {
                    lines.push_back({"export print, provisional: " + file, Tone::Normal});
                    lines.push_back({size + "; written again if the export goes on", Tone::Dim});
                }
                else
                {
                    lines.push_back({"export print: capturing the export ...", Tone::Accent});
                }
                break;
            case Status::Done:
                lines.push_back({"export print: " + file, Tone::Accent});
                lines.push_back({size, Tone::Dim});
                break;
            case Status::Incomplete:
                lines.push_back({e.message.toStdString(), Tone::Warning});
                lines.push_back({file + " (" + size + ")", Tone::Dim});
                break;
            case Status::Skipped:
                lines.push_back({"export print: " + e.message.toStdString(), Tone::Dim});
                break;
            case Status::Failed:
                lines.push_back({"export print failed: " + e.message.toStdString(), Tone::Warning});
                break;
            }
            for (const auto& note : e.notes)
                lines.push_back({note.toStdString(), Tone::Dim});
            // The key of the export, once its analysis is done, when it did not name the print (9.7).
            const auto& a = in.exportAnalysis;
            if ((e.status == Status::Done || e.status == Status::Incomplete) && !e.keyInName && e.analysisId != 0
                && a.id == e.analysisId && a.state == AnalysisService::CaptureResult::State::Done && a.key.valid)
                lines.push_back({"key of the export: " + keys::keyText(a.key.best.key, in.window.notation), Tone::Dim});
            return lines;
        }

        // ---- the corridor state, its badge and its meter (6.6.3, 8.8) ----

        struct Corridor
        {
            Line state;
            std::string badge;
            Tone badgeTone = Tone::Normal;
            std::string meterText;
            bool returnEnabled = false;
            // The state says what the Deck is doing now (the tape plays, or it is bypassed or exporting), so the tab
            // layout's status line shows it; otherwise (THRU, TAPE not yet engaged, idle, stopped, starved) the
            // guidance says more.
            bool stateLeads = false;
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
                c.stateLeads = true;
                return c;
            }
            if (b.bypassed != 0)
            {
                c.state = {"BYPASSED: the input, 66 samples late", Tone::Dim};
                c.stateLeads = true;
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
            const auto engineState = static_cast<EngineState>(b.engineState);
            c.stateLeads = engineState != EngineState::Idle && engineState != EngineState::Stopped
                           && engineState != EngineState::Starved;
            std::string text;
            Tone tone = Tone::Normal;
            switch (engineState)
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
                // 8.8: "BEHIND 4.00 s - hearing bar 37.2, FL at 39.7 - ring full in 14:00".
                text = "BEHIND " + units::formatFixed(lag, 2, false) + " s";
                if (const std::string hearing = hearingOf(in); !hearing.empty())
                    text += " - " + hearing;
                const double d = b.lag + static_cast<double>(b.restLag);
                if (b.ringFullIn >= 0)
                    text += " - ring full in " + clockText(static_cast<double>(b.ringFullIn) / fs);
                else if (b.corridor > 0 && rate < 1.0)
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
                // 8.8, with the reason a loop cannot help when that is the case (6.6.4).
                text = "1.00x (STARVED) - " + std::string(loopNotRepeating(in) ? "LOOP NOT REPEATING"
                                                          : loopTooLong(in)     ? "loop longer than the ring"
                                                                                : "nothing banked");
                tone = Tone::Warning;
                c.badge = "1.00x (STARVED)";
                c.badgeTone = Tone::Warning;
                c.meterText = "nothing banked";
                break;
            case EngineState::Priming:
            {
                // 6.6.3: "1.00x (PRIMING 4 bars - 3.2 s left)", with the cause when it is a restart.
                if (loopKnown(in))
                    text = "1.00x (PRIMING " + lengthName(b.loopBeats, beatsPerBarOf(in)) + " - "
                           + units::formatFixed(static_cast<double>(std::max<std::int64_t>(0, b.primingLeft)) / fs, 1, false) + " s left)";
                else
                    text = "1.00x (PRIMING) - " + std::string(toString(LoopStatus::Seeded));
                if (b.loopCause != static_cast<int>(LoopCause::None))
                    text += " - " + std::string(toString(static_cast<LoopCause>(b.loopCause)));
                if (b.loopTempoSteady == 0)
                    text += " - tempo moved";
                tone = Tone::Normal;
                c.badge = "1.00x (PRIMING)";
                c.badgeTone = Tone::Dim;
                c.meterText = "priming";
                break;
            }
            case EngineState::Loop:
            {
                // 6.6.3: "LOOP 4 bars - audio 2.3 s old (max 7.7 s) - next splice in 0:19".
                const double age = (b.lag + static_cast<double>(b.restLag)) / fs;
                text = "LOOP " + lengthName(b.loopBeats, beatsPerBarOf(in));
                if (loopNotRepeating(in))
                {
                    text += " - LOOP NOT REPEATING";
                    tone = Tone::Warning;
                }
                else
                {
                    text += " - audio " + units::formatFixed(age, 1, false) + " s old (max "
                            + units::formatFixed(b.loopSamples / fs, 1, false) + " s)";
                    if (b.loopTempoSteady == 0)
                        text += " - tempo moved: no splice until it holds a pass";
                    else if (b.nextSpliceIn >= 0)
                        text += " - next splice in " + clockText(static_cast<double>(b.nextSpliceIn) / fs);
                    tone = Tone::Accent;
                }
                c.badge = rateBadge(in, c.badgeTone);
                c.meterText = "audio " + units::formatFixed(age, 2, false) + " s old";
                c.returnEnabled = true;
                break;
            }
            case EngineState::PreRoll:
            {
                // 6.6.3: "PRE-ROLL 0.51 s", counting down; the lookahead's silence says so (6.6.2).
                const double left = static_cast<double>(std::max<std::int64_t>(0, b.preRollLeft)) / fs;
                text = "PRE-ROLL " + units::formatFixed(left, 2, false) + " s of "
                       + units::formatFixed(static_cast<double>(b.preRoll) / fs, 2, false) + " s";
                if (b.preRollLoop == 0)
                    text += ": the lookahead fills";
                tone = Tone::Normal;
                c.badge = "PRE-ROLL";
                c.badgeTone = Tone::Normal;
                c.meterText = "pre-roll";
                break;
            }
            case EngineState::Gesture:
            {
                // 6.6.3, 6.7: "STOP", "DIP" with the time left in the move.
                const auto kind = static_cast<GestureKind>(b.gesture);
                if (kind == GestureKind::Stopped)
                {
                    text = "STOPPED (tape stop): silent until STOP is let go";
                    c.badge = "TAPE STOPPED";
                    c.badgeTone = Tone::Dim;
                }
                else
                {
                    text = kind == GestureKind::None ? std::string("GESTURE") : std::string(toString(kind));
                    if (b.gestureLeft >= 0)
                        text += " - " + units::formatFixed(static_cast<double>(b.gestureLeft) / fs, 1, false) + " s left";
                    c.badge = rateBadge(in, c.badgeTone);
                }
                tone = Tone::Accent;
                c.meterText = "lag " + units::formatFixed(lag, 2, false) + " s";
                break;
            }
            case EngineState::Returning:
            {
                // 6.6.3: "RETURN in 0.4 bar", as heard; in beats when Return quantises to the beat.
                const bool beats = in.settings.returnQuant == DeckSettings::ReturnQuant::Beat;
                const double left = beats ? b.returnBeatsLeft : b.returnBeatsLeft / beatsPerBarOf(in);
                text = "RETURN in " + units::formatFixed(std::max(0.0, left), 1, false) + (beats ? " beat" : " bar");
                tone = Tone::Accent;
                c.badge = rateBadge(in, c.badgeTone);
                c.meterText = "lag " + units::formatFixed(lag, 2, false) + " s";
                break;
            }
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

        // At the new tempo, the honest options for keeping the project's tempo (9.1), in the Deck's own terms: the
        // spool_core text names the Hosts' offset, and the Host is parked with MS2 (2026-12-11).
        std::string keepTempoText(const keys::SpeedSetting& setting)
        {
            if (setting.setting != keys::Setting::DeckNewTempo)
                return {};
            const double total = keys::totalCentsFor(keys::totalRatio(setting), setting.tuningCents);
            if (!std::isfinite(total))
                return {};
            const double residual = total - 100.0 * keys::nearestSemitone(total);
            if (std::abs(residual) < keys::kExactCents)
                return {};
            return "keep " + units::formatBpm(setting.hostBpm) + ": shift the vocal " + units::formatCents(-residual)
                   + " c (no longer pure varispeed), or retune the beat " + units::formatCents(residual) + " c (its channels' pitch)";
        }

        // ---- the instruction lines (8.7, 6.6.6, 6.8.4) ----

        // What a line is for. The tab layout (docs/design/deck-layout.md) puts the guidance on the status line, says
        // the export line in short beside PRINT ON EXPORT, and keeps the warnings whole in the footer.
        enum class LineKind
        {
            Guide,
            Export,
            Warning,
        };

        struct KindLine
        {
            Line line;
            LineKind kind = LineKind::Guide;
        };

        std::vector<KindLine> linesOf(const Inputs& in, const View& v)
        {
            std::vector<KindLine> lines;
            const auto add = [&lines](LineKind kind, std::string text, Tone tone) {
                lines.push_back({{std::move(text), tone}, kind});
            };
            const double speed = in.settings.speedCents;
            const double r = totalRatio(in);
            const double bh = hostBpm(in);
            const double total = units::centsFromRatio(r);
            const bool tape = tapeSelected(in);

            if (tape)
            {
                const double source = sourceBpm(in);
                const double result = source * r;
                const auto state = static_cast<EngineState>(in.status.block.engineState);
                const std::string leave = "FL: leave the tempo at " + bpm(bh) + ". ";
                const double fs = sampleRate(in);
                const double la = in.settings.lookaheadSec;
                if (in.status.placement == static_cast<int>(Placement::Track) && speed != 0.0)
                    add(LineKind::Guide, "On a track or bus: a held speed drifts this track "
                                             + units::formatFixed(std::abs(1.0 - r) * 60.0, 2, false)
                                             + " s/min against the others. Use the gestures for moves that come back in time.",
                                         Tone::Normal);
                else if (speed == 0.0)
                    add(LineKind::Guide, leave + "TAPE plays at 1.00x until the speed moves.", Tone::Normal);
                else if (state == EngineState::Loop || (state == EngineState::PreRoll && in.status.block.preRollLoop != 0))
                    add(LineKind::Guide, leave + "You hear " + bpm(result) + ", true varispeed, up to one loop late.", Tone::Normal);
                else if (state == EngineState::Priming)
                    add(LineKind::Guide, leave + "1.00x until a whole loop is recorded, then " + bpm(result)
                                             + ", true varispeed, up to one loop late.",
                                         Tone::Normal);
                else if (r < 1.0)
                    add(LineKind::Guide, leave + "You hear " + bpm(result) + ", true varispeed, falling behind "
                                             + units::formatFixed((1.0 - r) * 60.0, 2, false) + " s per minute; Return catches up.",
                                         Tone::Normal);
                else if (state == EngineState::PreRoll)
                    add(LineKind::Guide, leave + "Silence while the " + units::formatFixed(la, 2, false) + " s lookahead fills, then "
                                             + bpm(result) + " from its bank for " + clockDown(CorridorEngine::bankLifetime(la, r))
                                             + "; then the speed glides back to 1.00x.",
                                         Tone::Normal);
                else if (state == EngineState::Bank)
                    add(LineKind::Guide, leave + "You hear " + bpm(result) + ", true varispeed, from the bank; when it runs out the speed "
                                                 "glides back to 1.00x.",
                                         Tone::Normal);
                else
                {
                    // 8.8: what a speed-up with nothing banked needs, with the Deck's own figures.
                    const double example = la > 0.0 ? la : 2.0;
                    const std::string lookahead = "set a lookahead (" + units::formatFixed(example, 2, false) + " s buys "
                                                  + clockDown(CorridorEngine::bankLifetime(example, r)) + ")";
                    std::string loop;
                    if (loopTooLong(in))
                    {
                        const double loopSeconds = in.status.block.loopSamples / fs;
                        const double needed = std::ceil((loopSeconds + 1.0) / 10.0) * 10.0;
                        loop = "the " + lengthAdjective(in.status.block.loopBeats, beatsPerBarOf(in)) + " loop is longer than the "
                               + ringText(in) + " ring: set the ring to " + plain(std::min(needed, 300.0), 0)
                               + " s (used from the next stop)";
                    }
                    else if (loopKnown(in))
                    {
                        loop = "loop a section (this " + lengthAdjective(in.status.block.loopBeats, beatsPerBarOf(in))
                               + " loop pre-rolls " + units::formatFixed(preRollSecondsFor(in, in.status.block.loopBeats, r), 2, false)
                               + " s)";
                    }
                    else
                    {
                        loop = "loop a section (a 4-bar loop pre-rolls "
                               + units::formatFixed(preRollSecondsFor(in, 4.0 * beatsPerBarOf(in), r), 2, false) + " s)";
                    }
                    add(LineKind::Guide, "To hear " + bpm(result) + " now: " + loop + ", or " + lookahead
                                             + ". For the faster file, arm PRINT ON EXPORT or drop FL's export on Print.",
                                         Tone::Normal);
                }

                if (speed != 0.0)
                {
                    if (in.settings.exportRole == ExportRole::Effect)
                        add(LineKind::Export, "Export (EFFECT role): FL's file gets what TAPE plays, speed and its automation included.", Tone::Normal);
                    else if (in.status.printArmed != 0)
                        add(LineKind::Export, "Export: FL's file is the " + bpm(source) + " BPM original. Spool writes the " + bpm(result)
                                                  + " BPM print (PRINT ON EXPORT is armed).",
                                              Tone::Normal);
                    else
                        // 6.8.3 step 1: the line offers to arm the print.
                        add(LineKind::Export, "Export: FL's file is the " + bpm(source) + " BPM original. Spool writes the " + bpm(result)
                                                  + " BPM print if armed: arm PRINT ON EXPORT, or drop FL's file on Print.",
                                              Tone::Normal);
                }
            }
            else if (!atNewTempo(in))
            {
                if (speed == 0.0)
                    add(LineKind::Guide, "FL is at " + bpm(bh) + ". Nothing is processed: the strip is a calculator, and Print lives here.", Tone::Normal);
                else
                    add(LineKind::Guide, "FL is at " + bpm(bh) + ". Nothing is processed. A print of this project at " + bpm(sourceBpm(in) * r)
                                             + " would be " + units::formatCents(total) + " c: " + v.reading + ".",
                                         Tone::Normal);
            }
            else if (!in.settings.originalBpm.has_value())
            {
                add(LineKind::Guide, "FL is at " + bpm(bh) + ". Type the original tempo to read the varispeed that has happened.", Tone::Normal);
            }
            else
            {
                add(LineKind::Guide, "FL is at " + bpm(bh) + ", original " + bpm(*in.settings.originalBpm)
                                         + ". Resample clips are already varispeeded; this plugin passes audio through. "
                                           "Sampler one-shot channels: set their pitch to "
                                         + units::formatFixed(total, 0, true) + " c. For a pitch shifter on the master (an approximation): "
                                         + units::formatCents(total) + " c.",
                                     Tone::Normal);
            }

            if (in.status.standingWarning != 0)
                add(LineKind::Warning, common::notifications::kStandingExportWarning, Tone::Warning);
            if (tape && in.status.speedAutomated != 0 && in.settings.exportRole == ExportRole::Master)
                add(LineKind::Warning, common::notifications::kAutomatedSpeedLine, Tone::Normal);
            return lines;
        }

        // The sentence beside PRINT ON EXPORT (docs/design/deck-layout.md): the "Export ..." line cut to what an export
        // will write. FL's own file is the song at its tempo; an armed MASTER-role export with a speed also writes the
        // print (6.8.3), in THRU as in TAPE. Nothing at ratio 1, or with FL at the new tempo.
        std::string exportShortOf(const Inputs& in)
        {
            if (in.settings.speedCents == 0.0 || (atNewTempo(in) && !tapeSelected(in)))
                return {};
            if (in.settings.exportRole == ExportRole::Effect)
                return "EFFECT role: FL's own file gets what TAPE plays.";
            const double source = sourceBpm(in);
            const double result = source * totalRatio(in);
            if (in.status.printArmed != 0)
                return "Your export also writes the " + bpm(result) + " BPM print.";
            return "FL's export stays at " + bpm(source) + " BPM. Arm this to also get " + bpm(result) + ".";
        }

        // The state without the badge it starts with, for the status line that draws the badge beside it:
        // "1.00x (PRIMING) - loop not yet known" gives "loop not yet known", "PRE-ROLL 0.37 s of 0.51 s" gives
        // "0.37 s of 0.51 s". A state that says more inside the badge's own brackets gives what the brackets hold and
        // what follows them: "1.00x (PRIMING 4 bars - 3.2 s left) - pattern changed" gives "4 bars - 3.2 s left -
        // pattern changed". A role in brackets after the badge is said in words, so the detail does not open with a
        // bracket: "EXPORT (MASTER): held speed not in FL's file" gives "MASTER role: held speed not in FL's file".
        // A state that does not start with its badge is kept, but for the badge's own words where it ends in them:
        // "HOLDING 4.0 s at 1.00x" beside the badge "1.00x" gives "HOLDING 4.0 s".
        std::string stateBesideBadge(const std::string& state, const std::string& badge)
        {
            if (badge.size() > 1 && badge.ends_with(')'))
            {
                const std::string opened = badge.substr(0, badge.size() - 1) + " ";
                if (const std::size_t close = state.find(')', opened.size()); state.starts_with(opened) && close != std::string::npos)
                    return state.substr(opened.size(), close - opened.size()) + state.substr(close + 1);
            }
            if (badge.empty())
                return state;
            if (!state.starts_with(badge))
            {
                // " at <badge>" at the state's end, or before what the state adds after " - ".
                const std::string again = " at " + badge;
                const std::size_t at = state.find(again);
                if (at == std::string::npos)
                    return state;
                const std::string_view after = std::string_view(state).substr(at + again.size());
                return after.empty() || after.starts_with(" - ") ? state.substr(0, at) + std::string(after) : state;
            }
            std::string_view rest = std::string_view(state).substr(badge.size());
            if (rest.starts_with(" - "))
                rest.remove_prefix(3);
            else if (rest.starts_with(": "))
                rest.remove_prefix(2);
            while (rest.starts_with(' '))
                rest.remove_prefix(1);
            if (const std::size_t close = rest.find("): "); rest.starts_with('(') && close != std::string_view::npos)
                return std::string(rest.substr(1, close - 1)) + " role: " + std::string(rest.substr(close + 3));
            return std::string(rest);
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
            v.keepTempo = keepTempoText(setting);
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

        // The STEP row (8.5 "Steps"): each button with where it goes, or why it cannot step.
        const StepButtonView stepDown = stepButtonOf(in, -1);
        const StepButtonView stepUp = stepButtonOf(in, 1);
        v.stepDownEnabled = stepDown.enabled;
        v.stepDownTip = stepDown.tip;
        v.stepUpEnabled = stepUp.enabled;
        v.stepUpTip = stepUp.tip;

        // In TAPE the part of the fader that cannot be honoured now is shaded (6.6.3, PU16), from the engine's reach: above
        // 1.00x while nothing is banked and loop slip is not ready, above the reach otherwise; never below 1.00x.
        const double bankSeconds = b.bank / fs;
        if (v.tape && b.bypassed == 0)
        {
            const double reach = std::max(b.reachMaxRate, bankSeconds >= 0.001 ? CorridorEngine::kMaxRatio : 1.0);
            const double reachPercent = (reach - 1.0) * 100.0;
            if (span.highPercent > reachPercent + 1e-9)
            {
                v.shadeFrom = std::max(reachPercent, span.lowPercent);
                v.shadeTo = span.highPercent;
            }
            if (b.reachUnlimited != 0)
            {
                v.bankText = "loop slip: up to 2x for as long as the loop runs";
            }
            else if (bankSeconds >= 0.001)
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

        // MS3 (T3.07): the loop's span and the bar being heard on the meter, and the note under a starved head (8.8).
        if (v.tape && loopKnown(in))
        {
            v.loopSeconds = b.loopSamples / fs;
            v.loopText = "one loop = " + units::formatFixed(v.loopSeconds, 2, false) + " s";
        }
        if (v.tape)
            v.hearing = hearingOf(in);
        if (v.tape && b.engineState == static_cast<int>(EngineState::Starved))
            v.meterNote = "read head at the newest input: no audio ahead of it exists yet";
        v.reprimeEnabled = v.tape && b.tapeEngaged != 0 && b.playing != 0 && b.rendering == 0;
        v.hearLive = b.hearLive != 0;
        v.ring = plain(s.ringSec, 0);

        // The lookahead (6.6.2): what it buys at this speed, PENDING while it waits for a stop, and its cap while reported.
        v.lookahead = units::formatFixed(s.lookaheadSec, 2, false);
        v.reportLookahead = s.reportLookahead;
        if (b.lookaheadPending != 0)
        {
            v.lookaheadTag = "PENDING - stop the transport to apply";
            v.lookaheadTagTone = Tone::Hint;
        }
        else if (s.reportLookahead && (b.lookaheadCapped != 0 || s.lookaheadSec > CorridorEngine::kMaxReportedLookaheadSeconds))
        {
            v.lookaheadTag = "capped at " + units::formatFixed(CorridorEngine::kMaxReportedLookaheadSeconds, 2, false) + " s while reported";
            v.lookaheadTagTone = Tone::Dim;
        }
        {
            const double played = units::ratioFromCents(s.speedCents);
            const double la = s.lookaheadSec;
            if (!(played > 1.0 + 1e-9))
                v.lookaheadBuys = "a lookahead serves speed-ups only";
            else if (la > 0.0)
                v.lookaheadBuys = units::formatFixed(la, 2, false) + " s buys " + clockDown(CorridorEngine::bankLifetime(la, played));
            else
                v.lookaheadBuys = "2.00 s would buy " + clockDown(CorridorEngine::bankLifetime(2.0, played));
        }
        v.loopSetting = s.loopSlip;
        v.loopBars = std::to_string(s.loopBars.value_or(4));

        // The gesture buttons (6.7, 8.7): "STOP 500 ms", "DIP x0.5 1 bar", "BEND -/+ 4 %", "RETURN bar".
        v.stopLabel = "STOP " + plain(s.stopMs, 0) + " ms";
        v.dipLabel = "DIP x" + plain(s.dipRatio, 2) + " " + lengthName(s.dipBeats, beatsPerBarOf(in));
        v.bendLabel = "BEND -/+ " + plain(s.bendRangePct, 1) + " %";
        v.returnLabel = std::string("RETURN ") + (s.returnQuant == DeckSettings::ReturnQuant::Beat  ? "beat"
                                                  : s.returnQuant == DeckSettings::ReturnQuant::Off ? "now"
                                                                                                     : "bar");
        v.gesturesEnabled = v.tape && b.tapeEngaged != 0 && b.playing != 0 && b.rendering == 0;
        v.stopOn = s.stop;

        // The monitor trim (6.6.6) and "reopen in TAPE" (6.14).
        for (std::size_t i = 0; i < std::size(kTrimSteps); ++i)
            if (std::abs(kTrimSteps[i] - s.monitorTrimDb) < std::abs(kTrimSteps[v.trimIndex] - s.monitorTrimDb))
                v.trimIndex = i;
        v.trimText = "trim " + plain(kTrimSteps[v.trimIndex], 0) + " dB";
        v.restoreTape = s.restoreTape;

        // Print.
        v.exportRole = s.exportRole;
        v.project = s.projectName.toStdString();
        const double source = sourceBpm(in);
        v.printSpeeds = cs::speedListText(s.printSpeeds, source);
        const std::string totalText = units::formatCents(units::centsFromRatio(r)) + " c";
        v.printTotal = source > 0.0 ? bpm(source * r) + " BPM (" + totalText + ")" : totalText;

        // The analysis of the Print panel's file (6.8.2, 9.2, 9.6; T3.06): its key, which key names the prints, and
        // the tempo suggestions for the name.
        switch (in.printAnalysis.state)
        {
        case AnalysisService::FileResult::State::None:
            break;
        case AnalysisService::FileResult::State::Running:
            v.printKey = "key: analysing ...";
            v.printKeyTone = Tone::Dim;
            break;
        case AnalysisService::FileResult::State::Failed:
            v.printKey = "key: " + in.printAnalysis.message.toStdString();
            v.printKeyTone = Tone::Warning;
            break;
        case AnalysisService::FileResult::State::Done:
            if (keyDetected(in))
            {
                v.printKey = "key " + detectedKeyText(in);
                v.printKeyTone = Tone::Normal;
                v.printKeyNote = key.has_value() ? "the typed key " + keys::keyText(*key, in.window.notation) + " names the prints"
                                                 : std::string("it names the prints while no key is typed");
            }
            else
            {
                v.printKey = "key: not found (too little pitched material)";
                v.printKeyTone = Tone::Dim;
            }
            v.printTempos = temposText(in, source);
            break;
        }

        // The export print (6.8.3; T3.05).
        v.printArmed = in.status.printArmed != 0;
        {
            const double speedRatio = units::ratioFromCents(s.speedCents);
            const std::string target = source > 0.0 ? bpm(source * speedRatio) : units::formatCents(s.speedCents) + " c";
            v.printArm = "PRINT ON EXPORT " + target + (v.printArmed ? " [armed]" : "");
        }
        v.printPreFader = PrintService::kPreFaderLine;
        v.exportPrint = exportPrintLines(in);

        // The instruction lines, sorted for the tab layout as well: the guidance, the warnings, and the export line
        // said in short beside PRINT ON EXPORT.
        for (KindLine& line : linesOf(in, v))
        {
            switch (line.kind)
            {
            case LineKind::Guide:
                v.guide += (v.guide.empty() ? "" : " ") + line.line.text;
                break;
            case LineKind::Warning:
                v.warnings.push_back(line.line);
                break;
            case LineKind::Export:
                break;
            }
            v.lines.push_back(std::move(line.line));
        }
        // A print left incomplete, or one that could not be written, is a warning on every tab until the next export;
        // its tile says the rest on Print.
        if (!v.exportPrint.empty() && v.exportPrint.front().tone == Tone::Warning)
            v.warnings.push_back(v.exportPrint.front());
        v.exportShort = exportShortOf(in);

        // The status line beside the badge: the state while it says what the Deck is doing, the guidance otherwise.
        if (const std::string detail = stateBesideBadge(v.state, v.badge); corridor.stateLeads && !detail.empty())
        {
            v.statusDetail = detail;
            v.statusDetailTone = v.stateTone;
        }
        else
        {
            v.statusDetail = v.guide;
            v.statusDetailTone = Tone::Normal;
            // What the state says after its badge is not lost to the guidance (8.8: LOOP NOT REPEATING).
            if (!v.badge.empty())
            {
                v.statusAside = detail;
                v.statusAsideTone = v.stateTone;
            }
        }

        // The sticky notes.
        if ((in.status.notes & kNoteSpeedNotRendered) != 0)
            v.notes.push_back({kNoteSpeedNotRendered, common::notifications::kSpeedNotRenderedNote});
        if ((in.status.notes & kNoteLateRenderDetection) != 0)
            v.notes.push_back({kNoteLateRenderDetection, common::notifications::kLateRenderDetectionNote});
        // 6.8.4, after an EFFECT render.
        if ((in.status.notes & kNoteEffectBacklogCut) != 0)
            v.notes.push_back({kNoteEffectBacklogCut, units::formatFixed(in.status.effectCutSeconds, 1, false)
                                                          + " s of slowed audio were cut at the end"});
        if ((in.status.notes & kNoteEffectStarved) != 0)
            v.notes.push_back({kNoteEffectStarved, "speed-up played at 1.00x from bar "
                                                       + std::to_string(static_cast<long long>(std::floor(in.status.effectStarvedBar)))});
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

    Edit lockDetectedKey(const Inputs& in)
    {
        if (!keyDetected(in))
            return problem("no detected key to lock: drop a file on Print first");
        const analysis::KeyResult& k = in.printAnalysis.key;
        const double tuning = std::round(k.tuning.appliedCents() * 100.0) / 100.0;
        Edit e;
        set(e, "key", juce::String(keys::keyName(k.best.key)));
        set(e, "tuningCents", tuning == 0.0 ? 0.0 : tuning);
        e.hint = "key locked: " + keys::keyText(k.best.key, in.window.notation)
               + (tuning != 0.0 ? " " + units::formatFixed(tuning, 2, true) + " c" : std::string());
        return e;
    }

    // ---- the fader ----

    Edit faderTo(const Inputs& in, double percent, bool fine)
    {
        if (!std::isfinite(percent))
            return problem("not a fader position");
        const double position = cs::faderPosition(percent, spanOf(in));
        double cents = cs::centsForPercent(position, kMinCents, kMaxCents);
        if (!fine && !atNewTempo(in))
            cents = cs::snappedCents(snapOf(in.settings.snap), strip(in), cents);
        return speedTo(cents);
    }

    Edit faderReset(const Inputs&)
    {
        return speedTo(0.0);
    }

    Edit stepSpeed(const Inputs& in, int direction)
    {
        const auto cents = stepCents(in, direction);
        return cents ? speedTo(*cents) : Edit{};
    }

    Edit wheelStep(const Inputs& in, int direction, bool fine)
    {
        if (direction == 0)
            return {};
        if (!fine && !atNewTempo(in))
            return stepSpeed(in, direction);
        // One fine step from the speed's place on the range's grid, as a Shift-drag moves, and not snapped. A speed
        // past the ruler's span carries on from where it is, as a step would.
        const units::FaderSpan span = spanOf(in);
        const double step = direction > 0 ? span.fineStepPercent : -span.fineStepPercent;
        const double from = cs::onGrid(cs::percentForCents(in.settings.speedCents), span.fineStepPercent);
        const double percent = cs::onGrid(from + step, span.fineStepPercent);
        if (!(percent > -100.0))
            return {};
        const auto cents = withinLimits(in, units::centsFromRatio(units::ratioFromPercent(percent)), direction);
        return cents ? speedTo(*cents) : Edit{};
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

    Edit setPrintArmed(const Inputs&, bool armed)
    {
        return setting("printArmed", armed);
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

    // ---- MS3's controls (T3.07) ----

    namespace
    {
        // A number of seconds as typed: "2", "2.5 s", "0.25s".
        std::optional<double> parseSeconds(std::string_view text)
        {
            std::string t(text);
            while (!t.empty() && (t.back() == ' ' || t.back() == 's' || t.back() == 'S'))
                t.pop_back();
            return cs::parseNumber(cs::Field::Ms, t);
        }

        const char* cappedHint = "reported, a lookahead is at most 0.50 s: ";
    }

    Edit typeLookahead(const Inputs& in, std::string_view text)
    {
        const auto seconds = parseSeconds(text);
        if (!seconds || *seconds < 0.0)
            return problem("not a lookahead in seconds: " + std::string(text));
        const double value = std::clamp(*seconds, 0.0, CorridorEngine::kMaxLookaheadSeconds);
        Edit e = setting("lookaheadSec", value);
        if (value != *seconds)
            e.hint = "a lookahead is 0 .. 60 s: " + units::formatFixed(value, 2, false) + " s set";
        else if (in.settings.reportLookahead && value > CorridorEngine::kMaxReportedLookaheadSeconds)
            e.hint = std::string(cappedHint) + units::formatFixed(value, 2, false) + " s is cut to 0.50 s";
        else if (in.status.block.playing != 0 && tapeSelected(in))
            e.hint = "the lookahead changes at the next stop";
        return e;
    }

    Edit setReportLookahead(const Inputs& in, bool on)
    {
        Edit e = setting("reportLookahead", on);
        if (on && in.settings.lookaheadSec > CorridorEngine::kMaxReportedLookaheadSeconds)
            e.hint = std::string(cappedHint) + units::formatFixed(in.settings.lookaheadSec, 2, false) + " s is cut to 0.50 s";
        return e;
    }

    Edit chooseLoop(const Inputs&, DeckSettings::LoopSlip loop)
    {
        switch (loop)
        {
        case DeckSettings::LoopSlip::Off: return setting("loopSlip", "OFF");
        case DeckSettings::LoopSlip::Typed: return setting("loopSlip", "TYPED");
        case DeckSettings::LoopSlip::Auto: break;
        }
        return setting("loopSlip", "AUTO");
    }

    Edit typeLoopBars(const Inputs&, std::string_view text)
    {
        std::string t(text);
        if (const auto at = t.find("bar"); at != std::string::npos)
            t.erase(at);
        const auto bars = cs::parseNumber(cs::Field::Ms, t);
        if (!bars || *bars < 1.0 || *bars > 64.0 || std::abs(*bars - std::round(*bars)) > 1e-9)
            return problem("a loop is 1 to 64 whole bars: " + std::string(text));
        Edit e = setting("loopSlip", "TYPED");
        set(e, "loopBars", static_cast<int>(std::lround(*bars)));
        return e;
    }

    Edit typeRing(const Inputs&, std::string_view text)
    {
        const auto seconds = parseSeconds(text);
        if (!seconds || !(*seconds > 0.0))
            return problem("not a ring size in seconds: " + std::string(text));
        const double value = std::clamp(std::round(*seconds), CorridorEngine::kMinRingSeconds, CorridorEngine::kMaxRingSeconds);
        Edit e = setting("ringSec", value);
        e.hint = "the " + plain(value, 0) + " s ring is used from the next stop";
        return e;
    }

    Edit chooseTrim(const Inputs&, double db)
    {
        double step = kTrimSteps[0];
        for (const double s : kTrimSteps)
            if (std::abs(s - db) < std::abs(step - db))
                step = s;
        return setting("monitorTrimDb", step);
    }

    Edit setRestoreTape(const Inputs&, bool on)
    {
        return setting("restoreTape", on);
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
