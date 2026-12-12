#pragma once

#include "common/Style.h"

#include <juce_core/juce_core.h>

// The Deck's part of its look (docs/design/deck-style.md; PLAN T3.07): the font files it embeds. Inter 400, 500, 600
// and Instrument Sans 700, with their SIL Open Font Licences, are binary data of the plugin (plugins/deck/fonts,
// added by plugins/deck/CMakeLists.txt). A build without the files has none, and the window draws in Segoe UI.
namespace spool::deck::style
{
    // The embedded faces; any that is missing is empty (common::ui::StyleUse then uses Segoe UI for it).
    [[nodiscard]] common::ui::FontFiles fontFiles();
    // Whether this build embeds the four faces.
    [[nodiscard]] bool fontsEmbedded();
    // The fonts' licences as embedded beside them (the OFL asks that the licence travel with the fonts).
    [[nodiscard]] juce::String fontLicences();
}
