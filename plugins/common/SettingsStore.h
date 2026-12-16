#pragma once

#include <juce_core/juce_core.h>

#include <functional>
#include <mutex>

namespace spool::common
{
    // The user's settings file (DESIGN 6.11, 11.3): %APPDATA%\Spool\settings.json (on macOS
    // ~/Library/Application Support/Spool/settings.json), one JSON object for every Spool instance on the machine. It holds per-user things only, never project data: the print format and the overs
    // rule (6.8.5), the default print folder, and in MS2 the recent and favourite plugins, the UID-to-path map and
    // the editor style per hosted plugin.
    //
    // FL instances, FL's bridge process, both hosts' scanners and Live can write it at once, so every change is a
    // read-modify-write under the named mutex Local\Spool.Settings: the file is re-read, only the change is applied
    // to what is there (another instance's keys survive), and the result is written to a temporary file that is
    // moved over the original (MoveFileEx), so a reader sees the old file or the new one, never a torn one. Reads
    // take the same mutex, which keeps them from meeting a rename half-way.
    //
    // On macOS the named mutex is an exclusive flock on a lock file named after it, in the user's temporary folder
    // (Spool.locks), deleted by its holder when it lets go; the move is rename(2), which replaces atomically. Reads
    // take no lock there: a POSIX rename never meets an open file half-way, so they cannot see a torn file, never
    // wait and write nothing.
    //
    // Nothing is cached: each read goes to the file. Constructing a store touches nothing (no file writes in
    // constructors, 11.4 rule 8); the folder and the file are made by the first change. Not for the audio thread.
    class SettingsStore
    {
    public:
        static constexpr const char* kMutexName = "Local\\Spool.Settings";
        static constexpr int kDefaultLockTimeoutMs = 5000;

        // %APPDATA%\Spool\settings.json; ~/Library/Application Support/Spool/settings.json on macOS.
        [[nodiscard]] static juce::File defaultFile();

        // The file and the mutex name can be moved for tests, so they never touch the user's own settings.
        explicit SettingsStore(juce::File file = defaultFile(), juce::String mutexName = kMutexName);

        // The whole file as an object: an empty object when it is missing, unreadable, or (on Windows) the mutex could
        // not be had in time.
        [[nodiscard]] juce::var read() const;

        // One key's value, or a void var.
        [[nodiscard]] juce::var get(const juce::Identifier& key) const;

        // A read-modify-write under the mutex: the file is re-read, `change` edits the object, and the object is
        // written atomically. A file that is not a JSON object is first moved aside to settings.json.unreadable
        // (replacing an older one), so nothing a person might want back is lost silently. Returns false, leaving the
        // file as it was, when the mutex was not had within the timeout or the write failed (lastError() says why).
        bool update(const std::function<void(juce::DynamicObject&)>& change);

        bool set(const juce::Identifier& key, const juce::var& value);
        bool remove(const juce::Identifier& key);

        [[nodiscard]] const juce::File& file() const noexcept { return file_; }
        [[nodiscard]] const juce::String& mutexName() const noexcept { return mutexName_; }
        [[nodiscard]] juce::String lastError() const;

        void setLockTimeoutMs(int milliseconds) noexcept { lockTimeoutMs_ = milliseconds; }

    private:
        void setError(const juce::String& message) const;

        juce::File file_;
        juce::String mutexName_;
        int lockTimeoutMs_ = kDefaultLockTimeoutMs;
        mutable std::mutex errorLock_;
        mutable juce::String lastError_;
    };
}
