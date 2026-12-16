#include "common/Style.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <random>

namespace spool::common::ui
{
    namespace
    {
        // A JUCE height is the font's ascent plus descent, about 1.2 em for both families, so a tracking in em is this
        // fraction of it.
        constexpr float kEmPerHeight = 1.0f / 1.21f;

        constexpr int kGrainTile = 256;
        constexpr float kGrainOpacity = 0.08f;

        struct Resources
        {
            std::array<juce::Typeface::Ptr, 4> faces;
            juce::Image grain;
        };

        int uses = 0;
        Resources* resources = nullptr;

        juce::Typeface::Ptr load(const FontFiles::File& file)
        {
            if (file.data == nullptr || file.size <= 0)
                return nullptr;
            return juce::Typeface::createSystemTypefaceFor(file.data, static_cast<std::size_t>(file.size));
        }

        // The site animates its grain; the plugin keeps a still one, so it costs no repaints. A fixed seed: every window
        // and every snapshot has the same grain.
        juce::Image makeGrain()
        {
            juce::Image image(juce::Image::ARGB, kGrainTile, kGrainTile, true, juce::SoftwareImageType{});
            std::minstd_rand random(0x5b001u);
            std::uniform_real_distribution<float> unit(0.0f, 1.0f);
            const juce::Image::BitmapData pixels(image, juce::Image::BitmapData::writeOnly);
            for (int y = 0; y < kGrainTile; ++y)
                for (int x = 0; x < kGrainTile; ++x)
                {
                    const float r = unit(random);
                    if (r > 0.22f)
                        continue;  // most pixels clear: fine specks
                    const bool bright = unit(random) < 0.55f;
                    const float alpha = 0.35f + 0.65f * unit(random);
                    pixels.setPixelColour(x, y, (bright ? tokens::light : juce::Colours::black).withAlpha(alpha));
                }
            return image;
        }

        int indexOf(Face face) noexcept
        {
            switch (face)
            {
            case Face::Regular: return 0;
            case Face::Medium: return 1;
            case Face::SemiBold: return 2;
            case Face::Display: return 3;
            }
            return 0;
        }

        // "nice" steps: 1, 2, 2.5 and 5 times a power of ten.
        double niceStep(double raw, double& minorDivisions)
        {
            const double magnitude = std::pow(10.0, std::floor(std::log10(raw)));
            for (const double m : {1.0, 2.0, 2.5, 5.0, 10.0})
                if (m * magnitude >= raw * 0.999)
                {
                    minorDivisions = m == 2.0 ? 4.0 : 5.0;
                    return m * magnitude;
                }
            minorDivisions = 5.0;
            return 10.0 * magnitude;
        }
    }

    // ---- type ----

    StyleUse::StyleUse(const FontFiles& files)
    {
        if (uses++ > 0)
            return;
        resources = new Resources();
        resources->faces[0] = load(files.interRegular);
        resources->faces[1] = load(files.interMedium);
        resources->faces[2] = load(files.interSemiBold);
        resources->faces[3] = load(files.instrumentSansBold);
        resources->grain = makeGrain();
    }

    StyleUse::~StyleUse()
    {
        if (--uses > 0)
            return;
        delete resources;
        resources = nullptr;
    }

    bool embeddedFaces()
    {
        return resources != nullptr && resources->faces[0] != nullptr && resources->faces[3] != nullptr;
    }

    juce::Font styleFont(Face face, float height, float trackingEm, bool tabular)
    {
        juce::FontOptions options;
        if (resources != nullptr && resources->faces[static_cast<std::size_t>(indexOf(face))] != nullptr)
        {
            options = juce::FontOptions(resources->faces[static_cast<std::size_t>(indexOf(face))]).withHeight(height);
        }
        else
        {
            // deck-style.md: without the files, the system's Segoe UI at the same weights.
           #if JUCE_WINDOWS
            switch (face)
            {
            case Face::Regular:
            case Face::Medium: options = juce::FontOptions("Segoe UI", height, juce::Font::plain); break;
            case Face::SemiBold: options = juce::FontOptions("Segoe UI Semibold", height, juce::Font::plain); break;
            case Face::Display: options = juce::FontOptions("Segoe UI", height, juce::Font::bold); break;
            }
           #else
            // macOS has no Segoe UI: the system's sans serif, bold for the semibold and display faces.
            const juce::String sans = juce::Font::getDefaultSansSerifFontName();
            switch (face)
            {
            case Face::Regular:
            case Face::Medium: options = juce::FontOptions(sans, height, juce::Font::plain); break;
            case Face::SemiBold:
            case Face::Display: options = juce::FontOptions(sans, height, juce::Font::bold); break;
            }
           #endif
        }
        if (trackingEm != 0.0f)
            options = options.withKerningFactor(trackingEm * kEmPerHeight);
        if (tabular)
            options = options.withFeatureEnabled("tnum");
        return juce::Font(options);
    }

    juce::Font headingFont(float height)
    {
        return styleFont(Face::SemiBold, height, 0.12f);
    }

    // ---- drawing ----

    void drawGround(juce::Graphics& g, juce::Rectangle<int> area)
    {
        const auto a = area.toFloat();
        g.setColour(tokens::night);
        g.fillRect(a);
        // Two lights, out of focus: soft radial falls with a middle stop, never a hard edge.
        const auto light = [&g, &a](juce::Point<float> centre, float radius, float alpha) {
            juce::ColourGradient gradient(tokens::light.withAlpha(alpha), centre, tokens::light.withAlpha(0.0f),
                                          centre.translated(radius, 0.0f), true);
            gradient.addColour(0.45, tokens::light.withAlpha(alpha * 0.45f));
            gradient.addColour(0.75, tokens::light.withAlpha(alpha * 0.12f));
            g.setGradientFill(gradient);
            g.fillRect(a);
        };
        light({a.getX() + a.getWidth() * 0.16f, a.getY() + a.getHeight() * 0.06f}, a.getWidth() * 0.62f, 0.065f);
        light({a.getX() + a.getWidth() * 0.88f, a.getY() + a.getHeight() * 0.92f}, a.getWidth() * 0.48f, 0.045f);
    }

    void drawGrain(juce::Graphics& g, juce::Rectangle<int> area)
    {
        if (resources == nullptr || !resources->grain.isValid())
            return;
        g.setTiledImageFill(resources->grain, 0, 0, kGrainOpacity);
        g.fillRect(area);
    }

    void drawWashPanel(juce::Graphics& g, juce::Rectangle<float> area)
    {
        g.setColour(tokens::wash);
        g.fillRoundedRectangle(area, 12.0f);
    }

    juce::Colour drawPill(juce::Graphics& g, juce::Rectangle<float> area, PillState state, bool pressed)
    {
        const float radius = area.getHeight() * 0.5f;
        switch (state)
        {
        case PillState::Selected:
        case PillState::Armed:
        {
            // The site's shadow under a selected pill: 0 4 px 14 px, black at 30 %.
            juce::Path pill;
            pill.addRoundedRectangle(area, radius);
            juce::DropShadow(juce::Colours::black.withAlpha(0.30f), 14, {0, 4}).drawForPath(g, pill);
            const juce::Colour fill = state == PillState::Selected ? tokens::light : tokens::silver;
            g.setColour(pressed ? fill.darker(0.18f) : fill);
            g.fillPath(pill);
            return tokens::night;
        }
        case PillState::Hovered:
            g.setColour(pressed ? tokens::wash.withMultipliedAlpha(2.0f) : tokens::wash.withMultipliedAlpha(0.6f));
            g.fillRoundedRectangle(area, radius);
            g.setColour(tokens::lineStrong);
            g.drawRoundedRectangle(area.reduced(0.5f), radius - 0.5f, 1.0f);
            return tokens::light;
        case PillState::Disabled:
            g.setColour(tokens::line.withMultipliedAlpha(0.5f));
            g.drawRoundedRectangle(area.reduced(0.5f), radius - 0.5f, 1.0f);
            return tokens::slate;
        case PillState::Unselected:
            break;
        }
        if (pressed)
        {
            g.setColour(tokens::wash.withMultipliedAlpha(2.0f));
            g.fillRoundedRectangle(area, radius);
        }
        g.setColour(tokens::line);
        g.drawRoundedRectangle(area.reduced(0.5f), radius - 0.5f, 1.0f);
        return tokens::steel;
    }

    void drawSilverSquare(juce::Graphics& g, juce::Point<float> centre, float size, juce::Colour colour)
    {
        g.setColour(colour);
        g.fillRect(juce::Rectangle<float>(size, size).withCentre(centre));
    }

    float drawWordmark(juce::Graphics& g, juce::Point<float> baselineLeft, float height)
    {
        const juce::Font font = styleFont(Face::Display, height, -0.05f);
        g.setFont(font);
        g.setColour(tokens::light);
        const juce::String word("spool");
        g.drawSingleLineText(word, juce::roundToInt(baselineLeft.x), juce::roundToInt(baselineLeft.y));
        const float wordWidth = juce::GlyphArrangement::getStringWidth(font, word);
        // The full stop: a silver square on the baseline, the size of the font's own stop.
        const float square = std::max(3.0f, height * 0.17f);
        const float x = baselineLeft.x + wordWidth + height * 0.06f;
        g.setColour(tokens::silver);
        g.fillRect(juce::Rectangle<float>(x, baselineLeft.y - square, square, square));
        return wordWidth + height * 0.06f + square;
    }

    float wordmarkWidth(float height)
    {
        const juce::Font font = styleFont(Face::Display, height, -0.05f);
        return juce::GlyphArrangement::getStringWidth(font, "spool") + height * 0.06f + std::max(3.0f, height * 0.17f);
    }

    void drawHeading(juce::Graphics& g, const juce::String& text, juce::Rectangle<float> area, juce::Justification justification)
    {
        g.setFont(headingFont(std::min(12.0f, area.getHeight())));
        g.setColour(tokens::slate);
        g.drawText(text.toUpperCase(), area, justification, false);
    }

    std::vector<RulerTick> rulerTicks(double low, double high, int wantMajors, const std::function<juce::String(double)>& label)
    {
        std::vector<RulerTick> ticks;
        if (!(high > low) || wantMajors < 1)
            return ticks;
        double minorDivisions = 5.0;
        const double step = niceStep((high - low) / wantMajors, minorDivisions);
        const double minor = step / minorDivisions;
        const double eps = step * 1e-6;
        const auto onMajor = [&](double v) { return std::abs(v / step - std::round(v / step)) * step < eps; };
        for (double v = std::ceil((low - eps) / minor) * minor; v <= high + eps; v += minor)
        {
            const double value = std::abs(v) < eps ? 0.0 : v;
            const bool major = onMajor(value);
            ticks.push_back({value, major, major && label ? label(value) : juce::String()});
        }
        // The range's ends are labelled too, unless a major label already sits close by.
        for (const double end : {low, high})
        {
            const bool near = std::any_of(ticks.begin(), ticks.end(), [&](const RulerTick& t) {
                return t.major && std::abs(t.value - end) < step * 0.45;
            });
            if (!near)
                ticks.push_back({end, true, label ? label(end) : juce::String()});
            else
                for (auto& t : ticks)
                    if (std::abs(t.value - end) < eps)
                        t.major = true;
        }
        std::sort(ticks.begin(), ticks.end(), [](const RulerTick& a, const RulerTick& b) { return a.value < b.value; });
        return ticks;
    }

    void drawRuler(juce::Graphics& g, float x0, float x1, float lineY, double low, double high,
                   const std::vector<RulerTick>& ticks, float labelHeight, float labelsFrom, float labelsTo)
    {
        if (!(high > low) || !(x1 > x0))
            return;
        const auto xAt = [&](double v) { return x0 + static_cast<float>((v - low) / (high - low)) * (x1 - x0); };
        g.setColour(tokens::line);
        g.fillRect(juce::Rectangle<float>(x0, lineY, x1 - x0, 1.0f));
        const juce::Font labels = styleFont(Face::Medium, labelHeight, 0.02f, true);
        g.setFont(labels);
        for (const auto& t : ticks)
        {
            const float x = std::round(xAt(t.value));
            g.setColour(t.major ? tokens::lineStrong : tokens::line);
            g.fillRect(juce::Rectangle<float>(x, lineY, 1.0f, t.major ? 11.0f : 6.0f));
            if (t.major && t.label.isNotEmpty())
            {
                g.setColour(tokens::steel);
                const float width = juce::GlyphArrangement::getStringWidth(labels, t.label) + 6.0f;
                float left = std::clamp(x - width * 0.5f, x0 - width * 0.5f, x1 - width * 0.5f);
                // Between the limits, when there are any: the words themselves, which stand 3 px inside their box.
                if (labelsTo > labelsFrom)
                    left = std::clamp(left, labelsFrom - 3.0f, std::max(labelsFrom - 3.0f, labelsTo - width + 3.0f));
                g.drawText(t.label, juce::Rectangle<float>(left, lineY + 19.0f - labelHeight * 0.5f, width, labelHeight),
                           juce::Justification::centred, false);
            }
        }
    }
}
