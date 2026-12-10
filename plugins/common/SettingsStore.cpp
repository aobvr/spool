#include "common/SettingsStore.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace spool::common
{
    namespace
    {
        // The named mutex, held for the life of the object when it could be had.
        class NamedLock
        {
        public:
            NamedLock(const juce::String& name, int timeoutMs)
            {
                handle_ = CreateMutexW(nullptr, FALSE, name.toWideCharPointer());
                if (handle_ == nullptr)
                {
                    error_ = "could not open the settings mutex " + name + " (error " + juce::String((int) GetLastError()) + ")";
                    return;
                }
                // WAIT_ABANDONED: a process died holding it. The file it was writing is either the old one or the new
                // one (the write is a rename), so carrying on is safe.
                const DWORD waited = WaitForSingleObject(handle_, timeoutMs < 0 ? INFINITE : static_cast<DWORD>(timeoutMs));
                locked_ = waited == WAIT_OBJECT_0 || waited == WAIT_ABANDONED;
                if (!locked_)
                    error_ = waited == WAIT_TIMEOUT
                                 ? "the settings were held by another Spool instance for more than " + juce::String(timeoutMs) + " ms"
                                 : "could not take the settings mutex (error " + juce::String((int) GetLastError()) + ")";
            }

            ~NamedLock()
            {
                if (locked_)
                    ReleaseMutex(handle_);
                if (handle_ != nullptr)
                    CloseHandle(handle_);
            }

            NamedLock(const NamedLock&) = delete;
            NamedLock& operator=(const NamedLock&) = delete;

            [[nodiscard]] bool locked() const noexcept { return locked_; }
            [[nodiscard]] const juce::String& error() const noexcept { return error_; }

        private:
            HANDLE handle_ = nullptr;
            bool locked_ = false;
            juce::String error_;
        };

        enum class FileState
        {
            Missing,
            Object,
            Unreadable,   // there, but not a JSON object
            Unavailable,  // there, but could not be opened (another program holds it, or no permission)
        };

        // The file as an object, read with sharing for delete so a rename by another writer is never blocked. A file
        // another program holds for a moment is retried.
        juce::var readObject(const juce::File& file, FileState& state)
        {
            state = FileState::Missing;
            HANDLE h = INVALID_HANDLE_VALUE;
            for (int attempt = 0; attempt < 40; ++attempt)
            {
                h = CreateFileW(file.getFullPathName().toWideCharPointer(), GENERIC_READ,
                                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                FILE_ATTRIBUTE_NORMAL, nullptr);
                if (h != INVALID_HANDLE_VALUE)
                    break;
                const DWORD e = GetLastError();
                if (e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND)
                    return juce::var(new juce::DynamicObject());
                if (e != ERROR_SHARING_VIOLATION && e != ERROR_LOCK_VIOLATION && e != ERROR_ACCESS_DENIED)
                    break;
                Sleep(25);
            }
            if (h == INVALID_HANDLE_VALUE)
            {
                state = FileState::Unavailable;
                return juce::var(new juce::DynamicObject());
            }

            juce::MemoryBlock bytes;
            LARGE_INTEGER size{};
            bool ok = GetFileSizeEx(h, &size) && size.QuadPart < (1 << 26);
            if (ok && size.QuadPart > 0)
            {
                bytes.setSize(static_cast<size_t>(size.QuadPart));
                DWORD got = 0;
                ok = ReadFile(h, bytes.getData(), static_cast<DWORD>(bytes.getSize()), &got, nullptr) && got == bytes.getSize();
            }
            CloseHandle(h);

            // UTF-8, with a byte-order mark skipped if an editor added one.
            const auto* data = static_cast<const char*>(bytes.getData());
            auto length = bytes.getSize();
            if (length >= 3 && static_cast<unsigned char>(data[0]) == 0xEF && static_cast<unsigned char>(data[1]) == 0xBB
                && static_cast<unsigned char>(data[2]) == 0xBF)
            {
                data += 3;
                length -= 3;
            }
            if (ok && length == 0)
            {
                state = FileState::Object;
                return juce::var(new juce::DynamicObject());
            }
            juce::var parsed;
            if (ok && juce::JSON::parse(juce::String::fromUTF8(data, static_cast<int>(length)), parsed).wasOk()
                && parsed.getDynamicObject() != nullptr)
            {
                state = FileState::Object;
                return parsed;
            }
            state = FileState::Unreadable;
            return juce::var(new juce::DynamicObject());
        }

        bool moveFile(const juce::File& from, const juce::File& to, bool replace)
        {
            const DWORD flags = MOVEFILE_WRITE_THROUGH | (replace ? MOVEFILE_REPLACE_EXISTING : 0u);
            for (int attempt = 0; attempt < 40; ++attempt)
            {
                if (MoveFileExW(from.getFullPathName().toWideCharPointer(), to.getFullPathName().toWideCharPointer(), flags))
                    return true;
                const DWORD e = GetLastError();
                // A scanner or an indexer can hold the file for a moment.
                if (e != ERROR_SHARING_VIOLATION && e != ERROR_ACCESS_DENIED && e != ERROR_LOCK_VIOLATION)
                    return false;
                Sleep(25);
            }
            return false;
        }

        // Writes the text to a temporary file beside the target, flushed to disk, and moves it over the target.
        bool writeAtomically(const juce::File& target, const juce::String& text, juce::String& error)
        {
            const juce::File folder = target.getParentDirectory();
            if (!folder.isDirectory() && !folder.createDirectory().wasOk())
            {
                error = "could not create " + folder.getFullPathName();
                return false;
            }
            const juce::File temporary = target.getSiblingFile(target.getFileName() + ".tmp-" + juce::String((int) GetCurrentProcessId())
                                                               + "-" + juce::String((int) GetCurrentThreadId()));
            const HANDLE h = CreateFileW(temporary.getFullPathName().toWideCharPointer(), GENERIC_WRITE, 0, nullptr,
                                         CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (h == INVALID_HANDLE_VALUE)
            {
                error = "could not create " + temporary.getFullPathName() + " (error " + juce::String((int) GetLastError()) + ")";
                return false;
            }
            const std::string utf8 = text.toStdString();
            DWORD wrote = 0;
            const bool written = WriteFile(h, utf8.data(), static_cast<DWORD>(utf8.size()), &wrote, nullptr)
                              && wrote == utf8.size() && FlushFileBuffers(h);
            CloseHandle(h);
            if (!written || !moveFile(temporary, target, true))
            {
                error = "could not write " + target.getFullPathName() + " (error " + juce::String((int) GetLastError()) + ")";
                DeleteFileW(temporary.getFullPathName().toWideCharPointer());
                return false;
            }
            return true;
        }
    }

    juce::File SettingsStore::defaultFile()
    {
        return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
            .getChildFile("Spool")
            .getChildFile("settings.json");
    }

    SettingsStore::SettingsStore(juce::File file, juce::String mutexName)
        : file_(std::move(file)), mutexName_(std::move(mutexName))
    {
    }

    void SettingsStore::setError(const juce::String& message) const
    {
        const std::lock_guard<std::mutex> lock(errorLock_);
        lastError_ = message;
    }

    juce::String SettingsStore::lastError() const
    {
        const std::lock_guard<std::mutex> lock(errorLock_);
        return lastError_;
    }

    juce::var SettingsStore::read() const
    {
        const NamedLock lock(mutexName_, lockTimeoutMs_);
        if (!lock.locked())
        {
            setError(lock.error());
            return juce::var(new juce::DynamicObject());
        }
        FileState state = FileState::Missing;
        juce::var object = readObject(file_, state);
        if (state == FileState::Unavailable)
            setError("could not open " + file_.getFullPathName());
        return object;
    }

    juce::var SettingsStore::get(const juce::Identifier& key) const
    {
        return read().getProperty(key, juce::var());
    }

    bool SettingsStore::update(const std::function<void(juce::DynamicObject&)>& change)
    {
        const NamedLock lock(mutexName_, lockTimeoutMs_);
        if (!lock.locked())
        {
            setError(lock.error());
            return false;
        }

        FileState state = FileState::Missing;
        juce::var object = readObject(file_, state);
        if (state == FileState::Unavailable)
        {
            // Writing now would drop every key it holds.
            setError("could not open " + file_.getFullPathName() + " to merge the change");
            return false;
        }
        if (state == FileState::Unreadable
            && !moveFile(file_, file_.getSiblingFile(file_.getFileName() + ".unreadable"), true))
        {
            // Never replace a file that could not be read and could not be kept.
            setError("could not read " + file_.getFullPathName() + " or move it aside (error "
                     + juce::String((int) GetLastError()) + ")");
            return false;
        }

        change(*object.getDynamicObject());

        juce::String error;
        if (!writeAtomically(file_, juce::JSON::toString(object), error))
        {
            setError(error);
            return false;
        }
        return true;
    }

    bool SettingsStore::set(const juce::Identifier& key, const juce::var& value)
    {
        return update([&](juce::DynamicObject& object) { object.setProperty(key, value); });
    }

    bool SettingsStore::remove(const juce::Identifier& key)
    {
        return update([&](juce::DynamicObject& object) { object.removeProperty(key); });
    }
}
