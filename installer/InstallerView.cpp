#include "InstallerView.h"

#include "SpoolDeckFonts.h"

#include <cmath>

namespace spool::installer
{
    using common::ui::Face;
    using common::ui::PillState;
    using common::ui::styleFont;
    namespace tokens = common::ui::tokens;

    common::ui::FontFiles installerFonts()
    {
        const auto resource = [](const char* name) -> common::ui::FontFiles::File {
            int size = 0;
            if (const char* data = SpoolDeckFonts::getNamedResource(name, size); data != nullptr && size > 0)
                return {data, size};
            return {};
        };
        // juce_add_binary_data names each file without its dashes: Inter-Regular.ttf is InterRegular_ttf.
        common::ui::FontFiles files;
        files.interRegular = resource("InterRegular_ttf");
        files.interMedium = resource("InterMedium_ttf");
        files.interSemiBold = resource("InterSemiBold_ttf");
        files.instrumentSansBold = resource("InstrumentSansBold_ttf");
        return files;
    }

    namespace
    {
        constexpr float kMargin = 36.0f;
        constexpr float kRulerY = 100.0f;
        constexpr float kTitleY = 146.0f;
        constexpr float kBodyY = 192.0f;
        constexpr float kButtonHeight = 32.0f;
        constexpr float kButtonsY = static_cast<float>(InstallerView::kHeight) - kMargin - kButtonHeight;
        constexpr float kPanelY = 214.0f;
        constexpr float kPanelHeight = 50.0f;
        constexpr float kChangeWidth = 104.0f;

        float textWidth()
        {
            return static_cast<float>(InstallerView::kWidth) - 2.0f * kMargin;
        }

        // A wrapped paragraph from (x, y); returns its height.
        float paragraph(juce::Graphics& g, const juce::String& text, const juce::Font& font, juce::Colour colour, float x,
                        float y, float width)
        {
            if (text.isEmpty())
                return 0.0f;
            juce::AttributedString words;
            words.setText(text);
            words.setFont(font);
            words.setColour(colour);
            words.setLineSpacing(4.0f);
            words.setJustification(juce::Justification::topLeft);
            words.setWordWrap(juce::AttributedString::byWord);
            juce::TextLayout layout;
            layout.createLayout(words, width);
            layout.draw(g, {x, y, width, layout.getHeight()});
            return layout.getHeight();
        }

        juce::Font bodyFont()
        {
            return styleFont(Face::Regular, 14.0f);
        }

        // The start of a path given way to an ellipsis, so the end (the folder's own name) stays.
        juce::String elideStart(const juce::String& text, const juce::Font& font, float width)
        {
            if (juce::GlyphArrangement::getStringWidth(font, text) <= width)
                return text;
            const juce::String dots = juce::String::fromUTF8("\xe2\x80\xa6");
            for (int cut = 1; cut < text.length(); ++cut)
            {
                const juce::String shorter = dots + text.substring(cut);
                if (juce::GlyphArrangement::getStringWidth(font, shorter) <= width)
                    return shorter;
            }
            return dots;
        }

        // "FL Studio" from "FL Studio (FL64.exe)".
        juce::String shortProgramName(const juce::String& program)
        {
            return program.upToFirstOccurrenceOf(" (", false, false);
        }

        // Whether version a (x.y.z) is later than b.
        bool newerThan(const juce::String& a, const juce::String& b)
        {
            const auto parts = [](const juce::String& v) { return juce::StringArray::fromTokens(v, ".", {}); };
            const juce::StringArray x = parts(a);
            const juce::StringArray y = parts(b);
            for (int i = 0; i < juce::jmax(x.size(), y.size()); ++i)
                if (x[i].getIntValue() != y[i].getIntValue())
                    return x[i].getIntValue() > y[i].getIntValue();
            return false;
        }

        juce::String installedSentence(const Session& session)
        {
            const Found& found = session.found();
            if (!found.anything())
                return {};
            const Product& product = session.product();
            const juce::String version = found.installedVersion();
            const juce::File where = found.record.has_value() ? found.record->folder : session.folder();
            if (version == product.version)
                return product.pluginName + " " + version + " is already installed in " + where.getFullPathName()
                       + ". Installing again puts in a fresh copy.";
            if (version != "?" && newerThan(version, product.version))
                return product.pluginName + " " + version + " is installed in " + where.getFullPathName()
                       + ", newer than this installer's " + product.version + ". Installing puts the older version back.";
            const juce::String what = version == "?" ? "An earlier " + product.pluginName : product.pluginName + " " + version;
            return what + " is installed in " + where.getFullPathName() + ". Installing replaces it with " + product.version
                   + "; your settings and prints stay.";
        }

        struct Steps
        {
            juce::StringArray labels;
            double head = 0.0;  // where the read head is, in steps
            int current = 0;    // the step whose label is lit: the one under way until it is done
        };

        Steps steps(const Session& session)
        {
            Steps result;
            const double progress = session.progress();
            if (session.job() == Job::Remove)
            {
                result.labels = {"REMOVE", "DONE"};
                switch (session.screen())
                {
                    case Screen::Working: result.head = progress; break;
                    case Screen::Removed: result.head = 1.0; result.current = 1; break;
                    case Screen::Welcome:
                    case Screen::Folder:
                    case Screen::Refused:
                    case Screen::Failed:
                    case Screen::Done:
                    case Screen::ConfirmRemove: result.head = 0.0; break;
                }
                return result;
            }
            result.labels = {"WELCOME", "FOLDER", "INSTALL", "DONE"};
            switch (session.screen())
            {
                case Screen::Welcome: result.head = 0.0; result.current = 0; break;
                case Screen::Folder: result.head = 1.0; result.current = 1; break;
                case Screen::Working: result.head = 2.0 + progress; result.current = 2; break;
                case Screen::Done: result.head = 3.0; result.current = 3; break;
                case Screen::Refused:
                case Screen::Failed:
                case Screen::ConfirmRemove:
                case Screen::Removed: result.head = 2.0; result.current = 2; break;
            }
            return result;
        }

        void drawSteps(juce::Graphics& g, const Steps& steps)
        {
            const float x0 = kMargin + 22.0f;
            const float x1 = static_cast<float>(InstallerView::kWidth) - kMargin - 22.0f;
            const double last = static_cast<double>(steps.labels.size() - 1);
            std::vector<common::ui::RulerTick> ticks;
            for (int i = 0; i <= static_cast<int>(last) * 4; ++i)
                ticks.push_back({i / 4.0, i % 4 == 0, {}});
            common::ui::drawRuler(g, x0, x1, kRulerY, 0.0, last, ticks);

            const auto xAt = [&](double v) { return x0 + static_cast<float>(v / last) * (x1 - x0); };
            const float head = xAt(juce::jlimit(0.0, last, steps.head));
            g.setColour(tokens::lineStrong);
            g.fillRect(juce::Rectangle<float>(x0, kRulerY, head - x0, 1.0f));

            const juce::Font labelFont = common::ui::headingFont(11.0f);
            g.setFont(labelFont);
            for (int i = 0; i < steps.labels.size(); ++i)
            {
                g.setColour(i == steps.current ? tokens::light : (i < steps.current ? tokens::steel : tokens::slate));
                const float width = juce::GlyphArrangement::getStringWidth(labelFont, steps.labels[i]) + 8.0f;
                g.drawText(steps.labels[i], juce::Rectangle<float>(xAt(i) - width * 0.5f, kRulerY + 14.0f, width, 12.0f),
                           juce::Justification::centred, false);
            }
            common::ui::drawSilverSquare(g, {head + 0.5f, kRulerY + 0.5f}, 10.0f);
        }

        void drawTitle(juce::Graphics& g, const juce::String& title)
        {
            g.setFont(styleFont(Face::Display, 28.0f, -0.03f));
            g.setColour(tokens::light);
            g.drawText(title, juce::Rectangle<float>(kMargin, kTitleY, textWidth(), 34.0f), juce::Justification::centredLeft,
                       true);
        }
    }

    // ---- the pill ----

    PillButton::PillButton(bool main) : juce::Button({}), isMain(main)
    {
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
    }

    void PillButton::setMain(bool main)
    {
        isMain = main;
        repaint();
    }

    void PillButton::paintButton(juce::Graphics& g, bool highlighted, bool down)
    {
        const PillState state = !isEnabled() ? PillState::Disabled
                                : isMain     ? PillState::Selected
                                : highlighted ? PillState::Hovered
                                              : PillState::Unselected;
        const auto area = getLocalBounds().toFloat().reduced(1.0f, 2.0f);
        const juce::Colour ink = common::ui::drawPill(g, area, state, down);
        g.setColour(ink);
        g.setFont(styleFont(Face::SemiBold, 13.0f));
        g.drawText(getButtonText(), area, juce::Justification::centred, false);
    }

    // ---- the window ----

    InstallerView::InstallerView(Session& s) : session(s), style(installerFonts())
    {
        setOpaque(true);
        for (auto* button : {&main, &second, &left, &change})
            addChildComponent(button);
        main.onClick = [this] { if (runMain) runMain(); };
        second.onClick = [this] { if (runSecond) runSecond(); };
        left.onClick = [this] { if (runLeft) runLeft(); };
        change.setButtonText("Change...");
        change.onClick = [this] { chooseFolder(); };
        main.addShortcut(juce::KeyPress(juce::KeyPress::returnKey));
        setSize(kWidth, kHeight);
        update();
    }

    InstallerView::~InstallerView() = default;

    void InstallerView::setButton(PillButton& button, const Action& action)
    {
        button.setButtonText(action.text);
        button.setVisible(action.text.isNotEmpty());
        button.setEnabled(true);
        if (&button == &main)
            runMain = action.run;
        else if (&button == &second)
            runSecond = action.run;
        else if (&button == &left)
            runLeft = action.run;
    }

    void InstallerView::update()
    {
        const auto close = [this] { if (onClose) onClose(); };
        Action first;
        Action other;
        Action aside;
        bool mainEnabled = true;
        switch (session.screen())
        {
            case Screen::Welcome:
                first = {"Next", [this] { session.next(); }};
                other = {"Cancel", close};
                if (session.found().anything())
                    aside = {"Remove", [this] { session.askRemove(); }};
                break;
            case Screen::Folder:
                first = {"Install", [this] { session.install(); }};
                other = {"Back", [this] { session.back(); }};
                mainEnabled = session.folderWritable() || session.folderNeedsPermission();
                break;
            case Screen::Working: break;
            case Screen::Refused:
                first = {"Try again", [this] { session.tryAgain(); }};
                other = {"Cancel", close};
                break;
            case Screen::Failed:
                first = {"Close", close};
                aside = {"Show log", [this] { session.revealLog(); }};
                break;
            case Screen::Done:
                first = {"Done", close};
                other = {"Show folder", [this] { session.revealFolder(); }};
                break;
            case Screen::ConfirmRemove:
                if (session.found().anything())
                    first = {"Remove", [this] { session.remove(); }};
                else
                    first = {"Close", close};
                other = session.startedToRemove() ? Action{"Cancel", close} : Action{"Back", [this] { session.cancelRemove(); }};
                break;
            case Screen::Removed:
                first = {"Done", close};
                break;
        }
        setButton(main, first);
        setButton(second, other);
        setButton(left, aside);
        main.setEnabled(mainEnabled);
        change.setVisible(session.screen() == Screen::Folder);
        resized();
        repaint();
    }

    void InstallerView::resized()
    {
        const float mainWidth = 124.0f;
        const float secondWidth = 116.0f;
        const float right = static_cast<float>(kWidth) - kMargin;
        main.setBounds(juce::Rectangle<float>(right - mainWidth, kButtonsY, mainWidth, kButtonHeight).toNearestInt());
        second.setBounds(juce::Rectangle<float>(right - mainWidth - 10.0f - secondWidth, kButtonsY, secondWidth, kButtonHeight)
                             .toNearestInt());
        left.setBounds(juce::Rectangle<float>(kMargin, kButtonsY, 116.0f, kButtonHeight).toNearestInt());
        change.setBounds(juce::Rectangle<float>(right - 10.0f - kChangeWidth, kPanelY + (kPanelHeight - 30.0f) * 0.5f,
                                                kChangeWidth, 30.0f)
                             .toNearestInt());
    }

    void InstallerView::paint(juce::Graphics& g)
    {
        const auto bounds = getLocalBounds();
        common::ui::drawGround(g, bounds);

        const Product& product = session.product();
        const bool removing = session.job() == Job::Remove;
        common::ui::drawWordmark(g, {kMargin, 58.0f}, 30.0f);
        g.setFont(common::ui::headingFont(11.0f));
        g.setColour(tokens::slate);
        g.drawText(juce::String(removing ? "UNINSTALL  " : "SETUP  ") + product.version,
                   juce::Rectangle<float>(kMargin, 40.0f, textWidth(), 14.0f), juce::Justification::centredRight, false);
        drawSteps(g, steps(session));

        const float x = kMargin;
        const float width = textWidth();
        float y = kBodyY;
        const auto say = [&](const juce::String& text, juce::Colour colour, float gapAfter = 10.0f) {
            if (text.isEmpty())
                return;
            y += paragraph(g, text, bodyFont(), colour, x, y, width) + gapAfter;
        };
        const Outcome& outcome = session.outcome();
        const juce::String folderPath = session.folder().getFullPathName();
        const juce::String installedIn =
            session.found().record.has_value() ? session.found().record->folder.getFullPathName() : folderPath;

        switch (session.screen())
        {
            case Screen::Welcome:
                drawTitle(g, "Install " + product.pluginName);
                say("Varispeed for FL Studio, like FL's resampling but live: the whole mix changes speed and pitch "
                    "together, and nothing has to be rendered first. This installs the "
                        + product.pluginName + " VST3 plug-in, version " + product.version + ".",
                    tokens::steel, 12.0f);
                say(installedSentence(session), tokens::light);
                break;

            case Screen::Folder:
            {
                drawTitle(g, "Where it goes");
                common::ui::drawHeading(g, "VST3 folder", {x, kPanelY - 20.0f, width, 12.0f});
                common::ui::drawWashPanel(g, {x, kPanelY, width, kPanelHeight});
                const juce::Font pathFont = styleFont(Face::Medium, 14.0f);
                g.setFont(pathFont);
                g.setColour(tokens::light);
                const float pathWidth = width - 32.0f - kChangeWidth - 10.0f;
                g.drawText(elideStart(folderPath, pathFont, pathWidth),
                           juce::Rectangle<float>(x + 16.0f, kPanelY, pathWidth, kPanelHeight), juce::Justification::centredLeft,
                           false);
                y = kPanelY + kPanelHeight + 14.0f;
                say(session.folderIsStandard()
                        ? juce::String("The standard VST3 folder, which FL Studio and Ableton Live search.")
                        : juce::String("FL Studio finds it here only if this folder is among its plug-in search folders "
                                       "(Options > Manage plugins)."),
                    tokens::steel, 6.0f);
                if (const juce::File from = session.movingFrom(); from != juce::File())
                    say("The copy in " + from.getFullPathName() + " is removed once the new one is in.", tokens::steel, 6.0f);
                if (session.permissionError().isNotEmpty())
                    say(session.permissionError() + " Choose a folder you can write to, or press Install to try again.",
                        tokens::red, 6.0f);
                else if (session.folderNeedsPermission())
                    say("Windows will ask for permission to write here.", tokens::steel, 6.0f);
                else if (!session.folderWritable())
                    say("This folder cannot be written to. Choose another.", tokens::red, 6.0f);
                break;
            }

            case Screen::Working:
            {
                drawTitle(g, removing ? "Removing " + product.pluginName
                                      : "Installing " + product.pluginName + " " + product.version);
                g.setFont(styleFont(Face::Display, 44.0f, -0.03f, true));
                g.setColour(tokens::light);
                g.drawText(juce::String(juce::roundToInt(session.progress() * 100.0)) + " %",
                           juce::Rectangle<float>(x, y, width, 50.0f), juce::Justification::centredLeft, false);
                y += 62.0f;
                g.setFont(styleFont(Face::Medium, 14.0f));
                g.drawText(session.stepText(), juce::Rectangle<float>(x, y, width, 20.0f), juce::Justification::centredLeft,
                           true);
                y += 24.0f;
                g.setFont(styleFont(Face::Regular, 13.0f));
                g.setColour(tokens::steel);
                g.drawText(session.stepDetail(), juce::Rectangle<float>(x, y, width, 18.0f), juce::Justification::centredLeft,
                           true);
                break;
            }

            case Screen::Refused:
                drawTitle(g, outcome.programs.size() == 1 ? "Close " + shortProgramName(outcome.programs[0]) + " first"
                                                          : juce::String("Close the programs using it first"));
                say(outcome.message, tokens::red, 12.0f);
                say("Close " + juce::String(outcome.programs.size() == 1 ? "it" : "them") + ", or take " + product.pluginName
                        + " out of the open project, then press Try again.",
                    tokens::steel);
                break;

            case Screen::Failed:
                drawTitle(g, removing ? product.pluginName + " was not removed" : juce::String("The install did not finish"));
                say(outcome.message, tokens::red, 12.0f);
                say("The installer's log is " + session.logFile().getFullPathName() + ".", tokens::steel);
                break;

            case Screen::Done:
                drawTitle(g, product.pluginName + " " + product.version + " is installed");
                say("In FL Studio: Options > Manage plugins > Find installed plugins, then star " + product.pluginName
                        + ". It is listed among the effects. In Ableton Live: rescan in the Plug-Ins settings.",
                    tokens::light, 12.0f);
                say("In " + folderPath, tokens::steel, 8.0f);
                for (const auto& caution : outcome.cautions)
                    say(caution, tokens::steel, 4.0f);
                break;

            case Screen::ConfirmRemove:
                drawTitle(g, "Remove " + product.pluginName);
                if (session.found().anything())
                {
                    const juce::String version = session.found().installedVersion();
                    say("This deletes " + product.pluginName + (version == "?" ? juce::String() : " " + version) + " from "
                            + installedIn
                           #if JUCE_WINDOWS
                            + " and takes it off Settings > Apps"
                           #endif
                            + ". Your settings, logs and prints stay.",
                        tokens::light, 12.0f);
                }
                else
                    say("No " + product.pluginName + " is installed in " + folderPath + ".", tokens::light, 12.0f);
                if (session.permissionError().isNotEmpty())
                    say(session.permissionError() + " Press Remove to ask again.", tokens::red);
                break;

            case Screen::Removed:
                drawTitle(g, product.pluginName + " is removed");
                say(outcome.message, tokens::light, 12.0f);
                say("Your settings and prints are still on this computer; delete them by hand if you no longer want them.",
                    tokens::steel, 8.0f);
                for (const auto& caution : outcome.cautions)
                    say(caution, tokens::steel, 4.0f);
                break;
        }
    }

    void InstallerView::paintOverChildren(juce::Graphics& g)
    {
        common::ui::drawGrain(g, getLocalBounds());
    }

    void InstallerView::chooseFolder()
    {
        const juce::File start = session.folder().isDirectory() ? session.folder() : session.folder().getParentDirectory();
        chooser = std::make_unique<juce::FileChooser>("Choose the folder for " + session.product().pluginName, start,
                                                      juce::String(), true);
        chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                             [this](const juce::FileChooser& picked) {
                                 const juce::File folder = picked.getResult();
                                 if (folder != juce::File())
                                     session.chooseFolder(folder);
                             });
    }

    juce::StringArray InstallerView::buttonTexts() const
    {
        juce::StringArray texts;
        for (const auto* button : {&left, &second, &main, &change})
            if (button->isVisible())
                texts.add(button->getButtonText() + (button->isEnabled() ? "" : " (off)"));
        return texts;
    }

    bool InstallerView::press(const juce::String& text)
    {
        for (auto* button : {&main, &second, &left, &change})
            if (button->isVisible() && button->isEnabled() && button->getButtonText() == text)
            {
                if (button->onClick)
                    button->onClick();
                return true;
            }
        return false;
    }
}
