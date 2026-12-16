#pragma once

#include <juce_core/juce_core.h>

#include <functional>
#include <memory>
#include <optional>
#include <vector>

// Spool's installer (docs/design/installer.md): the payload it carries, the record an install leaves, and installing
// and removing with the guarantees of the development installers (tools\install.ps1, tools/install-macos.sh):
//   - it refuses, changing nothing, while any program has a module loaded that it would replace or remove;
//   - a scanner never meets a half-copied bundle: each is unpacked beside its place under a temporary name, every file
//     read back and checked against the manifest's SHA-256, and only then renamed in; the old one is renamed aside
//     first and deleted once the new one is in, and put back if a rename fails;
//   - user data (settings, logs, prints) is never touched.
// Nothing here draws or asks: Session.h runs it for the window, Main.cpp for --silent.
namespace spool::installer
{
    // What this build of the installer installs: the identity's names and the version (CMake's definitions).
    struct Product
    {
        juce::String name;        // "Spool" or "Spool Dev": the folder, the registration, the uninstaller's folder
        juce::String pluginName;  // "Spool Deck" or "Spool Deck (dev)", as hosts list it
        juce::String version;     // "0.2.0"
        juce::String publisher;   // "Spool"

        [[nodiscard]] static Product thisBuild();
        // "Uninstall Spool.exe"
        [[nodiscard]] juce::String uninstallerFileName() const;
    };

    // One file of the payload, as the manifest lists it.
    struct PayloadFile
    {
        juce::String path;    // from the bundle's parent, with forward slashes: "Spool Deck.vst3/Contents/..."
        juce::String sha256;  // lower-case hex
        juce::int64 size = 0;
    };

    // The bundles the installer carries: a zip and the manifest of its files (installer/make_payload.cmake), checked
    // against each other when opened: every file of the zip is in the manifest at its size and the other way round,
    // every path is relative and inside a top-level *.vst3 folder.
    class Payload
    {
    public:
        // The zip and manifest built into this program: resources on Windows, Contents/Resources on macOS.
        [[nodiscard]] static std::unique_ptr<Payload> embedded(juce::String& error);
        [[nodiscard]] static std::unique_ptr<Payload> fromFiles(const juce::File& zip, const juce::File& manifest,
                                                                juce::String& error);
        // `zip` must outlive the payload.
        [[nodiscard]] static std::unique_ptr<Payload> fromMemory(const void* zip, std::size_t zipBytes,
                                                                 const juce::String& manifest, juce::String& error);
        ~Payload();
        Payload(const Payload&) = delete;
        Payload& operator=(const Payload&) = delete;

        [[nodiscard]] const std::vector<PayloadFile>& files() const noexcept;
        [[nodiscard]] juce::StringArray bundles() const;  // the top-level folders: "Spool Deck.vst3"
        [[nodiscard]] juce::int64 totalBytes() const noexcept;
        // Writes one file's bytes to `out`; false, with `error`, when the zip cannot give all of them.
        bool writeFile(const PayloadFile& file, juce::OutputStream& out, juce::String& error) const;

    private:
        Payload();
        static std::unique_ptr<Payload> fromStream(std::unique_ptr<juce::InputStream> zip, const juce::String& manifest,
                                                   juce::String& error);
        struct Impl;
        std::unique_ptr<Impl> impl;
    };

    // What an install leaves so the installer can find it again.
    struct InstallRecord
    {
        juce::String version;
        juce::File folder;            // where the bundles are
        juce::StringArray bundles;    // their names in it
        juce::File uninstaller;       // Windows: the copy Settings > Apps runs; empty elsewhere
        juce::int64 bytes = 0;
    };

    // Where an install is recorded: Windows' uninstall key, which Settings > Apps lists, or a file.
    class RecordStore
    {
    public:
        virtual ~RecordStore() = default;
        [[nodiscard]] virtual std::optional<InstallRecord> read() const = 0;
        virtual bool write(const InstallRecord& record, const Product& product, juce::String& error) = 0;
        virtual bool erase(juce::String& error) = 0;
        [[nodiscard]] virtual juce::String describe() const = 0;
    };
    // A JSON file (macOS, and the tests).
    [[nodiscard]] std::shared_ptr<RecordStore> fileRecordStore(const juce::File& file);
   #if JUCE_WINDOWS
    // keyPath like "HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\Spool".
    [[nodiscard]] std::shared_ptr<RecordStore> registryRecordStore(const juce::String& keyPath);
   #endif

    // The programs that have any of `files` loaded, by a name for people ("FL Studio (FL64.exe)"); empty when none.
    using LoadedCheck = std::function<juce::StringArray(const juce::Array<juce::File>& files)>;

    // Where and how one install or removal happens.
    struct Target
    {
        juce::File folder;                     // where the bundles go, or are removed from
        std::shared_ptr<RecordStore> records;  // where the install is recorded
        // Windows: the other scope's store (HKLM when records is HKCU, or the other way round). An install recorded
        // there is found too; installing moves its record into `records`, removing erases it where it is.
        std::shared_ptr<RecordStore> otherRecords;
        juce::File uninstallerFolder;          // Windows: where the uninstaller is copied; none: no copy
        juce::File uninstallerSource;          // the program copied there (this one)
        LoadedCheck loadedBy;
        // Tests only: called before each step that changes something ("swap Spool Deck.vst3", "delete old ..."); a
        // false return makes that step fail as a failed rename would.
        std::function<bool(const juce::String& step)> allowStep;
    };

    enum class Step
    {
        Checking,     // no program has the bundles loaded; leftovers of an interrupted run
        Copying,      // unpacking the bundles beside their places
        Verifying,    // reading every file back against the manifest
        Swapping,     // renaming the new bundles in and the old ones out
        Registering,  // the uninstaller and the record
        Removing,     // deleting the bundles (remove)
    };
    // The step, how far the whole run is (0 to 1), and a detail for the window ("2.1 of 7.9 MB").
    using Progress = std::function<void(Step step, double fraction, const juce::String& detail)>;

    enum class Result
    {
        Done,     // with cautions, maybe: something left over that does not matter to hosts
        Refused,  // a program has a bundle loaded; nothing was changed
        Failed,   // nothing was changed, unless `changed` says so
    };

    struct Outcome
    {
        Result result = Result::Failed;
        juce::String message;         // one sentence for the window and the log
        juce::StringArray programs;   // Refused: the programs with a bundle loaded
        juce::StringArray cautions;   // Done: what was left over
        bool changed = false;         // Failed: a rollback could not put everything back
        bool removedRunningUninstaller = false;  // remove: this program is the uninstaller, to delete after it exits
    };

    // What is there now: the recorded install, and the payload's bundles found in a folder, with their versions.
    struct Found
    {
        struct Bundle
        {
            juce::String name;
            juce::String version;  // from Contents/Resources/moduleinfo.json; empty when it cannot be read
        };
        std::optional<InstallRecord> record;
        std::vector<Bundle> inFolder;
        // The version installed: the record's, or else the first bundle found's. Empty: none installed.
        [[nodiscard]] juce::String installedVersion() const;
        [[nodiscard]] bool anything() const noexcept { return record.has_value() || !inFolder.empty(); }
    };
    [[nodiscard]] Found survey(const Payload& payload, const juce::File& folder, const RecordStore* records);

    // The version a bundle's moduleinfo.json names, or empty.
    [[nodiscard]] juce::String bundleVersion(const juce::File& bundle);

    // Installs the payload's bundles into target.folder. When the record names another folder, the bundles there are
    // removed once the new ones are in (an install moved), with the same checks.
    Outcome install(const Payload& payload, const Product& product, const Target& target, const Progress& progress);
    // Removes the recorded install, or else the payload's bundles found in target.folder.
    Outcome remove(const Payload& payload, const Product& product, const Target& target, const Progress& progress);

    // Renames a file or folder without copying, failing if `to` exists.
    bool renameOnly(const juce::File& from, const juce::File& to, juce::String& error);

    // "7.9 MB"
    [[nodiscard]] juce::String megabytes(juce::int64 bytes);

    // Appends a line, stamped with the local time, to the installer's log; a file over 1 MB is first renamed to
    // <name>.old.log. Any thread.
    void writeLog(const juce::File& file, const juce::String& text);
}
