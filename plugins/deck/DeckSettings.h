#pragma once

#include "DeckStatus.h"

#include <juce_core/juce_core.h>

#include <optional>
#include <vector>

namespace spool::deck
{
    // Everything the Deck stores in a project (DESIGN 6.14, 11.2): the stored settings, and the values of its host
    // parameters, which a VST3 state must carry so a host can restore them. It is the state's SETT chunk, as UTF-8
    // JSON, written in a fixed key order with numbers in their shortest exact form, so writing an unchanged state
    // gives the same bytes (11.4 rule 5).
    //
    // Keys this build does not know are kept with their values and written back after the known ones, so an older
    // build does not drop a newer build's settings (11.4 rule 4). A known key with a value of the wrong type or out of
    // its range takes the nearest valid value (or the default), and the problem is reported.
    //
    // The `mode` key is the mode the user chose. A Deck reopened from a TAPE save keeps "TAPE" here while it waits in
    // THRU for its resume button (11.2), so saving it again writes the same state.
    struct DeckSettings
    {
        enum class TempoRef { Original, New };       // "FL is at" (6.2)
        enum class LoopSlip { Auto, Off, Typed };
        enum class ReturnQuant { Off, Beat, Bar };
        enum class Snap { Off, Semitone, Key };

        // ---- the host parameters' values (6.14) ----
        double speedCents = 0.0;   // `amount`: the typed double when the parameter still matches it
        bool bypass = false;
        bool stop = false;         // the gesture parameters, inert until MS3
        bool dip = false;
        double bend = 0.0;
        bool returnOn = false;

        // ---- stored settings (6.14) ----
        DeckMode mode = DeckMode::Thru;
        bool restoreTape = false;
        TempoRef tempoRef = TempoRef::Original;
        std::optional<double> sourceBpm;           // TAPE's SOURCE; nullopt: "= host"
        std::optional<double> originalBpm;         // "FL is at the new tempo": ORIGINAL; nullopt: unset
        bool link = false;
        double manualBpm = 120.0;
        bool manualForce = false;
        PlacementSetting placement = PlacementSetting::Auto;
        double lookaheadSec = 0.0;
        bool reportLookahead = false;
        double ringSec = 60.0;
        LoopSlip loopSlip = LoopSlip::Auto;
        std::optional<int> loopBars;
        double glideMs = 80.0;
        double stopMs = 500.0;
        double startMs = 500.0;
        double dipRatio = 0.5;
        double dipBeats = 4.0;
        double bendRangePct = 4.0;
        ReturnQuant returnQuant = ReturnQuant::Bar;
        double monitorTrimDb = 0.0;                // 0, -1, -3 or -6
        juce::String faderRange = "10";            // "6", "8", "10", "16", "WIDE" or "custom"
        double faderCustomPct = 10.0;              // custom: +/-1 .. +/-100 %
        Snap snap = Snap::Off;
        juce::String key;                          // the typed key ("A min"); empty: none
        double tuningCents = 0.0;                  // -50 .. +50
        juce::String keySource = "TYPED";
        ExportRole exportRole = ExportRole::Master;
        bool printArmed = false;
        juce::String projectName;
        juce::String printFolder;                  // empty: the default, Documents\Spool\Prints
        bool printBeside = false;
        std::vector<double> printSpeeds;           // the further speeds of a print, in cents (the stored unit, 7.5)

        juce::NamedValueSet unknown;               // keys this build does not know, in the order read

        // The SETT chunk's JSON.
        [[nodiscard]] juce::String toJson() const;

        // A full set from a JSON object: missing keys take their defaults. Returns nullopt when the text is not a
        // JSON object.
        [[nodiscard]] static std::optional<DeckSettings> fromJson(const juce::String& json, juce::StringArray* problems = nullptr);

        // Only the keys present in `patch` (a JSON object). Unknown keys are ignored here (they come only from
        // states). Returns false if `patch` is not an object.
        bool apply(const juce::var& patch, juce::StringArray* problems = nullptr);

        // Ranges (6.14).
        static constexpr double kMinBpm = 20.0;
        static constexpr double kMaxBpm = 999.0;
        static constexpr double kMaxSpeedCents = 2400.0;
    };

    // The JSON writer the state uses: compact, keys in the given order, doubles in their shortest exact form
    // (std::to_chars), non-finite numbers as null. Also writes any juce::var (objects keep their order).
    namespace json
    {
        [[nodiscard]] juce::String quote(const juce::String& text);
        [[nodiscard]] juce::String number(double value);
        [[nodiscard]] juce::String write(const juce::var& value);
    }
}
