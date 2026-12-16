// Spool's installer (docs/design/installer.md): the window, or with --silent a run without one.
//
//   (no options)          the window: install, or remove what is installed
//   --dest <folder>       the folder to install into (default: the standard VST3 folder's <name> subfolder, or where it
//                         is installed now)
//   --uninstall           start at removing it (Settings > Apps runs the uninstaller with this)
//   --silent              no window: install (with --uninstall, remove) and exit with
//                         0 done, 2 usage, 3 refused (a program has the plug-in loaded; nothing changed), 4 failed
//   --record-file <file>  keep the install's record in this file and copy no uninstaller (for tests)
// --install-now and --remove-now start the job at once; the installer passes them when it restarts itself elevated.

#include "InstallerView.h"
#include "Platform.h"
#include "Session.h"

#include <juce_gui_basics/juce_gui_basics.h>

#if JUCE_WINDOWS
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #include <windows.h>
 #include <dwmapi.h>
#else
 #include <cstdio>
#endif

namespace spool::installer
{
    namespace
    {
        struct Arguments
        {
            bool silent = false;
            bool uninstall = false;
            bool startNow = false;
            bool help = false;
            juce::File destination;
            juce::File recordFile;
            juce::String problem;
        };

        Arguments parse(const juce::StringArray& list)
        {
            Arguments arguments;
            for (int i = 0; i < list.size(); ++i)
            {
                const juce::String option = list[i];
                const auto value = [&](juce::File& into) {
                    if (i + 1 >= list.size() || !juce::File::isAbsolutePath(list[i + 1]))
                        arguments.problem = option + " needs a full path after it.";
                    else
                        into = juce::File(list[++i]);
                };
                if (option == "--silent")
                    arguments.silent = true;
                else if (option == "--uninstall")
                    arguments.uninstall = true;
                else if (option == "--install-now")
                    arguments.startNow = true;
                else if (option == "--remove-now")
                    arguments.startNow = arguments.uninstall = true;
                else if (option == "--dest")
                    value(arguments.destination);
                else if (option == "--record-file")
                    value(arguments.recordFile);
                else if (option == "--help" || option == "-h" || option == "/?")
                    arguments.help = true;
                else if (option.isNotEmpty() && !option.startsWith("-psn_"))  // macOS may pass a process serial number
                    arguments.problem = "Unknown option " + option + ".";
            }
            if (arguments.problem.isEmpty() && arguments.recordFile != juce::File() && !arguments.silent)
                arguments.problem = "--record-file is for --silent runs only.";
            if (arguments.problem.isEmpty() && arguments.uninstall && list.contains("--install-now"))
                arguments.problem = "--install-now and --uninstall do not go together.";
            return arguments;
        }

        // Prints to the program's standard output: the pipe or console it was given, or on Windows the console of the
        // shell that started it (a windowed program has none of its own).
        void print(const juce::String& text)
        {
            const juce::String line = text + "\n";
           #if JUCE_WINDOWS
            HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
            if ((out == nullptr || out == INVALID_HANDLE_VALUE) && AttachConsole(ATTACH_PARENT_PROCESS) != 0)
                out = CreateFileW(L"CONOUT$", GENERIC_WRITE, FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
            if (out != nullptr && out != INVALID_HANDLE_VALUE)
            {
                DWORD written = 0;
                WriteFile(out, line.toRawUTF8(), static_cast<DWORD>(line.getNumBytesAsUTF8()), &written, nullptr);
            }
           #else
            std::fputs(line.toRawUTF8(), stdout);
            std::fflush(stdout);
           #endif
        }

        juce::String usage(const Product& product)
        {
            return product.name + " Setup " + product.version + ": installs " + product.pluginName + ".\n"
                   "  (no options)          the installer's window\n"
                   "  --dest <folder>       the folder to install into\n"
                   "  --uninstall           remove it\n"
                   "  --silent              no window: install (or with --uninstall, remove), then exit with\n"
                   "                        0 done, 2 usage, 3 refused (a program has it loaded), 4 failed\n"
                   "  --record-file <file>  keep the record in this file and copy no uninstaller (tests)";
        }

        // --silent: the job, its words on standard output and in the log, and the exit code.
        int runSilently(const Product& product, const Arguments& arguments)
        {
            juce::String error;
            const auto payload = Payload::embedded(error);
            if (payload == nullptr)
            {
                print(error);
                return 4;
            }
            const auto system = realSystem(product);
            Target target;
            if (arguments.recordFile != juce::File())
            {
                target.records = fileRecordStore(arguments.recordFile);
                target.loadedBy = platform::loadedCheck();
                const auto record = target.records->read();
                target.folder = arguments.destination != juce::File() ? arguments.destination
                                : record.has_value()                  ? record->folder
                                                                      : platform::defaultFolder(product);
            }
            else
            {
                const juce::File folder =
                    arguments.destination != juce::File() ? arguments.destination : system->defaultFolder();
                if (system->needsPermission(folder, arguments.uninstall))
                {
                    print("Writing to " + folder.getFullPathName()
                          + " needs an administrator: run this again from an elevated prompt.");
                    return 4;
                }
                target = system->target(folder);
            }
            const juce::File log = system->logFile();
            writeLog(log, juce::String(arguments.uninstall ? "Removing" : "Installing") + " without the window: "
                              + target.folder.getFullPathName());
            const Outcome outcome = arguments.uninstall ? remove(*payload, product, target, {})
                                                        : install(*payload, product, target, {});
            writeLog(log, outcome.message);
            print(outcome.message);
            for (const auto& caution : outcome.cautions)
            {
                writeLog(log, "  " + caution);
                print("  " + caution);
            }
            if (outcome.removedRunningUninstaller)
                platform::scheduleDeleteAfterExit(juce::File::getSpecialLocation(juce::File::currentExecutableFile),
                                                  juce::File::getSpecialLocation(juce::File::currentExecutableFile)
                                                      .getParentDirectory());
            switch (outcome.result)
            {
                case Result::Done: return 0;
                case Result::Refused: return 3;
                case Result::Failed: return 4;
            }
            return 4;
        }

        class MainWindow final : public juce::DocumentWindow
        {
        public:
            MainWindow(const juce::String& title, juce::Component& content)
                : juce::DocumentWindow(title, common::ui::tokens::night, juce::DocumentWindow::closeButton)
            {
                setUsingNativeTitleBar(true);
                setContentNonOwned(&content, true);
                setResizable(false, false);
                centreWithSize(getWidth(), getHeight());
                setVisible(true);
               #if JUCE_WINDOWS
                // The title bar in the night too (Windows 11; older versions keep their own and ignore these).
                if (auto* peer = getPeer())
                {
                    const auto window = static_cast<HWND>(peer->getNativeHandle());
                    const BOOL dark = TRUE;
                    DwmSetWindowAttribute(window, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof dark);
                    const COLORREF caption = RGB(0x16, 0x1b, 0x1e);
                    DwmSetWindowAttribute(window, 35 /* DWMWA_CAPTION_COLOR */, &caption, sizeof caption);
                    const COLORREF ink = RGB(0xec, 0xec, 0xea);
                    DwmSetWindowAttribute(window, 36 /* DWMWA_TEXT_COLOR */, &ink, sizeof ink);
                }
               #endif
            }

            void closeButtonPressed() override
            {
                juce::JUCEApplication::getInstance()->systemRequestedQuit();
            }
        };
    }
}

class SpoolInstallerApplication final : public juce::JUCEApplication
{
public:
    const juce::String getApplicationName() override
    {
        return spool::installer::Product::thisBuild().name + " Setup";
    }

    const juce::String getApplicationVersion() override
    {
        return spool::installer::Product::thisBuild().version;
    }

    // The installer starts itself again elevated while this one is still closing.
    bool moreThanOneInstanceAllowed() override { return true; }

    void initialise(const juce::String&) override
    {
        using namespace spool::installer;
        const Product product = Product::thisBuild();
        const auto arguments = parse(getCommandLineParameterArray());
        if (arguments.help || arguments.problem.isNotEmpty())
        {
            if (arguments.problem.isNotEmpty())
                print(arguments.problem);
            print(usage(product));
            setApplicationReturnValue(arguments.help ? 0 : 2);
            quit();
            return;
        }
        if (arguments.silent)
        {
            setApplicationReturnValue(runSilently(product, arguments));
            quit();
            return;
        }

        juce::String error;
        auto payload = Payload::embedded(error);
        if (payload == nullptr)
        {
            juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon, product.name + " Setup", error,
                                                   "Close", nullptr,
                                                   juce::ModalCallbackFunction::create([](int) { quit(); }));
            return;
        }
        Session::Options options;
        options.folder = arguments.destination;
        options.remove = arguments.uninstall;
        options.startNow = arguments.startNow;
        session = std::make_unique<Session>(product, std::move(payload), realSystem(product), options);
        view = std::make_unique<InstallerView>(*session);
        session->onChange = [this] { view->update(); };
        session->onQuit = [] { quit(); };
        view->onClose = [this] { systemRequestedQuit(); };
        window = std::make_unique<MainWindow>(product.name + (arguments.uninstall ? " Uninstall " : " Setup ") + product.version,
                                              *view);
        session->begin();
    }

    void shutdown() override
    {
        window.reset();
        view.reset();
        if (session != nullptr && session->removedRunningUninstaller())
        {
            const juce::File self = juce::File::getSpecialLocation(juce::File::currentExecutableFile);
            spool::installer::platform::scheduleDeleteAfterExit(self, self.getParentDirectory());
        }
        session.reset();
    }

    void systemRequestedQuit() override
    {
        if (session != nullptr && session->busy())
            return;  // never stop half way: the job finishes or rolls back first
        quit();
    }

    void anotherInstanceStarted(const juce::String&) override {}

private:
    std::unique_ptr<spool::installer::Session> session;
    std::unique_ptr<spool::installer::InstallerView> view;
    std::unique_ptr<juce::DocumentWindow> window;
};

START_JUCE_APPLICATION(SpoolInstallerApplication)
