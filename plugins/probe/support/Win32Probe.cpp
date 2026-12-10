#include "Win32Probe.h"

#include "ProbeEvent.h"

#include <chrono>
#include <cstdio>

#ifndef NOMINMAX
 #define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
 #define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace spool::probe
{
    std::int64_t nowNs() noexcept
    {
        return std::chrono::duration_cast<std::chrono::nanoseconds> (
                   std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    std::uint32_t currentThreadId() noexcept
    {
        return static_cast<std::uint32_t> (::GetCurrentThreadId());
    }
}

namespace spool::probe::win32
{
    std::string toUtf8 (const std::wstring& text)
    {
        if (text.empty())
            return {};

        const auto size = ::WideCharToMultiByte (CP_UTF8, 0, text.data(), (int) text.size(), nullptr, 0, nullptr, nullptr);

        if (size <= 0)
            return {};

        std::string out ((std::size_t) size, '\0');
        ::WideCharToMultiByte (CP_UTF8, 0, text.data(), (int) text.size(), out.data(), size, nullptr, nullptr);
        return out;
    }

    std::uint32_t processId() noexcept
    {
        return static_cast<std::uint32_t> (::GetCurrentProcessId());
    }

    std::string executablePath()
    {
        std::wstring path (32768, L'\0');
        const auto length = ::GetModuleFileNameW (nullptr, path.data(), (DWORD) path.size());
        path.resize (length);
        return toUtf8 (path);
    }

    static std::wstring environmentVariable (const wchar_t* name)
    {
        std::wstring value (32768, L'\0');
        const auto length = ::GetEnvironmentVariableW (name, value.data(), (DWORD) value.size());

        if (length == 0 || length >= value.size())
            return {};

        value.resize (length);
        return value;
    }

    std::filesystem::path probeDirectory()
    {
        if (const auto overridden = environmentVariable (L"SPOOL_PROBE_DIR"); ! overridden.empty())
            return std::filesystem::path (overridden);

        const auto local = environmentVariable (L"LOCALAPPDATA");

        if (local.empty())
            return {};

        return std::filesystem::path (local) / L"Spool" / L"probe";
    }

    ThreadInfo describeThread (std::uint32_t threadId)
    {
        ThreadInfo info;
        const auto handle = ::OpenThread (THREAD_QUERY_LIMITED_INFORMATION, FALSE, (DWORD) threadId);

        if (handle == nullptr)
            return info;

        info.found = true;
        info.priority = ::GetThreadPriority (handle);

        // GetThreadDescription exists from Windows 10 1607; it is looked up so that the build does
        // not depend on the SDK's version guards.
        using GetDescription = HRESULT (WINAPI*) (HANDLE, PWSTR*);

        if (const auto kernel = ::GetModuleHandleW (L"kernel32.dll"))
        {
            if (const auto function = reinterpret_cast<GetDescription> (
                    reinterpret_cast<void*> (::GetProcAddress (kernel, "GetThreadDescription"))))
            {
                PWSTR text = nullptr;

                if (SUCCEEDED (function (handle, &text)) && text != nullptr)
                {
                    info.description = toUtf8 (text);
                    ::LocalFree (text);
                }
            }
        }

        ::CloseHandle (handle);
        return info;
    }

    namespace
    {
        struct WindowSearch
        {
            DWORD processId = 0;
            std::size_t maxCount = 0;
            std::vector<WindowInfo> found;
        };

        BOOL CALLBACK collectWindow (HWND window, LPARAM parameter)
        {
            auto& search = *reinterpret_cast<WindowSearch*> (parameter);

            DWORD owner = 0;
            const auto threadId = ::GetWindowThreadProcessId (window, &owner);

            if (owner != search.processId || ! ::IsWindowVisible (window))
                return TRUE;

            // InternalGetWindowText reads the stored title and sends no WM_GETTEXT, so it cannot
            // block on a busy main thread. Whether GetWindowText on the owning thread gives the
            // same text is measured by ownTopLevelWindowTitles() (M28).
            wchar_t title[512] {};
            const auto titleLength = ::InternalGetWindowText (window, title, (int) std::size (title));

            if (titleLength <= 0)
                return TRUE;

            wchar_t className[256] {};
            const auto classLength = ::GetClassNameW (window, className, (int) std::size (className));

            WindowInfo info;
            info.handle = (std::uint64_t) reinterpret_cast<std::uintptr_t> (window);
            info.threadId = (std::uint32_t) threadId;
            info.title = toUtf8 (std::wstring (title, (std::size_t) titleLength));
            info.className = toUtf8 (std::wstring (className, (std::size_t) (classLength > 0 ? classLength : 0)));
            info.visible = true;
            search.found.push_back (std::move (info));

            return search.found.size() < search.maxCount ? TRUE : FALSE;
        }

        struct OwnWindowSearch
        {
            std::size_t maxCount = 0;
            std::vector<WindowTitles> found;
        };

        BOOL CALLBACK collectOwnWindow (HWND window, LPARAM parameter)
        {
            auto& search = *reinterpret_cast<OwnWindowSearch*> (parameter);

            if (! ::IsWindowVisible (window))
                return TRUE;

            wchar_t stored[512] {};
            const auto storedLength = ::InternalGetWindowText (window, stored, (int) std::size (stored));

            // The window belongs to this thread (EnumThreadWindows), so WM_GETTEXT goes straight to
            // its window procedure, here: nothing waits on another thread.
            wchar_t answered[512] {};
            const auto answeredLength = ::GetWindowTextW (window, answered, (int) std::size (answered));

            if (storedLength <= 0 && answeredLength <= 0)
                return TRUE;

            wchar_t className[256] {};
            const auto classLength = ::GetClassNameW (window, className, (int) std::size (className));

            WindowTitles info;
            info.handle = (std::uint64_t) reinterpret_cast<std::uintptr_t> (window);
            info.className = toUtf8 (std::wstring (className, (std::size_t) (classLength > 0 ? classLength : 0)));
            info.stored = toUtf8 (std::wstring (stored, (std::size_t) (storedLength > 0 ? storedLength : 0)));
            info.answered = toUtf8 (std::wstring (answered, (std::size_t) (answeredLength > 0 ? answeredLength : 0)));
            search.found.push_back (std::move (info));

            return search.found.size() < search.maxCount ? TRUE : FALSE;
        }

        std::string formatTime (const SYSTEMTIME& time, bool utc)
        {
            char text[40];
            std::snprintf (text, sizeof (text), "%04u-%02u-%02uT%02u:%02u:%02u.%03u%s",
                           (unsigned) time.wYear, (unsigned) time.wMonth, (unsigned) time.wDay,
                           (unsigned) time.wHour, (unsigned) time.wMinute, (unsigned) time.wSecond,
                           (unsigned) time.wMilliseconds, utc ? "Z" : "");
            return text;
        }
    }

    std::vector<WindowInfo> topLevelWindows (std::size_t maxCount)
    {
        WindowSearch search;
        search.processId = ::GetCurrentProcessId();
        search.maxCount = maxCount;

        if (maxCount > 0)
            ::EnumWindows (collectWindow, reinterpret_cast<LPARAM> (&search));

        return std::move (search.found);
    }

    std::vector<WindowTitles> ownTopLevelWindowTitles (std::size_t maxCount)
    {
        OwnWindowSearch search;
        search.maxCount = maxCount;

        if (maxCount > 0)
            ::EnumThreadWindows (::GetCurrentThreadId(), collectOwnWindow, reinterpret_cast<LPARAM> (&search));

        return std::move (search.found);
    }

    std::string localTimeText()
    {
        SYSTEMTIME time {};
        ::GetLocalTime (&time);
        return formatTime (time, false);
    }

    std::string utcTimeText()
    {
        SYSTEMTIME time {};
        ::GetSystemTime (&time);
        return formatTime (time, true);
    }
}
