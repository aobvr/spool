#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <vector>

// Spool's look, after the user's website aobvr.com (docs/design/deck-style.md, PLAN T3.07): "the ground is the night,
// the type the light, the full stop silver". The colour tokens, the two type families (Instrument Sans 700 for display,
// Inter 400/500/600 for everything else), and the drawing helpers every part of a window shares: the ground with its
// soft lights and still film grain, pills, the silver square, the ruler (the site's frequency axis) and the wordmark.
// The widgets (StripControls.h) and the Deck's window draw through these, so no part picks its own colours.
//
// Message thread only.
namespace spool::common::ui
{
    // ---- colour (deck-style.md, "Colour") ----

    namespace tokens
    {
        inline const juce::Colour night{0xff161b1e};   // the ground; text on light fills
        inline const juce::Colour light{0xffececea};   // main text and values; a selected button's fill
        inline const juce::Colour silver{0xffc0c2bd};  // the accent: the full stop, the read head, the thumb, armed states
        inline const juce::Colour steel{0xff9d9f9b};   // secondary text: labels, units, unselected buttons
        inline const juce::Colour slate{0xff5d6060};   // quiet text: section headings, disabled text, placeholders
        inline const juce::Colour red{0xffd9705e};     // real problems only: the standing warning, PRINT INCOMPLETE
        inline const juce::Colour line = light.withAlpha(0.28f);        // hairlines, outlines, minor ticks
        inline const juce::Colour lineStrong = light.withAlpha(0.60f);  // major ticks, hovered outlines
        inline const juce::Colour wash = light.withAlpha(0.06f);        // fields, group panels, the banked ring
        // An opaque surface for what sits over the window (a question, a menu, a tooltip): the night with a wash.
        inline const juce::Colour raised = night.overlaidWith(light.withAlpha(0.07f));
    }

    // ---- type (deck-style.md, "Type") ----

    // The font files a plugin embeds (binary data). A face whose data is missing falls back to Segoe UI at the same
    // weight, so a build without the files still draws.
    struct FontFiles
    {
        struct File
        {
            const void* data = nullptr;
            int size = 0;
        };
        File interRegular;         // Inter 400
        File interMedium;          // Inter 500
        File interSemiBold;        // Inter 600
        File instrumentSansBold;   // Instrument Sans 700
    };

    // The faces and the film grain, loaded while any window uses them: the first Use loads them, the last one lets them
    // go, so nothing of JUCE outlives JUCE (a plugin module's statics are destroyed after JUCE has shut down).
    class StyleUse
    {
    public:
        explicit StyleUse(const FontFiles& files);
        ~StyleUse();
        StyleUse(const StyleUse&) = delete;
        StyleUse& operator=(const StyleUse&) = delete;
    };

    enum class Face
    {
        Regular,   // Inter 400: notes, lines
        Medium,    // Inter 500: values, units, axis labels
        SemiBold,  // Inter 600: labels, buttons, section headings
        Display,   // Instrument Sans 700: the wordmark, the status line, the main readouts
    };

    // A font of the style. trackingEm is the extra space between letters as a fraction of the size (-0.03 for display
    // headings, +0.12 for section headings); tabular asks for the font's tabular figures, so changing numbers do not
    // jitter. Heights are JUCE heights (ascent plus descent).
    [[nodiscard]] juce::Font styleFont(Face face, float height, float trackingEm = 0.0f, bool tabular = false);
    // Whether the embedded faces are in use (false: Segoe UI).
    [[nodiscard]] bool embeddedFaces();

    // ---- drawing helpers ----

    // The window's ground: night, with one or two very large, very soft radial lights in it.
    void drawGround(juce::Graphics& g, juce::Rectangle<int> area);
    // The still film grain over everything: a 256 px tile of fine specks made once (not a file), at low opacity.
    void drawGrain(juce::Graphics& g, juce::Rectangle<int> area);
    // A group's panel: a wash with a 12 px radius, no border.
    void drawWashPanel(juce::Graphics& g, juce::Rectangle<float> area);

    enum class PillState
    {
        Unselected,  // no fill, a line outline, steel text
        Hovered,     // the outline strong, the text light
        Selected,    // a light fill with a soft shadow, night text
        Armed,       // a silver fill, night text (an armed or held state)
        Disabled,
    };
    // A pill (corner radius = height / 2) and the colour its text takes.
    juce::Colour drawPill(juce::Graphics& g, juce::Rectangle<float> area, PillState state, bool pressed);

    // The silver square: the wordmark's full stop, the speed fader's thumb and the read head.
    void drawSilverSquare(juce::Graphics& g, juce::Point<float> centre, float size, juce::Colour colour = tokens::silver);

    // "spool." in Instrument Sans 700, lower case, tracking -0.05 em, light, the full stop a silver square on the
    // baseline. Returns the width it took.
    float drawWordmark(juce::Graphics& g, juce::Point<float> baselineLeft, float height);
    [[nodiscard]] float wordmarkWidth(float height);

    // A section heading: upper case, Inter 600, tracking +0.12 em, slate.
    void drawHeading(juce::Graphics& g, const juce::String& text, juce::Rectangle<float> area,
                     juce::Justification justification = juce::Justification::centredLeft);
    [[nodiscard]] juce::Font headingFont(float height = 12.0f);

    // The axis motif (deck-style.md): a 1 px line, minor ticks 6 px at the line colour, major ticks 11 px at line
    // strong, and steel labels 19 px below the line.
    struct RulerTick
    {
        double value = 0.0;
        bool major = false;
        juce::String label;  // majors only
    };
    // Ticks for a span: majors on a "nice" step giving about `wantMajors` of them, minors between; labels made by
    // `label` (for example "+5" or "20 s").
    [[nodiscard]] std::vector<RulerTick> rulerTicks(double low, double high, int wantMajors,
                                                    const std::function<juce::String(double)>& label);
    // Draws the ruler with its line at `lineY` from x0 to x1 for values low .. high; the labels' centre is 19 px below.
    // A label is centred under its tick. With labelsFrom < labelsTo its words are kept between the two as well: on a
    // ruler whose line ends close to them, the first label then starts at labelsFrom and the last ends at labelsTo.
    void drawRuler(juce::Graphics& g, float x0, float x1, float lineY, double low, double high,
                   const std::vector<RulerTick>& ticks, float labelHeight = 12.0f, float labelsFrom = 0.0f,
                   float labelsTo = 0.0f);
}
