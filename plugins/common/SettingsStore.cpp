#include "common/SettingsStore.h"

#if JUCE_WINDOWS
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>

#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace spool::common
{
    namespace
    {
#if JUCE_WINDOWS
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
#else
        juce::String errnoText(int code)
        {
            return juce::String(std::strerror(code)) + " (errno " + juce::String(code) + ")";
        }

        // Where the lock files live: the per-user temporary folder that every process of the user shares (the one
        // confstr gives on macOS, not $TMPDIR, which a shell may change), in a Spool.locks folder. A lock file is
        // deleted by its holder when it lets go, so the folder stays empty between changes.
        juce::File lockFolder()
        {
           #if JUCE_MAC
            char buffer[1024] = {};
            const std::size_t n = confstr(_CS_DARWIN_USER_TEMP_DIR, buffer, sizeof(buffer));
            const juce::File temp = n > 0 && n <= sizeof(buffer) ? juce::File(juce::String::fromUTF8(buffer))
                                                                 : juce::File::getSpecialLocation(juce::File::tempDirectory);
           #else
            const juce::File temp = juce::File::getSpecialLocation(juce::File::tempDirectory);
           #endif
            return temp.getChildFile("Spool.locks");
        }

        // The mutex's name as a file name: "Local\Spool.Settings" is "Local_Spool.Settings.lock".
        juce::String lockFileName(const juce::String& name)
        {
            juce::String safe;
            for (auto p = name.getCharPointer(); !p.isEmpty(); ++p)
            {
                const juce::juce_wchar c = *p;
                const bool keep = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.'
                                  || c == '-';
                safe << (keep ? juce::String::charToString(c) : juce::String("_"));
            }
            return safe + ".lock";
        }

        // The named mutex off Windows: an exclusive flock on a lock file named after it, held for the life of the
        // object when it could be had. flock locks belong to an open file, so two threads of one process exclude each
        // other as two processes do, and the kernel lets go of a lock whose holder died (the Windows mutex's
        // WAIT_ABANDONED; carrying on is as safe, since every write is a rename). The holder deletes the file before it
        // unlocks, so a waiter that then gets the lock on the deleted file sees that the name now means another file
        // (or none) and starts again with that one.
        class NamedLock
        {
        public:
            NamedLock(const juce::String& name, int timeoutMs)
            {
                const juce::File folder = lockFolder();
                if (!folder.isDirectory() && !folder.createDirectory().wasOk())
                {
                    error_ = "could not create the settings lock folder " + folder.getFullPathName();
                    return;
                }
                path_ = folder.getChildFile(lockFileName(name)).getFullPathName().toStdString();
                const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(std::max(0, timeoutMs));
                for (;;)
                {
                    if (fd_ < 0)
                    {
                        fd_ = ::open(path_.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
                        if (fd_ < 0)
                        {
                            error_ = "could not open the settings lock " + juce::String(path_) + ": " + errnoText(errno);
                            return;
                        }
                    }
                    if (::flock(fd_, timeoutMs < 0 ? LOCK_EX : (LOCK_EX | LOCK_NB)) == 0)
                    {
                        struct stat held {};
                        struct stat named {};
                        if (::fstat(fd_, &held) == 0 && ::stat(path_.c_str(), &named) == 0 && held.st_dev == named.st_dev
                            && held.st_ino == named.st_ino)
                        {
                            locked_ = true;
                            return;
                        }
                        // The holder before deleted this file as it let go: take the one the name means now.
                        ::close(fd_);
                        fd_ = -1;
                        continue;
                    }
                    if (errno != EWOULDBLOCK && errno != EINTR)
                    {
                        error_ = "could not take the settings lock " + juce::String(path_) + ": " + errnoText(errno);
                        return;
                    }
                    if (std::chrono::steady_clock::now() >= until)
                    {
                        error_ = "the settings were held by another Spool instance for more than " + juce::String(timeoutMs)
                                 + " ms";
                        return;
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(5));
                }
            }

            ~NamedLock()
            {
                if (locked_)
                {
                    ::unlink(path_.c_str());
                    ::flock(fd_, LOCK_UN);
                }
                if (fd_ >= 0)
                    ::close(fd_);
            }

            NamedLock(const NamedLock&) = delete;
            NamedLock& operator=(const NamedLock&) = delete;

            [[nodiscard]] bool locked() const noexcept { return locked_; }
            [[nodiscard]] const juce::String& error() const noexcept { return error_; }

        private:
            std::string path_;
            int fd_ = -1;
            bool locked_ = false;
            juce::String error_;
        };
#endif

        enum class FileState
        {
            Missing,
            Object,
            Unreadable,   // there, but not a JSON object
            Unavailable,  // there, but could not be opened (another program holds it, or no permission)
        };

#if JUCE_WINDOWS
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
#else
        // The file as an object. POSIX never refuses a rename because a file is open, and a reader keeps the file it
        // opened even if a writer renames a new one over it, so there is nothing to retry.
        juce::var readObject(const juce::File& file, FileState& state)
        {
            state = FileState::Missing;
            const std::string path = file.getFullPathName().toStdString();
            int fd = -1;
            do
                fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
            while (fd < 0 && errno == EINTR);
            if (fd < 0)
            {
                if (errno == ENOENT || errno == ENOTDIR)
                    return juce::var(new juce::DynamicObject());
                state = FileState::Unavailable;
                return juce::var(new juce::DynamicObject());
            }

            juce::MemoryBlock bytes;
            struct stat info {};
            bool ok = ::fstat(fd, &info) == 0 && info.st_size < (1 << 26);
            if (ok && info.st_size > 0)
            {
                bytes.setSize(static_cast<size_t>(info.st_size));
                std::size_t got = 0;
                while (ok && got < bytes.getSize())
                {
                    const ssize_t n = ::read(fd, static_cast<char*>(bytes.getData()) + got, bytes.getSize() - got);
                    if (n < 0 && errno == EINTR)
                        continue;
                    if (n <= 0)
                        ok = false;
                    else
                        got += static_cast<std::size_t>(n);
                }
            }
            ::close(fd);
#endif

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

#if JUCE_WINDOWS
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
#else
        // rename(2) replaces the target atomically. Without `replace` the target is never replaced: renamex_np with
        // RENAME_EXCL on macOS, link and unlink elsewhere.
        bool moveFile(const juce::File& from, const juce::File& to, bool replace)
        {
            const std::string source = from.getFullPathName().toStdString();
            const std::string target = to.getFullPathName().toStdString();
            if (replace)
                return ::rename(source.c_str(), target.c_str()) == 0;
           #if JUCE_MAC
            return ::renamex_np(source.c_str(), target.c_str(), RENAME_EXCL) == 0;
           #else
            if (::link(source.c_str(), target.c_str()) != 0)
                return false;
            ::unlink(source.c_str());
            return true;
           #endif
        }

        // The file's data to the disk itself: F_FULLFSYNC on macOS (fsync there only reaches the drive's cache), as
        // FlushFileBuffers does on Windows; fsync where that is missing.
        bool flushToDisk(int fd)
        {
           #if defined(F_FULLFSYNC)
            if (::fcntl(fd, F_FULLFSYNC) == 0)
                return true;
           #endif
            return ::fsync(fd) == 0;
        }
#endif

#if JUCE_WINDOWS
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
#else
        // Writes the text to a temporary file beside the target, flushed to disk, and renames it over the target.
        bool writeAtomically(const juce::File& target, const juce::String& text, juce::String& error)
        {
            const juce::File folder = target.getParentDirectory();
            if (!folder.isDirectory() && !folder.createDirectory().wasOk())
            {
                error = "could not create " + folder.getFullPathName();
                return false;
            }
            const juce::File temporary = target.getSiblingFile(
                target.getFileName() + ".tmp-" + juce::String(static_cast<int>(getpid())) + "-"
                + juce::String::toHexString(static_cast<juce::pointer_sized_int>(
                    reinterpret_cast<juce::pointer_sized_int>(juce::Thread::getCurrentThreadId()))));
            const std::string temporaryPath = temporary.getFullPathName().toStdString();
            const int fd = ::open(temporaryPath.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
            if (fd < 0)
            {
                error = "could not create " + temporary.getFullPathName() + ": " + errnoText(errno);
                return false;
            }
            const std::string utf8 = text.toStdString();
            std::size_t at = 0;
            bool written = true;
            while (written && at < utf8.size())
            {
                const ssize_t n = ::write(fd, utf8.data() + at, utf8.size() - at);
                if (n < 0 && errno == EINTR)
                    continue;
                if (n <= 0)
                    written = false;
                else
                    at += static_cast<std::size_t>(n);
            }
            written = written && flushToDisk(fd);
            int e = written ? 0 : errno;
            ::close(fd);
            if (written && !moveFile(temporary, target, true))
            {
                written = false;
                e = errno;
            }
            if (!written)
            {
                error = "could not write " + target.getFullPathName() + ": " + errnoText(e);
                ::unlink(temporaryPath.c_str());
                return false;
            }
            return true;
        }
#endif
    }

    juce::File SettingsStore::defaultFile()
    {
       #if JUCE_MAC
        // JUCE's user application data folder is ~/Library on macOS; settings belong in Application Support.
        return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
            .getChildFile("Application Support")
            .getChildFile("Spool")
            .getChildFile("settings.json");
       #else
        return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
            .getChildFile("Spool")
            .getChildFile("settings.json");
       #endif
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
       #if JUCE_WINDOWS
        const NamedLock lock(mutexName_, lockTimeoutMs_);
        if (!lock.locked())
        {
            setError(lock.error());
            return juce::var(new juce::DynamicObject());
        }
       #endif
        // Off Windows a read takes no lock: a rename never meets an open file half-way there, so a reader sees the old
        // file or the new one whatever a writer does, and reading writes nothing (not even a lock file).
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
           #if JUCE_WINDOWS
            setError("could not read " + file_.getFullPathName() + " or move it aside (error "
                     + juce::String((int) GetLastError()) + ")");
           #else
            setError("could not read " + file_.getFullPathName() + " or move it aside: " + errnoText(errno));
           #endif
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
