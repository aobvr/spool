// The installer's window (installer/InstallerView.h, Session.h; docs/design/installer.md, "The window"), label
// "installer": the screens in the order a person meets them, driven by pressing the window's own pills, with a System of
// the tests' own (temporary folders, a record file, no elevation). Every screen is drawn offscreen to
// <build>/snapshots/installer-<screen>.png, for a look without running the installer.

#include "InstallerView.h"
#include "Session.h"
#include "installer_test_support.h"

#include <catch2/catch_test_macros.hpp>

using namespace spool::installer;
using namespace spool::installer::test;

namespace
{
    class TestSystem final : public System
    {
    public:
        explicit TestSystem(juce::File r) : root(std::move(r)) {}

        juce::File root;
        bool writable = true;
        bool permission = false;           // the folder needs elevation
        bool permissionGranted = false;    // the restart with it starts
        juce::StringArray restartArguments;
        juce::StringArray loaded;          // the programs the loaded check names, once
        std::function<bool(const juce::String&)> allowStep;
        juce::File revealed;

        juce::File recordFile() const { return root.getChildFile("record.json"); }

        std::optional<InstallRecord> recordedInstall() override { return fileRecordStore(recordFile())->read(); }
        juce::File defaultFolder() override
        {
            const auto record = recordedInstall();
            return record.has_value() ? record->folder : root.getChildFile("Common Files/VST3/Spool");
        }
        bool isStandardFolder(const juce::File& folder) override
        {
            return folder.isAChildOf(root.getChildFile("Common Files/VST3"));
        }
        bool canWrite(const juce::File&) override { return writable; }
        bool needsPermission(const juce::File&, bool) override { return permission; }
        bool restartWithPermission(const juce::StringArray& arguments, juce::String& error) override
        {
            restartArguments = arguments;
            if (!permissionGranted)
                error = "Windows did not give permission.";
            return permissionGranted;
        }
        Target target(const juce::File& folder) override
        {
            Target target = targetFor(folder, recordFile());
            target.loadedBy = [this](const juce::Array<juce::File>&) {
                const juce::StringArray names = loaded;
                loaded.clear();
                return names;
            };
            target.allowStep = allowStep;
            return target;
        }
        void reveal(const juce::File& file) override { revealed = file; }
        juce::File logFile() override { return root.getChildFile("installer.log"); }
    };

    struct Window
    {
        explicit Window(const juce::String& name, Session::Options options = {})
            : root(freshFolder("window-" + name))
        {
            auto owned = std::make_unique<TestSystem>(root);
            system = owned.get();
            options.runInline = true;
            session = std::make_unique<Session>(Product::thisBuild(), buildPayload(), std::move(owned), options);
            view = std::make_unique<InstallerView>(*session);
            session->onChange = [this] { view->update(); };
            session->onQuit = [this] { quitAsked = true; };
            view->onClose = [this] { closed = true; };
        }

        // Draws the window at twice its size, as on a high-density screen.
        void snapshot(const juce::String& name)
        {
            const juce::Image image = view->createComponentSnapshot(view->getLocalBounds(), true, 2.0f);
            const juce::File file = juce::File(SPOOL_INSTALLER_SNAPSHOT_DIR).getChildFile("installer-" + name + ".png");
            REQUIRE(file.getParentDirectory().createDirectory());
            file.deleteFile();
            juce::FileOutputStream out(file);
            REQUIRE(out.openedOk());
            REQUIRE(juce::PNGImageFormat().writeImageToStream(image, out));
        }

        void press(const juce::String& text)
        {
            INFO("pressing " << text.toStdString() << " among " << view->buttonTexts().joinIntoString(", ").toStdString());
            REQUIRE(view->press(text));
        }

        juce::File root;
        TestSystem* system = nullptr;
        std::unique_ptr<Session> session;
        std::unique_ptr<InstallerView> view;
        bool quitAsked = false;
        bool closed = false;
    };
}

TEST_CASE("window: a first install goes Welcome, Folder, Install, Done", "[installer][window]")
{
    const juce::ScopedJuceInitialiser_GUI juce;
    Window window("first");
    CHECK(window.view->getWidth() == InstallerView::kWidth);
    CHECK(window.view->getHeight() == InstallerView::kHeight);

    CHECK(window.session->screen() == Screen::Welcome);
    CHECK(window.view->buttonTexts() == juce::StringArray{"Cancel", "Next"});  // nothing installed: no Remove
    window.snapshot("welcome");

    window.press("Next");
    CHECK(window.session->screen() == Screen::Folder);
    CHECK(window.view->buttonTexts() == juce::StringArray{"Back", "Install", "Change..."});
    CHECK(window.session->folderIsStandard());
    window.snapshot("folder");

    // The read head between INSTALL and DONE while the job runs: drawn from inside it, at the swap.
    window.system->allowStep = [&window](const juce::String& step) {
        if (step.startsWith("swap "))
        {
            CHECK(window.session->screen() == Screen::Working);
            CHECK(window.session->progress() > 0.85);
            CHECK(window.view->buttonTexts().isEmpty());
            window.snapshot("working");
        }
        return true;
    };
    window.press("Install");
    CHECK(window.session->screen() == Screen::Done);
    CHECK(window.view->buttonTexts() == juce::StringArray{"Show folder", "Done"});
    requireInstalled(*buildPayload(), window.session->folder());
    window.snapshot("done");

    window.press("Show folder");
    CHECK(window.system->revealed == window.session->folder());
    window.press("Done");
    CHECK(window.closed);
    CHECK(window.system->logFile().loadFileAsString().contains("is installed in"));
}

TEST_CASE("window: an update names the version installed, and Remove asks first", "[installer][window]")
{
    const juce::ScopedJuceInitialiser_GUI juce;
    const auto payload = buildPayload();
    Window window("update");
    const juce::File folder = window.session->folder();
    makeOldBundle(folder, payload->bundles()[0], "0.1.0");
    window.session->chooseFolder(folder);  // looks again
    CHECK(window.session->found().installedVersion() == "0.1.0");
    CHECK(window.view->buttonTexts() == juce::StringArray{"Remove", "Cancel", "Next"});
    window.snapshot("welcome-update");

    window.press("Remove");
    CHECK(window.session->screen() == Screen::ConfirmRemove);
    CHECK(window.view->buttonTexts() == juce::StringArray{"Back", "Remove"});
    window.snapshot("remove");
    window.press("Back");
    CHECK(window.session->screen() == Screen::Welcome);

    window.press("Remove");
    window.press("Remove");
    CHECK(window.session->screen() == Screen::Removed);
    CHECK(!folder.getChildFile(payload->bundles()[0]).exists());
    CHECK(window.view->buttonTexts() == juce::StringArray{"Done"});
    window.snapshot("removed");
}

TEST_CASE("window: refused while a program has it loaded, then Try again installs", "[installer][window]")
{
    const juce::ScopedJuceInitialiser_GUI juce;
    Window window("refused");
    makeOldBundle(window.session->folder(), buildPayload()->bundles()[0], "0.1.0");
    window.session->chooseFolder(window.session->folder());
    window.press("Next");
    window.system->loaded = {"FL Studio (FL64.exe)"};
    window.press("Install");
    CHECK(window.session->screen() == Screen::Refused);
    CHECK(window.session->outcome().programs == juce::StringArray{"FL Studio (FL64.exe)"});
    CHECK(window.view->buttonTexts() == juce::StringArray{"Cancel", "Try again"});
    window.snapshot("refused");

    window.press("Try again");
    CHECK(window.session->screen() == Screen::Done);
}

TEST_CASE("window: a failure says what failed and where the log is", "[installer][window]")
{
    const juce::ScopedJuceInitialiser_GUI juce;
    Window window("failed");
    window.press("Next");
    window.system->allowStep = [](const juce::String& step) { return !step.startsWith("verify "); };
    window.press("Install");
    CHECK(window.session->screen() == Screen::Failed);
    CHECK(window.view->buttonTexts() == juce::StringArray{"Show log", "Close"});
    window.snapshot("failed");
    window.press("Show log");
    CHECK(window.system->revealed == window.system->logFile());
}

TEST_CASE("window: a folder that needs permission says so, and a refusal of it is shown", "[installer][window]")
{
    const juce::ScopedJuceInitialiser_GUI juce;
    Window window("permission");
    window.system->permission = true;
    window.press("Next");
    window.snapshot("folder-permission");

    window.press("Install");
    CHECK(window.session->screen() == Screen::Folder);
    CHECK(window.session->permissionError() == "Windows did not give permission.");
    CHECK(window.system->restartArguments
          == juce::StringArray{"--dest", window.session->folder().getFullPathName(), "--install-now"});
    window.snapshot("folder-permission-refused");

    window.system->permissionGranted = true;
    window.press("Install");
    CHECK(window.quitAsked);  // the elevated installer carries on; this one goes
}

TEST_CASE("window: a folder that cannot be written turns Install off", "[installer][window]")
{
    const juce::ScopedJuceInitialiser_GUI juce;
    Window window("not-writable");
    window.system->writable = false;
    window.press("Next");
    window.session->chooseFolder(window.root.getChildFile("Elsewhere/Spool"));
    CHECK(!window.session->folderIsStandard());
    CHECK(window.view->buttonTexts() == juce::StringArray{"Back", "Install (off)", "Change..."});
    window.snapshot("folder-not-writable");
}

TEST_CASE("window: started as the uninstaller it asks to remove, and Cancel closes", "[installer][window]")
{
    const juce::ScopedJuceInitialiser_GUI juce;
    Session::Options options;
    options.remove = true;
    Window window("uninstaller", options);
    CHECK(window.session->screen() == Screen::ConfirmRemove);
    CHECK(window.view->buttonTexts() == juce::StringArray{"Cancel", "Close"});  // nothing installed here
    window.snapshot("remove-nothing");
    window.press("Cancel");
    CHECK(window.closed);
}
