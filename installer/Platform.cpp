#include "Platform.h"

#include <juce_cryptography/juce_cryptography.h>

#include <set>
#include <string>
#include <vector>

#if JUCE_WINDOWS
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #include <windows.h>
 #include <psapi.h>
 #include <shellapi.h>
#else
 #include <climits>
 #include <cstdlib>
 #include <fcntl.h>
 #include <libproc.h>
 #include <sys/file.h>
 #include <sys/stat.h>
 #include <sys/xattr.h>
 #include <unistd.h>
#endif

namespace spool::installer::platform
{
    namespace
    {
        // A program's name for people: "FL Studio (FL64.exe)", or the program's own name.
        juce::String programName(const juce::String& executable)
        {
            const juce::String file = juce::File::createFileWithoutCheckingPath(executable).getFileName();
            const juce::String lower = file.toLowerCase();
            if (lower == "fl64.exe" || lower == "fl.exe" || lower == "osxfl" || lower.startsWith("fl studio"))
                return "FL Studio (" + file + ")";
            if (lower.startsWith("ableton live") || lower == "live")
                return "Ableton Live (" + file + ")";
            if (lower.startsWith("reaper"))
                return "REAPER (" + file + ")";
            if (lower.startsWith("bitwig"))
                return "Bitwig Studio (" + file + ")";
            return file.isNotEmpty() ? file : juce::String("A program");
        }

       #if JUCE_WINDOWS
        struct FileId
        {
            DWORD volume = 0;
            DWORD high = 0;
            DWORD low = 0;
            bool operator==(const FileId& other) const noexcept
            {
                return volume == other.volume && high == other.high && low == other.low;
            }
        };

        // The file's identity on its volume, junctions and links followed; false when it cannot be opened.
        bool fileId(const wchar_t* path, FileId& id)
        {
            const HANDLE handle = CreateFileW(path, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                              nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
            if (handle == INVALID_HANDLE_VALUE)
                return false;
            BY_HANDLE_FILE_INFORMATION info{};
            const bool ok = GetFileInformationByHandle(handle, &info) != 0;
            CloseHandle(handle);
            if (ok)
                id = {info.dwVolumeSerialNumber, info.nFileIndexHigh, info.nFileIndexLow};
            return ok;
        }

        juce::StringArray windowsLoadedBy(const juce::Array<juce::File>& files)
        {
            juce::StringArray programs;
            if (files.isEmpty())
                return programs;
            std::vector<FileId> ids;
            std::set<juce::String> names;
            for (const auto& file : files)
            {
                FileId id;
                if (fileId(file.getFullPathName().toWideCharPointer(), id))
                {
                    ids.push_back(id);
                    names.insert(file.getFileName().toLowerCase());
                }
            }

            // Every process's modules: those named like one of the files, compared by identity.
            std::vector<DWORD> pids(4096);
            DWORD bytes = 0;
            if (EnumProcesses(pids.data(), static_cast<DWORD>(pids.size() * sizeof(DWORD)), &bytes) != 0)
            {
                pids.resize(bytes / sizeof(DWORD));
                const DWORD self = GetCurrentProcessId();
                for (const DWORD pid : pids)
                {
                    if (pid == 0 || pid == self)
                        continue;
                    const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_VM_READ, FALSE, pid);
                    if (process == nullptr)
                        continue;
                    std::vector<HMODULE> modules(1024);
                    DWORD needed = 0;
                    if (EnumProcessModulesEx(process, modules.data(), static_cast<DWORD>(modules.size() * sizeof(HMODULE)),
                                             &needed, LIST_MODULES_ALL)
                        != 0)
                    {
                        if (needed > modules.size() * sizeof(HMODULE))
                        {
                            modules.resize(needed / sizeof(HMODULE));
                            EnumProcessModulesEx(process, modules.data(), static_cast<DWORD>(modules.size() * sizeof(HMODULE)),
                                                 &needed, LIST_MODULES_ALL);
                        }
                        const std::size_t count = juce::jmin<std::size_t>(modules.size(), needed / sizeof(HMODULE));
                        bool hit = false;
                        for (std::size_t i = 0; i < count && !hit; ++i)
                        {
                            wchar_t path[2048] = {};
                            if (GetModuleFileNameExW(process, modules[i], path, 2048) == 0)
                                continue;
                            const juce::String modulePath(path);
                            if (names.count(juce::File::createFileWithoutCheckingPath(modulePath).getFileName().toLowerCase()) == 0)
                                continue;
                            FileId id;
                            if (fileId(path, id))
                                for (const auto& wanted : ids)
                                    hit = hit || wanted == id;
                        }
                        if (hit)
                        {
                            wchar_t image[2048] = {};
                            DWORD length = 2048;
                            const juce::String program = QueryFullProcessImageNameW(process, 0, image, &length) != 0
                                                             ? programName(juce::String(image))
                                                             : juce::String("Process " + juce::String(static_cast<int>(pid)));
                            programs.addIfNotAlreadyThere(program);
                        }
                    }
                    CloseHandle(process);
                }
            }

            // And each file must open for writing: that fails while any process maps it, even one whose modules this
            // process cannot read (another user's, or an elevated one).
            if (programs.isEmpty())
                for (const auto& file : files)
                {
                    const HANDLE handle = CreateFileW(file.getFullPathName().toWideCharPointer(), GENERIC_WRITE,
                                                      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                                      OPEN_EXISTING, 0, nullptr);
                    if (handle != INVALID_HANDLE_VALUE)
                    {
                        CloseHandle(handle);
                        continue;
                    }
                    const DWORD error = GetLastError();
                    if (error == ERROR_SHARING_VIOLATION || error == ERROR_USER_MAPPED_FILE || error == ERROR_LOCK_VIOLATION)
                    {
                        programs.add("A program that cannot be named (" + file.getFileName() + " is in use)");
                        break;
                    }
                }
            return programs;
        }

        juce::String quoteArgument(const juce::String& argument)
        {
            if (argument.isNotEmpty() && !argument.containsAnyOf(" \t\""))
                return argument;
            juce::String quoted = argument.replace("\"", "\\\"");
            if (quoted.endsWithChar('\\'))
                quoted << "\\";  // a backslash before the closing quote would escape it
            return "\"" + quoted + "\"";
        }
       #else
        // Runs a tool and returns what it printed. Its output is short (lsof's process numbers, codesign's verdict), so
        // the pipe never fills: the tool is waited for first, with a deadline that holds, and read after. exitCode is
        // -1 when it did not start or did not finish in time (and was killed).
        juce::String runAndRead(const juce::StringArray& command, int& exitCode, int timeoutMs)
        {
            juce::ChildProcess child;
            exitCode = -1;
            if (!child.start(command, juce::ChildProcess::wantStdOut | juce::ChildProcess::wantStdErr))
                return {};
            if (!child.waitForProcessToFinish(timeoutMs))
            {
                child.kill();
                return {};
            }
            exitCode = static_cast<int>(child.getExitCode());
            return child.readAllProcessOutput();
        }
       #endif
    }

    LoadedCheck loadedCheck()
    {
       #if JUCE_WINDOWS
        return [](const juce::Array<juce::File>& files) { return windowsLoadedBy(files); };
       #else
        return [](const juce::Array<juce::File>& files) {
            juce::StringArray programs;
            if (files.isEmpty())
                return programs;
            // lsof -t lists the processes that have any of the files open or mapped, one per line; it exits 1 with
            // none.
            juce::StringArray command{"/usr/sbin/lsof", "-t", "--"};
            for (const auto& file : files)
                command.add(file.getFullPathName());
            int exitCode = 0;
            const juce::String output = runAndRead(command, exitCode, 60000);
            if (exitCode != 0 && exitCode != 1)  // 1: none of the files is open anywhere
            {
                programs.add("A program that could not be checked (lsof " + juce::String(exitCode < 0 ? "did not finish" : "exited "
                                                                                   + juce::String(exitCode)) + ")");
                return programs;
            }
            const int self = static_cast<int>(getpid());
            for (const auto& line : juce::StringArray::fromLines(output))
            {
                const int pid = line.trim().getIntValue();
                if (pid <= 0 || pid == self || !line.trim().containsOnly("0123456789"))
                    continue;
                char name[2 * MAXCOMLEN + 1] = {};
                const juce::String program = proc_name(pid, name, sizeof name) > 0 ? programName(juce::String(name))
                                                                                    : "Process " + juce::String(pid);
                programs.addIfNotAlreadyThere(program);
            }
            return programs;
        };
       #endif
    }

    void prepareUnpackedFile(const juce::File& file, const juce::String& pathInBundle)
    {
       #if JUCE_WINDOWS
        juce::ignoreUnused(file, pathInBundle);
       #else
        const mode_t mode = pathInBundle.contains("/Contents/MacOS/") ? 0755 : 0644;
        ::chmod(file.getFullPathName().toRawUTF8(), mode);
        ::removexattr(file.getFullPathName().toRawUTF8(), "com.apple.quarantine", XATTR_NOFOLLOW);
       #endif
    }

    bool verifyBundleSignature(const juce::File& bundle, juce::String& error)
    {
       #if JUCE_WINDOWS
        juce::ignoreUnused(bundle, error);
        return true;
       #else
        int exitCode = 0;
        const juce::String output =
            runAndRead({"/usr/bin/codesign", "--verify", "--strict", bundle.getFullPathName()}, exitCode, 120000);
        if (exitCode == 0)
            return true;
        error = bundle.getFileName() + " does not pass codesign --verify: " + output.trim();
        return false;
       #endif
    }

    bool sameFolder(const juce::File& a, const juce::File& b)
    {
        if (a == b)
            return true;
       #if JUCE_WINDOWS
        FileId first;
        FileId second;
        return fileId(a.getFullPathName().toWideCharPointer(), first)
               && fileId(b.getFullPathName().toWideCharPointer(), second) && first == second;
       #else
        char first[PATH_MAX] = {};
        char second[PATH_MAX] = {};
        return ::realpath(a.getFullPathName().toRawUTF8(), first) != nullptr
               && ::realpath(b.getFullPathName().toRawUTF8(), second) != nullptr && juce::String(first) == juce::String(second);
       #endif
    }

    juce::File defaultFolder(const Product& product)
    {
       #if JUCE_WINDOWS
        const juce::String common =
            juce::SystemStats::getEnvironmentVariable("CommonProgramFiles", "C:\\Program Files\\Common Files");
        return juce::File(common).getChildFile("VST3").getChildFile(product.name);
       #else
        return juce::File::getSpecialLocation(juce::File::userHomeDirectory)
            .getChildFile("Library/Audio/Plug-Ins/VST3")
            .getChildFile(product.name);
       #endif
    }

    bool canWrite(const juce::File& folder)
    {
        juce::File existing = folder;
        while (!existing.isDirectory() && existing.getParentDirectory() != existing)
            existing = existing.getParentDirectory();
        if (!existing.isDirectory())
            return false;
       #if JUCE_WINDOWS
        const juce::File probe = existing.getChildFile(".spool-write-check-" + juce::Uuid().toString().substring(0, 8));
        const HANDLE handle = CreateFileW(probe.getFullPathName().toWideCharPointer(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                          FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
        if (handle == INVALID_HANDLE_VALUE)
            return false;
        CloseHandle(handle);
        return true;
       #else
        return ::access(existing.getFullPathName().toRawUTF8(), W_OK) == 0;
       #endif
    }

    bool isElevated()
    {
       #if JUCE_WINDOWS
        HANDLE token = nullptr;
        if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token) == 0)
            return false;
        TOKEN_ELEVATION elevation{};
        DWORD size = 0;
        const bool ok = GetTokenInformation(token, TokenElevation, &elevation, sizeof elevation, &size) != 0;
        CloseHandle(token);
        return ok && elevation.TokenIsElevated != 0;
       #else
        return false;
       #endif
    }

    bool restartElevated(const juce::StringArray& arguments, juce::String& error)
    {
       #if JUCE_WINDOWS
        juce::StringArray quoted;
        for (const auto& argument : arguments)
            quoted.add(quoteArgument(argument));
        const juce::String parameters = quoted.joinIntoString(" ");
        const juce::String program = juce::File::getSpecialLocation(juce::File::currentExecutableFile).getFullPathName();
        SHELLEXECUTEINFOW info{};
        info.cbSize = sizeof info;
        info.fMask = SEE_MASK_NOASYNC;
        info.lpVerb = L"runas";
        info.lpFile = program.toWideCharPointer();
        info.lpParameters = parameters.toWideCharPointer();
        info.nShow = SW_SHOWNORMAL;
        if (ShellExecuteExW(&info) != 0)
            return true;
        const DWORD code = GetLastError();
        error = code == ERROR_CANCELLED ? juce::String("Windows did not give permission.")
                                        : "Starting the installer with permission failed (Windows error "
                                              + juce::String(static_cast<int>(code)) + ").";
        return false;
       #else
        juce::ignoreUnused(arguments);
        error = "Not needed on this system.";
        return false;
       #endif
    }

    void scheduleDeleteAfterExit(const juce::File& program, const juce::File& folder)
    {
       #if JUCE_WINDOWS
        // cmd waits about three seconds (ping), by which time this process has exited, then deletes the program and
        // the folder if it is empty (rmdir never removes a folder with anything in it).
        // cmd.exe from the system folder, never %ComSpec%: this may run elevated.
        wchar_t system[MAX_PATH] = {};
        if (GetSystemDirectoryW(system, MAX_PATH) == 0)
            return;
        const juce::String shell = juce::File(juce::String(system)).getChildFile("cmd.exe").getFullPathName();
        juce::String command = "\"" + shell + "\" /d /c ping -n 4 127.0.0.1 >nul & del /f /q \"" + program.getFullPathName()
                               + "\" & rmdir \"" + folder.getFullPathName() + "\"";
        STARTUPINFOW startup{};
        startup.cb = sizeof startup;
        PROCESS_INFORMATION started{};
        const std::wstring text(command.toWideCharPointer());
        std::vector<wchar_t> line(text.begin(), text.end());
        line.push_back(0);  // CreateProcessW may write into the command line
        if (CreateProcessW(nullptr, line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW | DETACHED_PROCESS, nullptr,
                           nullptr, &startup, &started)
            != 0)
        {
            CloseHandle(started.hThread);
            CloseHandle(started.hProcess);
        }
       #else
        juce::ignoreUnused(program, folder);
       #endif
    }

    std::shared_ptr<RecordStore> recordStore(const Product& product, bool machine)
    {
       #if JUCE_WINDOWS
        return registryRecordStore(juce::String(machine ? "HKEY_LOCAL_MACHINE" : "HKEY_CURRENT_USER")
                                   + "\\Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\" + product.name);
       #else
        juce::ignoreUnused(machine);
        return fileRecordStore(juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
                                   .getChildFile("Application Support/Spool/installer")
                                   .getChildFile(product.name + ".json"));
       #endif
    }

    juce::File uninstallerFolder(const Product& product, bool machine)
    {
       #if JUCE_WINDOWS
        if (machine)
            return juce::File::getSpecialLocation(juce::File::globalApplicationsDirectory).getChildFile(product.name);
        return juce::File::getSpecialLocation(juce::File::windowsLocalAppData).getChildFile("Programs").getChildFile(product.name);
       #else
        juce::ignoreUnused(product, machine);
        return {};
       #endif
    }

    juce::File logFolder()
    {
        const juce::String override = juce::SystemStats::getEnvironmentVariable("SPOOL_LOG_DIR", {});
        if (juce::File::isAbsolutePath(override) && !isElevated())
            return juce::File(override);
       #if JUCE_WINDOWS
        return juce::File::getSpecialLocation(juce::File::windowsLocalAppData).getChildFile("Spool").getChildFile("logs");
       #else
        return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory).getChildFile("Logs").getChildFile("Spool");
       #endif
    }

    juce::String folderLockName(const juce::File& folder)
    {
        const juce::String key = folder.getFullPathName().toLowerCase();
        const juce::MemoryBlock hash = juce::SHA256(key.toRawUTF8(), key.getNumBytesAsUTF8()).getRawData();
        return "SpoolInstall-" + juce::String::toHexString(hash.getData(), 8, 0);
    }

    struct FolderLock::Impl
    {
       #if JUCE_WINDOWS
        HANDLE mutex = nullptr;
       #else
        int fd = -1;
       #endif
        bool held = false;
    };

    FolderLock::FolderLock(const juce::File& folder) : impl(std::make_unique<Impl>())
    {
       #if JUCE_WINDOWS
        const juce::String name = "Local\\" + folderLockName(folder);
        impl->mutex = CreateMutexW(nullptr, FALSE, name.toWideCharPointer());
        if (impl->mutex != nullptr)
        {
            const DWORD waited = WaitForSingleObject(impl->mutex, 0);
            impl->held = waited == WAIT_OBJECT_0 || waited == WAIT_ABANDONED;
        }
       #else
        // flock() on a file named after the folder: held per open file, so even two runs in one process exclude
        // each other, and the system lets go when a run dies.
        const juce::File file = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile(folderLockName(folder) + ".lock");
        impl->fd = ::open(file.getFullPathName().toRawUTF8(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
        impl->held = impl->fd >= 0 && ::flock(impl->fd, LOCK_EX | LOCK_NB) == 0;
       #endif
    }

    FolderLock::~FolderLock()
    {
       #if JUCE_WINDOWS
        if (impl->mutex != nullptr)
        {
            if (impl->held)
                ReleaseMutex(impl->mutex);
            CloseHandle(impl->mutex);
        }
       #else
        if (impl->fd >= 0)
            ::close(impl->fd);  // and with it the lock
       #endif
    }

    bool FolderLock::held() const noexcept
    {
        return impl->held;
    }
}
