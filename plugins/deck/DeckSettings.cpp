#include "DeckSettings.h"

#include "spool_core/KeyMath.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <string>

namespace spool::deck
{
    // ---- the JSON writer ----

    namespace json
    {
        juce::String quote(const juce::String& text)
        {
            const std::string utf8 = text.toStdString();
            std::string out;
            out.reserve(utf8.size() + 2);
            out += '"';
            for (const char ch : utf8)
            {
                const auto c = static_cast<unsigned char>(ch);
                switch (c)
                {
                case '"': out += "\\\""; break;
                case '\\': out += "\\\\"; break;
                case '\n': out += "\\n"; break;
                case '\r': out += "\\r"; break;
                case '\t': out += "\\t"; break;
                case '\b': out += "\\b"; break;
                case '\f': out += "\\f"; break;
                default:
                    if (c < 0x20)
                    {
                        char escaped[8];
                        std::snprintf(escaped, sizeof(escaped), "\\u%04x", static_cast<unsigned>(c));
                        out += escaped;
                    }
                    else
                    {
                        out += ch;
                    }
                }
            }
            out += '"';
            return juce::String::fromUTF8(out.data(), static_cast<int>(out.size()));
        }

        juce::String number(double value)
        {
            if (!std::isfinite(value))
                return "null";
            if (value == 0.0)
                value = 0.0; // -0 reads back as the integer 0: write it so
            char text[64];
            const auto result = std::to_chars(text, text + sizeof(text), value);
            return juce::String(text, static_cast<std::size_t>(result.ptr - text));
        }

        juce::String write(const juce::var& value)
        {
            if (value.isBool())
                return static_cast<bool>(value) ? "true" : "false";
            if (value.isInt())
                return juce::String(static_cast<int>(value));
            if (value.isInt64())
                return juce::String(static_cast<juce::int64>(value));
            if (value.isDouble())
                return number(static_cast<double>(value));
            if (value.isString())
                return quote(value.toString());
            if (const auto* array = value.getArray())
            {
                juce::String out = "[";
                for (int i = 0; i < array->size(); ++i)
                    out << (i > 0 ? "," : "") << write(array->getReference(i));
                return out + "]";
            }
            if (const auto* object = value.getDynamicObject())
            {
                juce::String out = "{";
                bool first = true;
                for (const auto& property : object->getProperties())
                {
                    out << (first ? "" : ",") << quote(property.name.toString()) << ":" << write(property.value);
                    first = false;
                }
                return out + "}";
            }
            return "null";
        }
    }

    // ---- reading ----

    namespace
    {
        // The known keys, in the order they are written.
        const char* const kKnownKeys[] = {
            "mode", "restoreTape", "speedCents", "bypass", "stop", "dip", "bend", "return",
            "tempoRef", "sourceBpm", "originalBpm", "link", "manualBpm", "manualForce", "placement",
            "lookaheadSec", "reportLookahead", "ringSec", "loopSlip", "loopBars", "glideMs", "stopMs", "startMs",
            "dipRatio", "dipBeats", "bendRangePct", "returnQuant", "monitorTrimDb", "faderRange", "faderCustomPct",
            "snap", "key", "tuningCents", "keySource", "exportRole", "printArmed", "projectName", "printFolder",
            "printBeside", "printSpeeds",
        };

        bool isKnownKey(const juce::String& name)
        {
            return std::any_of(std::begin(kKnownKeys), std::end(kKnownKeys), [&](const char* key) { return name == key; });
        }

        struct Reader
        {
            juce::StringArray* problems = nullptr;

            void problem(const juce::String& text) const
            {
                if (problems != nullptr)
                    problems->add(text);
            }

            static bool isNumber(const juce::var& v) { return v.isInt() || v.isInt64() || v.isDouble(); }

            void boolean(const juce::var& v, const char* key, bool& out) const
            {
                if (v.isBool() || v.isInt() || v.isInt64())
                    out = static_cast<bool>(v);
                else
                    problem(juce::String(key) + ": not true or false; kept " + (out ? "true" : "false"));
            }

            void number(const juce::var& v, const char* key, double lo, double hi, double& out) const
            {
                if (!isNumber(v) || !std::isfinite(static_cast<double>(v)))
                {
                    problem(juce::String(key) + ": not a number; kept " + json::number(out));
                    return;
                }
                const double value = static_cast<double>(v);
                const double clamped = std::clamp(value, lo, hi);
                if (clamped != value)
                    problem(juce::String(key) + ": " + json::number(value) + " is out of range; " + json::number(clamped) + " used");
                out = clamped;
            }

            void optionalNumber(const juce::var& v, const char* key, double lo, double hi, std::optional<double>& out) const
            {
                if (v.isVoid() || v.isUndefined())
                {
                    out.reset();
                    return;
                }
                if (!isNumber(v) || !std::isfinite(static_cast<double>(v)))
                {
                    problem(juce::String(key) + ": not a number; kept " + (out.has_value() ? json::number(*out) : juce::String("none")));
                    return;
                }
                double value = static_cast<double>(v);
                number(v, key, lo, hi, value);
                out = value;
            }

            template <typename E, std::size_t N>
            void choice(const juce::var& v, const char* key, const char* const (&names)[N], const E (&values)[N], E& out) const
            {
                const juce::String text = v.toString();
                for (std::size_t i = 0; i < N; ++i)
                {
                    if (text.equalsIgnoreCase(names[i]))
                    {
                        out = values[i];
                        return;
                    }
                }
                problem(juce::String(key) + ": '" + text + "' is not one of the choices; kept the current one");
            }
        };

        const char* const kModeNames[] = {"THRU", "TAPE"};
        const DeckMode kModeValues[] = {DeckMode::Thru, DeckMode::Tape};
        const char* const kTempoRefNames[] = {"ORIGINAL", "NEW"};
        const DeckSettings::TempoRef kTempoRefValues[] = {DeckSettings::TempoRef::Original, DeckSettings::TempoRef::New};
        const char* const kPlacementNames[] = {"AUTO", "MASTER", "TRACK"};
        const PlacementSetting kPlacementValues[] = {PlacementSetting::Auto, PlacementSetting::Master, PlacementSetting::Track};
        const char* const kLoopSlipNames[] = {"AUTO", "OFF", "TYPED"};
        const DeckSettings::LoopSlip kLoopSlipValues[] = {DeckSettings::LoopSlip::Auto, DeckSettings::LoopSlip::Off,
                                                          DeckSettings::LoopSlip::Typed};
        const char* const kReturnQuantNames[] = {"OFF", "BEAT", "BAR"};
        const DeckSettings::ReturnQuant kReturnQuantValues[] = {DeckSettings::ReturnQuant::Off, DeckSettings::ReturnQuant::Beat,
                                                                DeckSettings::ReturnQuant::Bar};
        const char* const kSnapNames[] = {"OFF", "SEMITONE", "KEY"};
        const DeckSettings::Snap kSnapValues[] = {DeckSettings::Snap::Off, DeckSettings::Snap::Semitone, DeckSettings::Snap::Key};
        const char* const kRoleNames[] = {"MASTER", "EFFECT"};
        const ExportRole kRoleValues[] = {ExportRole::Master, ExportRole::Effect};
        const char* const kKeySourceNames[] = {"TYPED", "MIDI", "LINK"};

        template <typename E, std::size_t N>
        const char* nameOf(E value, const char* const (&names)[N], const E (&values)[N])
        {
            for (std::size_t i = 0; i < N; ++i)
                if (values[i] == value)
                    return names[i];
            return names[0];
        }
    }

    bool DeckSettings::apply(const juce::var& patch, juce::StringArray* problems)
    {
        const auto* object = patch.getDynamicObject();
        if (object == nullptr)
            return false;
        const Reader r{problems};

        for (const auto& property : object->getProperties())
        {
            const juce::String name = property.name.toString();
            const juce::var& v = property.value;

            if (name == "mode") r.choice(v, "mode", kModeNames, kModeValues, mode);
            else if (name == "restoreTape") r.boolean(v, "restoreTape", restoreTape);
            else if (name == "speedCents") r.number(v, "speedCents", -kMaxSpeedCents, kMaxSpeedCents, speedCents);
            else if (name == "bypass") r.boolean(v, "bypass", bypass);
            else if (name == "stop") r.boolean(v, "stop", stop);
            else if (name == "dip") r.boolean(v, "dip", dip);
            else if (name == "bend") r.number(v, "bend", -1.0, 1.0, bend);
            else if (name == "return") r.boolean(v, "return", returnOn);
            else if (name == "tempoRef") r.choice(v, "tempoRef", kTempoRefNames, kTempoRefValues, tempoRef);
            else if (name == "sourceBpm")
            {
                if (v.isString() && v.toString().equalsIgnoreCase("host"))
                    sourceBpm.reset();
                else
                    r.optionalNumber(v, "sourceBpm", kMinBpm, kMaxBpm, sourceBpm);
            }
            else if (name == "originalBpm") r.optionalNumber(v, "originalBpm", kMinBpm, kMaxBpm, originalBpm);
            else if (name == "link") r.boolean(v, "link", link);
            else if (name == "manualBpm") r.number(v, "manualBpm", kMinBpm, kMaxBpm, manualBpm);
            else if (name == "manualForce") r.boolean(v, "manualForce", manualForce);
            else if (name == "placement") r.choice(v, "placement", kPlacementNames, kPlacementValues, placement);
            else if (name == "lookaheadSec") r.number(v, "lookaheadSec", 0.0, 60.0, lookaheadSec);
            else if (name == "reportLookahead") r.boolean(v, "reportLookahead", reportLookahead);
            else if (name == "ringSec") r.number(v, "ringSec", 10.0, 300.0, ringSec);
            else if (name == "loopSlip") r.choice(v, "loopSlip", kLoopSlipNames, kLoopSlipValues, loopSlip);
            else if (name == "loopBars")
            {
                if (v.isVoid() || v.isUndefined())
                {
                    loopBars.reset();
                }
                else if (Reader::isNumber(v) && std::isfinite(static_cast<double>(v)))
                {
                    double bars = 4.0;
                    r.number(v, "loopBars", 1.0, 64.0, bars);
                    loopBars = static_cast<int>(std::lround(bars));
                }
                else
                {
                    r.problem("loopBars: not a number of bars; kept the current value");
                }
            }
            else if (name == "glideMs") r.number(v, "glideMs", 5.0, 2000.0, glideMs);
            else if (name == "stopMs") r.number(v, "stopMs", 20.0, 4000.0, stopMs);
            else if (name == "startMs") r.number(v, "startMs", 20.0, 4000.0, startMs);
            else if (name == "dipRatio") r.number(v, "dipRatio", 0.25, 0.9, dipRatio);
            else if (name == "dipBeats") r.number(v, "dipBeats", 1.0, 16.0, dipBeats);
            else if (name == "bendRangePct") r.number(v, "bendRangePct", 1.0, 16.0, bendRangePct);
            else if (name == "returnQuant") r.choice(v, "returnQuant", kReturnQuantNames, kReturnQuantValues, returnQuant);
            else if (name == "monitorTrimDb")
            {
                double trim = monitorTrimDb;
                r.number(v, "monitorTrimDb", -6.0, 0.0, trim);
                // The four steps of 6.6.6: the nearest one.
                const double steps[] = {0.0, -1.0, -3.0, -6.0};
                const double step = *std::min_element(std::begin(steps), std::end(steps), [trim](double a, double b) {
                    return std::abs(a - trim) < std::abs(b - trim);
                });
                if (step != trim)
                    r.problem("monitorTrimDb: " + json::number(trim) + " is not 0, -1, -3 or -6; " + json::number(step) + " used");
                monitorTrimDb = step;
            }
            else if (name == "faderRange")
            {
                const juce::String text = v.toString().toUpperCase();
                if (text == "6" || text == "8" || text == "10" || text == "16" || text == "WIDE")
                    faderRange = text;
                else if (text == "CUSTOM")
                    faderRange = "custom";
                else
                    r.problem("faderRange: '" + v.toString() + "' is not 6, 8, 10, 16, WIDE or custom; kept " + faderRange);
            }
            else if (name == "faderCustomPct") r.number(v, "faderCustomPct", 1.0, 100.0, faderCustomPct);
            else if (name == "snap") r.choice(v, "snap", kSnapNames, kSnapValues, snap);
            else if (name == "key")
            {
                if (v.isVoid() || v.isUndefined() || v.toString().trim().isEmpty())
                    key = {};
                else if (keys::parseKey(v.toString().toStdString()).has_value())
                    key = v.toString();
                else
                    r.problem("key: '" + v.toString() + "' is not a key; kept " + (key.isEmpty() ? juce::String("none") : key));
            }
            else if (name == "tuningCents") r.number(v, "tuningCents", -50.0, 50.0, tuningCents);
            else if (name == "keySource")
            {
                const juce::String text = v.toString().toUpperCase();
                if (std::any_of(std::begin(kKeySourceNames), std::end(kKeySourceNames), [&](const char* s) { return text == s; }))
                    keySource = text;
                else
                    r.problem("keySource: '" + v.toString() + "' is not TYPED, MIDI or LINK; kept " + keySource);
            }
            else if (name == "exportRole") r.choice(v, "exportRole", kRoleNames, kRoleValues, exportRole);
            else if (name == "printArmed") r.boolean(v, "printArmed", printArmed);
            else if (name == "projectName") projectName = v.isString() ? v.toString() : juce::String();
            else if (name == "printFolder") printFolder = v.isString() ? v.toString() : juce::String();
            else if (name == "printBeside") r.boolean(v, "printBeside", printBeside);
            else if (name == "printSpeeds")
            {
                printSpeeds.clear();
                if (const auto* array = v.getArray())
                {
                    for (const auto& item : *array)
                    {
                        double cents = 0.0;
                        if (Reader::isNumber(item) && std::isfinite(static_cast<double>(item)))
                        {
                            r.number(item, "printSpeeds", -kMaxSpeedCents, kMaxSpeedCents, cents);
                            printSpeeds.push_back(cents);
                        }
                        else
                        {
                            r.problem("printSpeeds: an entry that is not a number was left out");
                        }
                    }
                }
                else if (!(v.isVoid() || v.isUndefined()))
                {
                    r.problem("printSpeeds: not a list; left empty");
                }
            }
        }
        return true;
    }

    std::optional<DeckSettings> DeckSettings::fromJson(const juce::String& text, juce::StringArray* problems)
    {
        juce::var parsed;
        const auto result = juce::JSON::parse(text, parsed);
        if (result.failed() || parsed.getDynamicObject() == nullptr)
        {
            if (problems != nullptr)
                problems->add("the settings are not a JSON object: " + result.getErrorMessage());
            return std::nullopt;
        }
        DeckSettings settings;
        settings.apply(parsed, problems);
        for (const auto& property : parsed.getDynamicObject()->getProperties())
            if (!isKnownKey(property.name.toString()))
                settings.unknown.set(property.name, property.value);
        return settings;
    }

    juce::String DeckSettings::toJson() const
    {
        juce::String out = "{";
        bool first = true;
        auto put = [&](const char* name, const juce::String& value) {
            out << (first ? "" : ",") << json::quote(name) << ":" << value;
            first = false;
        };
        auto boolean = [](bool b) { return juce::String(b ? "true" : "false"); };
        auto optional = [](const std::optional<double>& v) { return v.has_value() ? json::number(*v) : juce::String("null"); };

        put("mode", json::quote(nameOf(mode, kModeNames, kModeValues)));
        put("restoreTape", boolean(restoreTape));
        put("speedCents", json::number(speedCents));
        put("bypass", boolean(bypass));
        put("stop", boolean(stop));
        put("dip", boolean(dip));
        put("bend", json::number(bend));
        put("return", boolean(returnOn));
        put("tempoRef", json::quote(nameOf(tempoRef, kTempoRefNames, kTempoRefValues)));
        put("sourceBpm", sourceBpm.has_value() ? json::number(*sourceBpm) : json::quote("host"));
        put("originalBpm", optional(originalBpm));
        put("link", boolean(link));
        put("manualBpm", json::number(manualBpm));
        put("manualForce", boolean(manualForce));
        put("placement", json::quote(nameOf(placement, kPlacementNames, kPlacementValues)));
        put("lookaheadSec", json::number(lookaheadSec));
        put("reportLookahead", boolean(reportLookahead));
        put("ringSec", json::number(ringSec));
        put("loopSlip", json::quote(nameOf(loopSlip, kLoopSlipNames, kLoopSlipValues)));
        put("loopBars", loopBars.has_value() ? juce::String(*loopBars) : juce::String("null"));
        put("glideMs", json::number(glideMs));
        put("stopMs", json::number(stopMs));
        put("startMs", json::number(startMs));
        put("dipRatio", json::number(dipRatio));
        put("dipBeats", json::number(dipBeats));
        put("bendRangePct", json::number(bendRangePct));
        put("returnQuant", json::quote(nameOf(returnQuant, kReturnQuantNames, kReturnQuantValues)));
        put("monitorTrimDb", json::number(monitorTrimDb));
        put("faderRange", json::quote(faderRange));
        put("faderCustomPct", json::number(faderCustomPct));
        put("snap", json::quote(nameOf(snap, kSnapNames, kSnapValues)));
        put("key", key.isEmpty() ? juce::String("null") : json::quote(key));
        put("tuningCents", json::number(tuningCents));
        put("keySource", json::quote(keySource));
        put("exportRole", json::quote(nameOf(exportRole, kRoleNames, kRoleValues)));
        put("printArmed", boolean(printArmed));
        put("projectName", json::quote(projectName));
        put("printFolder", json::quote(printFolder));
        put("printBeside", boolean(printBeside));
        juce::String speeds = "[";
        for (std::size_t i = 0; i < printSpeeds.size(); ++i)
            speeds << (i > 0 ? "," : "") << json::number(printSpeeds[i]);
        put("printSpeeds", speeds + "]");

        for (const auto& property : unknown)
            put(property.name.toString().toRawUTF8(), json::write(property.value));
        return out + "}";
    }
}
