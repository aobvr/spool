#include "Session.h"

#include "Platform.h"

#include <utility>

namespace spool::installer
{
    // ---- the real computer ----

    namespace
    {
        class RealSystem final : public System
        {
        public:
            explicit RealSystem(Product p) : product(std::move(p)) {}

            std::optional<InstallRecord> recordedInstall() override
            {
                if (auto user = platform::recordStore(product, false)->read())
                    return user;
               #if JUCE_WINDOWS
                return platform::recordStore(product, true)->read();
               #else
                return std::nullopt;
               #endif
            }

            juce::File defaultFolder() override
            {
                if (const auto record = recordedInstall(); record.has_value() && record->folder != juce::File())
                    return record->folder;
                return platform::defaultFolder(product);
            }

            bool isStandardFolder(const juce::File& folder) override
            {
                juce::Array<juce::File> roots{platform::defaultFolder(product).getParentDirectory()};
               #if JUCE_MAC
                roots.add(juce::File("/Library/Audio/Plug-Ins/VST3"));
               #endif
                for (const auto& root : roots)
                    if (folder == root || folder.isAChildOf(root) || platform::sameFolder(folder, root)
                        || platform::sameFolder(folder.getParentDirectory(), root))
                        return true;
                return false;
            }

            bool canWrite(const juce::File& folder) override { return platform::canWrite(folder); }

            bool needsPermission(const juce::File& folder, bool removing) override
            {
               #if JUCE_WINDOWS
                if (platform::isElevated())
                    return false;
                const bool computers = platform::recordStore(product, true)->read().has_value();
                if (removing)
                {
                    const auto record = recordedInstall();
                    if (!record.has_value())
                        return !platform::canWrite(folder);
                    return computers || !platform::canWrite(record->folder)
                           || (record->uninstaller != juce::File()
                               && !platform::canWrite(record->uninstaller.getParentDirectory()));
                }
                return computers || !platform::canWrite(folder);
               #else
                juce::ignoreUnused(folder, removing);
                return false;
               #endif
            }

            bool restartWithPermission(const juce::StringArray& arguments, juce::String& error) override
            {
                return platform::restartElevated(arguments, error);
            }

            Target target(const juce::File& folder) override
            {
                // An elevated run installs for the computer (HKLM, Program Files), any other for the user (HKCU,
                // %LOCALAPPDATA%\Programs). An install recorded in the other scope is found too, and moves.
                const bool machine = platform::isElevated();
                Target target;
                target.folder = folder;
                target.records = platform::recordStore(product, machine);
               #if JUCE_WINDOWS
                target.otherRecords = platform::recordStore(product, !machine);
               #endif
                target.uninstallerFolder = platform::uninstallerFolder(product, machine);
                target.uninstallerSource = juce::File::getSpecialLocation(juce::File::currentExecutableFile);
                target.loadedBy = platform::loadedCheck();
                return target;
            }

            void reveal(const juce::File& fileOrFolder) override
            {
                if (fileOrFolder.isDirectory())
                    fileOrFolder.startAsProcess();
                else
                    fileOrFolder.revealToUser();
            }

            juce::File logFile() override { return platform::logFolder().getChildFile("installer.log"); }

        private:
            Product product;
        };
    }

    std::unique_ptr<System> realSystem(const Product& product)
    {
        return std::make_unique<RealSystem>(product);
    }

    // ---- the session ----

    Session::Session(Product product, std::unique_ptr<Payload> p, std::unique_ptr<System> s, Options o)
        : productInfo(std::move(product)), payload(std::move(p)), system(std::move(s)), options(std::move(o))
    {
        chosenFolder = options.folder != juce::File() ? options.folder : system->defaultFolder();
        refresh();
        current = options.remove ? Screen::ConfirmRemove : Screen::Welcome;
        currentJob = options.remove ? Job::Remove : Job::Install;
    }

    Session::~Session()
    {
        cancelPendingUpdate();
        if (worker.joinable())
            worker.join();
    }

    void Session::refresh()
    {
        foundNow = survey(*payload, chosenFolder, nullptr);
        foundNow.record = system->recordedInstall();
    }

    bool Session::folderIsStandard() const
    {
        return system->isStandardFolder(chosenFolder);
    }

    bool Session::folderWritable() const
    {
        return system->canWrite(chosenFolder);
    }

    bool Session::folderNeedsPermission() const
    {
        return system->needsPermission(chosenFolder, false);
    }

    juce::File Session::movingFrom() const
    {
        if (foundNow.record.has_value() && foundNow.record->folder != juce::File()
            && !platform::sameFolder(foundNow.record->folder, chosenFolder) && foundNow.record->folder.isDirectory())
            return foundNow.record->folder;
        return {};
    }

    double Session::progress() const
    {
        const std::lock_guard<std::mutex> lock(progressLock);
        return fraction;
    }

    juce::String Session::stepText() const
    {
        Step now;
        {
            const std::lock_guard<std::mutex> lock(progressLock);
            now = step;
        }
        const bool removing = currentJob == Job::Remove;
        switch (now)
        {
            case Step::Checking: return "Checking that no program has " + productInfo.pluginName + " loaded";
            case Step::Copying: return "Copying the plug-in";
            case Step::Verifying: return "Checking every file against the build";
            case Step::Swapping: return "Putting it in place";
            case Step::Removing: return "Deleting the plug-in";
            case Step::Registering:
               #if JUCE_WINDOWS
                return removing ? "Removing it from Settings > Apps" : "Adding it to Settings > Apps";
               #else
                return removing ? "Removing the record of the install" : "Recording the install";
               #endif
        }
        return {};
    }

    juce::String Session::stepDetail() const
    {
        const std::lock_guard<std::mutex> lock(progressLock);
        return detail;
    }

    void Session::changed()
    {
        if (onChange)
            onChange();
    }

    void Session::begin()
    {
        if (options.startNow)
            start(currentJob);
    }

    void Session::next()
    {
        if (current != Screen::Welcome)
            return;
        current = Screen::Folder;
        currentJob = Job::Install;
        changed();
    }

    void Session::back()
    {
        if (current != Screen::Folder)
            return;
        current = Screen::Welcome;
        changed();
    }

    void Session::chooseFolder(const juce::File& folder)
    {
        if (busy() || folder == juce::File())
            return;
        chosenFolder = folder;
        permissionProblem.clear();
        refresh();
        changed();
    }

    void Session::install()
    {
        if (current != Screen::Folder && current != Screen::Refused)
            return;
        if (system->needsPermission(chosenFolder, false))
        {
            juce::String error;
            if (system->restartWithPermission({"--dest", chosenFolder.getFullPathName(), "--install-now"}, error))
            {
                if (onQuit)
                    onQuit();
                return;
            }
            permissionProblem = error;
            current = Screen::Folder;
            changed();
            return;
        }
        if (!system->canWrite(chosenFolder))
        {
            permissionProblem = "This folder cannot be written to.";
            current = Screen::Folder;
            changed();
            return;
        }
        start(Job::Install);
    }

    void Session::askRemove()
    {
        if (current != Screen::Welcome)
            return;
        current = Screen::ConfirmRemove;
        currentJob = Job::Remove;
        changed();
    }

    void Session::remove()
    {
        if (current != Screen::ConfirmRemove && current != Screen::Refused)
            return;
        if (system->needsPermission(chosenFolder, true))
        {
            juce::String error;
            if (system->restartWithPermission({"--dest", chosenFolder.getFullPathName(), "--uninstall", "--remove-now"}, error))
            {
                if (onQuit)
                    onQuit();
                return;
            }
            permissionProblem = error;
            current = Screen::ConfirmRemove;
            changed();
            return;
        }
        start(Job::Remove);
    }

    void Session::tryAgain()
    {
        if (current != Screen::Refused)
            return;
        if (currentJob == Job::Install)
            install();
        else
            remove();
    }

    void Session::cancelRemove()
    {
        if (current != Screen::ConfirmRemove)
            return;
        current = Screen::Welcome;
        currentJob = Job::Install;
        permissionProblem.clear();
        changed();
    }

    void Session::start(Job job)
    {
        if (worker.joinable())
            worker.join();
        currentJob = job;
        current = Screen::Working;
        permissionProblem.clear();
        {
            const std::lock_guard<std::mutex> lock(progressLock);
            fraction = 0.0;
            step = Step::Checking;
            detail.clear();
            finished.reset();
        }
        changed();
        if (options.runInline)
        {
            run(job);
            handleAsyncUpdate();
            return;
        }
        worker = std::thread([this, job] { run(job); });
    }

    void Session::run(Job job)
    {
        const Target target = system->target(chosenFolder);
        const juce::File log = system->logFile();
        writeLog(log, juce::String(job == Job::Install ? "Installing " : "Removing ") + productInfo.pluginName + " "
                          + productInfo.version + (job == Job::Install ? " into " : " from ") + chosenFolder.getFullPathName()
                          + (target.records ? " (record: " + target.records->describe() + ")" : juce::String()));
        const Progress progress = [this](Step s, double f, const juce::String& d) {
            {
                const std::lock_guard<std::mutex> lock(progressLock);
                step = s;
                fraction = f;
                detail = d;
            }
            if (!options.runInline)
                triggerAsyncUpdate();
        };
        Outcome outcome = job == Job::Install ? spool::installer::install(*payload, productInfo, target, progress)
                                              : spool::installer::remove(*payload, productInfo, target, progress);
        writeLog(log, outcome.message);
        for (const auto& caution : outcome.cautions)
            writeLog(log, "  " + caution);
        {
            const std::lock_guard<std::mutex> lock(progressLock);
            finished = std::move(outcome);
        }
        if (!options.runInline)
            triggerAsyncUpdate();
    }

    void Session::handleAsyncUpdate()
    {
        std::optional<Outcome> done;
        {
            const std::lock_guard<std::mutex> lock(progressLock);
            done.swap(finished);
        }
        if (done.has_value())
            finish(currentJob, std::move(*done));
        changed();
    }

    void Session::finish(Job job, Outcome outcome)
    {
        lastOutcome = std::move(outcome);
        switch (lastOutcome.result)
        {
            case Result::Done: current = job == Job::Install ? Screen::Done : Screen::Removed; break;
            case Result::Refused: current = Screen::Refused; break;
            case Result::Failed: current = Screen::Failed; break;
        }
        refresh();
    }
}
