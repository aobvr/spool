#pragma once

#include "Session.h"

#include "common/Style.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <memory>

// The installer's window (docs/design/installer.md, "The window"): the Deck's ground, grain and type, the wordmark, the
// four steps on a ruler with the silver read head on the current one (it travels from INSTALL to DONE while the job
// runs), the screen's words, and pills at the bottom right. It draws the Session and calls its actions; nothing else.
namespace spool::installer
{
    // A pill (plugins/common/Style.h): the main one filled, the others outlined.
    class PillButton final : public juce::Button
    {
    public:
        explicit PillButton(bool main);
        void setMain(bool main);
        void paintButton(juce::Graphics& g, bool highlighted, bool down) override;

    private:
        bool isMain = false;
    };

    class InstallerView final : public juce::Component
    {
    public:
        static constexpr int kWidth = 640;
        static constexpr int kHeight = 420;

        explicit InstallerView(Session& session);
        ~InstallerView() override;

        void paint(juce::Graphics& g) override;
        void paintOverChildren(juce::Graphics& g) override;  // the grain, over the pills too
        void resized() override;

        // Re-reads the session: the buttons' words and the drawing.
        void update();

        std::function<void()> onClose;  // Cancel, Close and Done

        // For the tests: the visible buttons' words, and pressing one of them by its words.
        [[nodiscard]] juce::StringArray buttonTexts() const;
        bool press(const juce::String& text);

    private:
        struct Action
        {
            juce::String text;
            std::function<void()> run;
        };
        void setButton(PillButton& button, const Action& action);
        void chooseFolder();

        Session& session;
        common::ui::StyleUse style;
        PillButton main{true};
        PillButton second{false};
        PillButton left{false};
        PillButton change{false};
        std::function<void()> runMain, runSecond, runLeft;
        std::unique_ptr<juce::FileChooser> chooser;
    };

    // The fonts the Deck embeds (plugins/deck/fonts), for StyleUse.
    [[nodiscard]] common::ui::FontFiles installerFonts();
}
