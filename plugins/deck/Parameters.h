#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include <atomic>
#include <limits>

namespace spool::deck
{
    // The Deck's `amount` parameter, "Speed" (DESIGN 6.14): cents over the fixed range -2400 .. +2400, which hosts
    // need, with the speed taper of rev-pu PU11 as its normalised mapping (spool::taper): cents =
    // 2400 sinh(5.3 (2x - 1)) / sinh(5.3). So +/-8 % takes about half an automation lane and a 7-bit controller step
    // near the centre is 2.0 c, and the ends still reach +/-2400 c.
    //
    // The value a host and JUCE hold is the normalised float. What the window types is a double (RESULT 150 at SOURCE
    // 140 is +119.4428... c), and the engine should use that double, not the float's 1e-5 c approximation (8.4: "the
    // engine uses the stored double"). So the parameter keeps the typed double beside the float: cents() returns the
    // double while the float is still the one the double was set as, and the float's own cents once a host has moved
    // the parameter anywhere else.
    //
    // getValue, setValue and cents() are lock-free and allocation-free: the audio thread reads the speed through
    // cents() once per block.
    class SpeedParameter final : public juce::RangedAudioParameter
    {
    public:
        SpeedParameter();

        // The normalised value, as hosts see it.
        float getValue() const override;
        void setValue(float newValue) override;
        float getDefaultValue() const override;

        // "+119.44" (8.4: two decimals), with the unit as the label ("c"). Typing accepts cents ("119.44", "+119.44 c"),
        // percent ("7.143 %") and semitones ("1.194 st").
        juce::String getText(float normalisedValue, int maximumStringLength) const override;
        float getValueForText(const juce::String& text) const override;

        const juce::NormalisableRange<float>& getNormalisableRange() const override { return range; }
        int getNumSteps() const override { return getDefaultNumParameterSteps(); }
        bool isDiscrete() const override { return false; }

        // The speed in cents: the typed double while it still matches, else the taper of the normalised value.
        [[nodiscard]] double cents() const noexcept;

        // Not for the audio thread. Stores the double and sets the parameter to its normalised value, telling the host
        // (call it between beginChangeGesture and endChangeGesture for a user's edit).
        void setCents(double cents);

        // Whether a typed double is held and still matches the parameter.
        [[nodiscard]] bool holdsTypedValue() const noexcept;

        [[nodiscard]] static float normalisedFor(double cents) noexcept;
        [[nodiscard]] static double centsFor(float normalised) noexcept;

    private:
        juce::NormalisableRange<float> range;
        std::atomic<float> normalised{0.5f};
        std::atomic<double> typed{std::numeric_limits<double>::quiet_NaN()};

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(SpeedParameter)
    };

    // A float parameter over a linear range that keeps the normalised value the host gave it, exactly (JUCE's
    // AudioParameterFloat keeps the plain value, and plain -> normalised -> plain is not exact in float, which would
    // make a restored state differ from the saved one, 11.4 rule 5). plain() is computed in double, and
    // setPlain(plain()) gives back the same normalised value. Used for `bend` (-1 .. +1).
    class LinearParameter final : public juce::RangedAudioParameter
    {
    public:
        LinearParameter(const juce::ParameterID& id, const juce::String& name, double minimum, double maximum,
                        double defaultPlain, int decimals);

        float getValue() const override;
        void setValue(float newValue) override;
        float getDefaultValue() const override;
        juce::String getText(float normalisedValue, int maximumStringLength) const override;
        float getValueForText(const juce::String& text) const override;
        const juce::NormalisableRange<float>& getNormalisableRange() const override { return range; }
        int getNumSteps() const override { return getDefaultNumParameterSteps(); }
        bool isDiscrete() const override { return false; }

        [[nodiscard]] double plain() const noexcept;
        // Not for the audio thread: sets the value and tells the host.
        void setPlain(double value);

    private:
        [[nodiscard]] float normalisedFor(double plainValue) const noexcept;
        [[nodiscard]] double plainFor(float normalisedValue) const noexcept;

        const double minimum;
        const double maximum;
        const float defaultValue;
        const int decimals;
        juce::NormalisableRange<float> range;
        std::atomic<float> normalised;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(LinearParameter)
    };
}
