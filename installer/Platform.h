#pragma once

#include "Installer.h"

#include <juce_core/juce_core.h>

#include <memory>

// What the installer needs from Windows or macOS (docs/design/installer.md). Platform.cpp holds both, by #if.
namespace spool::installer::platform
{
    // The programs that have any of the files loaded. Windows: every process's module list, compared by the files'
    // identity (so a junction's path and its target's are the same file), and each file must open for writing, which
    // fails while any process maps it, even one whose modules cannot be read. macOS: lsof on each file.
    [[nodiscard]] LoadedCheck loadedCheck();

    // After a payload file is written: macOS gives a bundle's executable its mode (Contents/MacOS/* 0755, the rest 0644)
    // and drops any quarantine attribute. Nothing on Windows.
    void prepareUnpackedFile(const juce::File& file, const juce::String& pathInBundle);
    // macOS: codesign --verify --strict on an unpacked bundle. Always true on Windows (nothing is signed).
    bool verifyBundleSignature(const juce::File& bundle, juce::String& error);

    // Whether two folders are the same one, junctions and links resolved where both exist.
    [[nodiscard]] bool sameFolder(const juce::File& a, const juce::File& b);

    // The standard VST3 folder's subfolder for the product: %CommonProgramFiles%\VST3\<name> on Windows,
    // ~/Library/Audio/Plug-Ins/VST3/<name> on macOS.
    [[nodiscard]] juce::File defaultFolder(const Product& product);
    // Whether this run can create files in `folder`, or in the nearest folder above it that exists.
    [[nodiscard]] bool canWrite(const juce::File& folder);

    // Windows: whether this process runs elevated (an administrator's full token). False on macOS.
    [[nodiscard]] bool isElevated();
    // Windows: starts this program again elevated with `arguments`; the system asks the user. False with `error` when
    // it did not start (the user said no). Not on macOS.
    bool restartElevated(const juce::StringArray& arguments, juce::String& error);
    // Windows: deletes `program` and then `folder` if it is empty, a moment after this process exits (an uninstaller
    // cannot delete itself while it runs). Nothing on macOS.
    void scheduleDeleteAfterExit(const juce::File& program, const juce::File& folder);

    // Where the install is recorded. Windows: HKCU's uninstall key for the user's own install, HKLM's for the
    // computer's. macOS: ~/Library/Application Support/Spool/installer/<name>.json (`machine` is ignored).
    [[nodiscard]] std::shared_ptr<RecordStore> recordStore(const Product& product, bool machine);
    // Windows: where the uninstaller goes: %LOCALAPPDATA%\Programs\<name> for the user, %ProgramFiles%\<name> for the
    // computer. None on macOS.
    [[nodiscard]] juce::File uninstallerFolder(const Product& product, bool machine);

    // The folder of the plugins' logs (%LOCALAPPDATA%\Spool\logs, ~/Library/Logs/Spool), or SPOOL_LOG_DIR (never
    // when elevated: an elevated run takes no paths from the environment).
    [[nodiscard]] juce::File logFolder();

    // One run at a time in a folder, shared with tools\install.ps1: on Windows the named mutex
    // Local\SpoolInstall-<first 8 bytes of the SHA-256 of the lower-case full path, in hex>, as its
    // Get-SpoolInstallLockName makes it; on macOS flock() on a file of that name in the temporary folder. Not waited for: held()
    // is false when another run has it.
    class FolderLock
    {
    public:
        explicit FolderLock(const juce::File& folder);
        ~FolderLock();
        FolderLock(const FolderLock&) = delete;
        FolderLock& operator=(const FolderLock&) = delete;
        [[nodiscard]] bool held() const noexcept;

    private:
        struct Impl;
        std::unique_ptr<Impl> impl;
    };
    [[nodiscard]] juce::String folderLockName(const juce::File& folder);
}
