#include "DeckStyle.h"

#if SPOOL_DECK_FONTS
 #include "SpoolDeckFonts.h"
#endif

namespace spool::deck::style
{
    namespace
    {
        common::ui::FontFiles::File resource(const char* name)
        {
           #if SPOOL_DECK_FONTS
            int size = 0;
            if (const char* data = SpoolDeckFonts::getNamedResource(name, size); data != nullptr && size > 0)
                return {data, size};
           #else
            juce::ignoreUnused(name);
           #endif
            return {};
        }
    }

    common::ui::FontFiles fontFiles()
    {
        // juce_add_binary_data names each file without its dashes: Inter-Regular.ttf is InterRegular_ttf.
        common::ui::FontFiles files;
        files.interRegular = resource("InterRegular_ttf");
        files.interMedium = resource("InterMedium_ttf");
        files.interSemiBold = resource("InterSemiBold_ttf");
        files.instrumentSansBold = resource("InstrumentSansBold_ttf");
        return files;
    }

    bool fontsEmbedded()
    {
        const auto files = fontFiles();
        return files.interRegular.data != nullptr && files.interMedium.data != nullptr && files.interSemiBold.data != nullptr
               && files.instrumentSansBold.data != nullptr;
    }

    juce::String fontLicences()
    {
        juce::String text;
        for (const char* name : {"InterOFL_txt", "InstrumentSansOFL_txt"})
            if (const auto file = resource(name); file.data != nullptr)
                text << juce::String::fromUTF8(static_cast<const char*>(file.data), file.size) << "\n";
        return text;
    }
}
