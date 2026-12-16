#pragma once

#include "Installer.h"

#include <juce_events/juce_events.h>

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>

// The installer's run as the window sees it (docs/design/installer.md, "The window"): which screen is up, the folder,
// what was found, and the install or removal running on its own thread. The window (InstallerView.h) only draws this
// and calls its actions; the tests drive it the same way with their own System.
namespace spool::installer
{
    // What the window needs from the computer, so the tests can give their own.
    class System
    {
    public:
        virtual ~System() = default;
        // The install recorded on this computer, wherever it is recorded (Windows: the user's or the computer's).
        [[nodiscard]] virtual std::optional<InstallRecord> recordedInstall() = 0;
        [[nodiscard]] virtual juce::File defaultFolder() = 0;
        // Whether `folder` is the standard VST3 folder's subfolder, which FL Studio and Live search.
        [[nodiscard]] virtual bool isStandardFolder(const juce::File& folder) = 0;
        [[nodiscard]] virtual bool canWrite(const juce::File& folder) = 0;
        // Windows: whether installing into `folder` (or removing, with `removing`) needs elevation this run lacks.
        [[nodiscard]] virtual bool needsPermission(const juce::File& folder, bool removing) = 0;
        // Starts the installer again with that permission, carrying `arguments`; false with `error` when it did not.
        virtual bool restartWithPermission(const juce::StringArray& arguments, juce::String& error) = 0;
        // Where and how an install into `folder`, or the removal of the recorded install, happens.
        [[nodiscard]] virtual Target target(const juce::File& folder) = 0;
        virtual void reveal(const juce::File& fileOrFolder) = 0;
        [[nodiscard]] virtual juce::File logFile() = 0;
    };
    // The real computer's, for the product this build installs.
    [[nodiscard]] std::unique_ptr<System> realSystem(const Product& product);

    enum class Screen
    {
        Welcome,
        Folder,
        Working,
        Refused,
        Failed,
        Done,
        ConfirmRemove,
        Removed,
    };

    enum class Job
    {
        Install,
        Remove,
    };

    class Session : private juce::AsyncUpdater
    {
    public:
        struct Options
        {
            juce::File folder;       // --dest: the folder to start with
            bool remove = false;     // --uninstall: start at the question to remove
            bool startNow = false;   // after a restart with permission: start the job at once
            bool runInline = false;  // tests: jobs run on the calling thread, and onChange is called at once
        };

        Session(Product product, std::unique_ptr<Payload> payload, std::unique_ptr<System> system, Options options);
        ~Session() override;
        Session(const Session&) = delete;
        Session& operator=(const Session&) = delete;

        // ---- for the window ----
        [[nodiscard]] Screen screen() const noexcept { return current; }
        [[nodiscard]] Job job() const noexcept { return currentJob; }
        [[nodiscard]] const Product& product() const noexcept { return productInfo; }
        [[nodiscard]] juce::File folder() const { return chosenFolder; }
        [[nodiscard]] const Found& found() const noexcept { return foundNow; }
        [[nodiscard]] bool folderIsStandard() const;
        [[nodiscard]] bool folderWritable() const;
        [[nodiscard]] bool folderNeedsPermission() const;
        // The recorded install's folder when it is not the chosen one: installing moves it.
        [[nodiscard]] juce::File movingFrom() const;
        // While Working: how far (0 to 1), the step's words and its detail.
        [[nodiscard]] double progress() const;
        [[nodiscard]] juce::String stepText() const;
        [[nodiscard]] juce::String stepDetail() const;
        [[nodiscard]] const Outcome& outcome() const noexcept { return lastOutcome; }
        // Why the last restart with permission did not happen, until the folder changes.
        [[nodiscard]] juce::String permissionError() const { return permissionProblem; }
        [[nodiscard]] bool busy() const noexcept { return current == Screen::Working; }
        [[nodiscard]] bool removedRunningUninstaller() const noexcept { return lastOutcome.removedRunningUninstaller; }
        [[nodiscard]] bool startedToRemove() const noexcept { return options.remove; }
        [[nodiscard]] juce::File logFile() const { return system->logFile(); }

        // ---- actions, on the message thread ----
        void begin();  // after the window is up: starts the job at once when options.startNow
        void next();   // Welcome -> Folder
        void back();   // Folder -> Welcome
        void chooseFolder(const juce::File& folder);
        void install();      // Folder -> Working, or restarts with permission
        void askRemove();    // Welcome -> ConfirmRemove
        void remove();       // ConfirmRemove -> Working, or restarts with permission
        void tryAgain();     // Refused -> Working, the same job
        void cancelRemove(); // ConfirmRemove -> Welcome
        void revealFolder() { system->reveal(chosenFolder); }
        void revealLog() { system->reveal(system->logFile()); }

        std::function<void()> onChange;  // after any change, on the message thread
        std::function<void()> onQuit;    // the installer restarted itself with permission: this one should quit

    private:
        void handleAsyncUpdate() override;
        void refresh();     // re-reads what is installed
        void start(Job job);
        void run(Job job);  // the job itself, on the worker thread (or inline)
        void changed();
        void finish(Job job, Outcome outcome);

        Product productInfo;
        std::unique_ptr<Payload> payload;
        std::unique_ptr<System> system;
        Options options;
        Screen current = Screen::Welcome;
        Job currentJob = Job::Install;
        juce::File chosenFolder;
        Found foundNow;
        Outcome lastOutcome;
        juce::String permissionProblem;

        mutable std::mutex progressLock;
        double fraction = 0.0;
        Step step = Step::Checking;
        juce::String detail;
        std::optional<Outcome> finished;  // set by the worker, taken by handleAsyncUpdate

        std::thread worker;
    };
}
