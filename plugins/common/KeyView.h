#pragma once

#include "common/StripControls.h"
#include "common/StripModel.h"

#include "spool_core/KeyMath.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <optional>
#include <string>

namespace spool::common
{
    // The sounding key (DESIGN 9.1): the source key, typed (9.2) or later detected or linked, moved by the total ratio,
    // as key plus cents with the equivalent A4 beside it. With a remainder beyond 37 cents both neighbours show, lower
    // key first; the readout goes back to one key below 33 cents and keeps what it showed in between, so it does not
    // flicker while the fader rides [rev-pu PU28]. Without a source key the transposition reads in semitones and cents.
    struct KeyReading
    {
        std::string text;   // "Bb min (3A) +19.4 c", "between F# min (11A) +45.0 c and G min (6A) -55.0 c", "+1 st +19.4 c"
        std::string a4;     // "A4 = 445.0"
        bool both = false;  // both neighbours shown: the state to keep for the next reading
        keys::KeyReading reading;
    };

    // One reading, given what the readout showed before (`showingBoth`).
    [[nodiscard]] KeyReading readKey(std::optional<keys::Key> source, double totalRatio, double tuningCents,
                                     keys::Notation notation, bool showingBoth);

    // The same, keeping the hysteresis state itself: one per readout.
    class KeyReadout
    {
    public:
        KeyReading update(std::optional<keys::Key> source, double totalRatio, double tuningCents, keys::Notation notation);
        [[nodiscard]] bool showingBoth() const noexcept { return both_; }
        void reset() noexcept { both_ = false; }

    private:
        bool both_ = false;
    };

    // The typed key as the KEY field shows it: "A min (8A)", or "8A (A min)" Camelot first; empty for no key.
    [[nodiscard]] std::string typedKeyText(const juce::String& storedKey, keys::Notation notation);

    // The KEY row (8.6, 8.7): the typed key and tuning, the sounding key with its cents, and the equivalent A4; and
    // below them the nearest exact landing and the other advice of 9.1. Shared by the Deck and, in MS2, the Host.
    //
    // It can show a subset (the Deck's tab layout, docs/design/deck-layout.md): the compact form for the Speed tab,
    // or the tuning alone for the Settings tab. The parts not shown stay children, hidden and with empty bounds, so
    // setContent and the callbacks work the same in every layout.
    class KeyView final : public juce::Component
    {
    public:
        enum class Layout
        {
            Full,     // the whole row, as the strip has it
            Compact,  // "KEY [A min (8A)] -> Bb min (3A) +19.4 c" with the advice under it, in 280 x 44. A reading
                      // too long for its line (both neighbours) takes two, smaller, breaking between the two keys;
                      // the reading and the advice are whole in their tooltips. In 280 x 28 it is its first line
                      // alone (the Deck's Speed tab says the advice itself, on a line that is long enough)
            Tuning,   // the tuning field and the equivalent A4
        };

        struct Content
        {
            juce::String typedKey;    // empty: the field invites a key
            juce::String tuning;      // "+0.00 c"
            juce::String reading;
            juce::String a4;
            juce::String advice;      // the landing advice, and any further advice joined by "   "
            strip::Tone readingTone = strip::Tone::Accent;
        };

        explicit KeyView(Layout layout = Layout::Full);

        void setContent(const Content& content);

        // The user typed into the key or tuning field (committed with Enter or by leaving the field).
        std::function<void(const juce::String&)> onKeyTyped;
        std::function<void(const juce::String&)> onTuningTyped;

        void resized() override;

    private:
        void fitCompactReading();

        const Layout layout;
        juce::String readingText;  // the compact layout's reading as given; it may be shown with other break points
        ui::Caption caption{"KEY", 12.0f, true};
        ui::ValueField key;
        ui::ValueField tuning;
        ui::Caption arrow{"->"};
        juce::Label reading;
        juce::Label a4;
        juce::Label advice;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(KeyView)
    };
}
