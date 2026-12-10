#include "Parameters.h"

#include "spool_core/Taper.h"
#include "spool_core/Units.h"

#include <algorithm>
#include <cmath>

namespace spool::deck
{
    namespace
    {
        constexpr double kRange = taper::kRangeCents;

        double sanitise(double cents) noexcept
        {
            return std::isnan(cents) ? 0.0 : std::clamp(cents, -kRange, kRange);
        }

        // The taper as JUCE's range conversions, so a host or a slider that converts through the range agrees with
        // the parameter's own text.
        juce::NormalisableRange<float> makeRange()
        {
            return juce::NormalisableRange<float>(
                static_cast<float>(-kRange), static_cast<float>(kRange),
                [](float, float, float x) { return static_cast<float>(taper::centsFromNormalised(x)); },
                [](float, float, float cents) { return static_cast<float>(taper::normalisedFromCents(cents)); },
                [](float, float, float cents) { return static_cast<float>(sanitise(cents)); });
        }
    }

    SpeedParameter::SpeedParameter()
        : RangedAudioParameter(juce::ParameterID{"amount", 1}, "Speed",
                               juce::AudioProcessorParameterWithIDAttributes().withLabel("c")),
          range(makeRange())
    {
    }

    float SpeedParameter::getValue() const
    {
        return normalised.load(std::memory_order_relaxed);
    }

    void SpeedParameter::setValue(float newValue)
    {
        const float x = std::isnan(newValue) ? 0.5f : std::clamp(newValue, 0.0f, 1.0f);
        normalised.store(x, std::memory_order_relaxed);
    }

    float SpeedParameter::getDefaultValue() const
    {
        return normalisedFor(0.0);
    }

    juce::String SpeedParameter::getText(float normalisedValue, int maximumStringLength) const
    {
        const juce::String text(units::formatCents(centsFor(normalisedValue)));
        return maximumStringLength > 0 ? text.substring(0, maximumStringLength) : text;
    }

    float SpeedParameter::getValueForText(const juce::String& text) const
    {
        const juce::String t = text.trim().toLowerCase();
        const double number = t.getDoubleValue();
        double cents = number;
        if (t.endsWithChar('%'))
            cents = units::centsFromRatio(1.0 + number / 100.0);
        else if (t.endsWith("st") || t.contains("semi"))
            cents = number * 100.0;
        return normalisedFor(sanitise(cents));
    }

    double SpeedParameter::cents() const noexcept
    {
        const float x = normalised.load(std::memory_order_relaxed);
        const double t = typed.load(std::memory_order_relaxed);
        if (!std::isnan(t) && normalisedFor(t) == x)
            return t;
        return centsFor(x);
    }

    void SpeedParameter::setCents(double cents)
    {
        const double c = sanitise(cents);
        typed.store(c, std::memory_order_relaxed);
        setValueNotifyingHost(normalisedFor(c));
    }

    bool SpeedParameter::holdsTypedValue() const noexcept
    {
        const double t = typed.load(std::memory_order_relaxed);
        return !std::isnan(t) && normalisedFor(t) == normalised.load(std::memory_order_relaxed);
    }

    float SpeedParameter::normalisedFor(double cents) noexcept
    {
        return static_cast<float>(taper::normalisedFromCents(sanitise(cents)));
    }

    double SpeedParameter::centsFor(float normalisedValue) noexcept
    {
        return taper::centsFromNormalised(static_cast<double>(normalisedValue));
    }

    // ---- LinearParameter ----

    LinearParameter::LinearParameter(const juce::ParameterID& id, const juce::String& name, double minimumIn,
                                     double maximumIn, double defaultPlain, int decimalsIn)
        : RangedAudioParameter(id, name),
          minimum(minimumIn),
          maximum(maximumIn),
          defaultValue(static_cast<float>((defaultPlain - minimumIn) / (maximumIn - minimumIn))),
          decimals(decimalsIn),
          range(static_cast<float>(minimumIn), static_cast<float>(maximumIn)),
          normalised(defaultValue)
    {
    }

    float LinearParameter::getValue() const
    {
        return normalised.load(std::memory_order_relaxed);
    }

    void LinearParameter::setValue(float newValue)
    {
        const float x = std::isnan(newValue) ? defaultValue : std::clamp(newValue, 0.0f, 1.0f);
        normalised.store(x, std::memory_order_relaxed);
    }

    float LinearParameter::getDefaultValue() const
    {
        return defaultValue;
    }

    juce::String LinearParameter::getText(float normalisedValue, int maximumStringLength) const
    {
        const juce::String text(units::formatFixed(plainFor(normalisedValue), decimals, minimum < 0.0));
        return maximumStringLength > 0 ? text.substring(0, maximumStringLength) : text;
    }

    float LinearParameter::getValueForText(const juce::String& text) const
    {
        return normalisedFor(text.trim().getDoubleValue());
    }

    double LinearParameter::plain() const noexcept
    {
        return plainFor(normalised.load(std::memory_order_relaxed));
    }

    void LinearParameter::setPlain(double value)
    {
        setValueNotifyingHost(normalisedFor(value));
    }

    float LinearParameter::normalisedFor(double plainValue) const noexcept
    {
        if (std::isnan(plainValue))
            return defaultValue;
        const double v = std::clamp(plainValue, minimum, maximum);
        return static_cast<float>((v - minimum) / (maximum - minimum));
    }

    double LinearParameter::plainFor(float normalisedValue) const noexcept
    {
        return minimum + (maximum - minimum) * static_cast<double>(normalisedValue);
    }
}
