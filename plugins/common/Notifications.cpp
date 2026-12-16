#include "common/Notifications.h"

#include "common/Log.h"

#include <juce_events/juce_events.h>

#include <atomic>
#include <iterator>
#include <set>
#include <string>

#if JUCE_WINDOWS
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #include <windows.h>
 #include <shellapi.h>
 #pragma comment(lib, "shell32.lib")
 #pragma comment(lib, "user32.lib")
#endif

namespace spool::common::notifications
{
    namespace
    {
        // One per module: every Deck instance in the process shares it.
        std::atomic<bool> renderNotificationFlag{false};
        static_assert(std::atomic<bool>::is_always_lock_free, "set from the audio thread");

       #if SPOOL_TEST_FEATURES
        ShellCall shellForTest = nullptr;
        int removeAfterForTest = 0;
       #endif

       #if JUCE_WINDOWS
        int removeAfterMs()
        {
           #if SPOOL_TEST_FEATURES
            if (removeAfterForTest > 0)
                return removeAfterForTest;
           #endif
            return kRemoveAfterMs;
        }
       #endif

       #if JUCE_WINDOWS
        constexpr UINT kCallbackMessage = WM_APP + 0x5A1;
        constexpr UINT_PTR kRemoveTimerBase = 0x5A10000;

        BOOL callShell(DWORD message, NOTIFYICONDATAW* data)
        {
           #if SPOOL_TEST_FEATURES
            if (shellForTest != nullptr)
                return shellForTest(message, data) != 0 ? TRUE : FALSE;
           #endif
            return Shell_NotifyIconW(message, data);
        }

        // The wide forms of MAKEINTATOM and IDI_WARNING (the plugin builds without UNICODE defined).
        LPCWSTR atomName(ATOM atom) noexcept
        {
            return reinterpret_cast<LPCWSTR>(static_cast<ULONG_PTR>(atom));
        }

        constexpr WORD kWarningIcon = 32515;  // IDI_WARNING

        HINSTANCE thisModule()
        {
            HMODULE module = nullptr;
            GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               reinterpret_cast<LPCWSTR>(&thisModule), &module);
            return module;
        }

        void copyText(wchar_t* destination, std::size_t capacity, const juce::String& text)
        {
            // The shell's fields are fixed arrays; a longer text is cut, with an ellipsis.
            const std::wstring wide = text.toWideCharPointer();
            std::wstring cut = wide.size() < capacity ? wide : wide.substr(0, capacity - 2) + std::wstring(1, static_cast<wchar_t>(0x2026));
            wcsncpy_s(destination, capacity, cut.c_str(), _TRUNCATE);
        }

        // The hidden message-only window the module owns (8.8). Made at the first notification on the message thread
        // and destroyed at JUCE's shutdown (the last plugin instance going), on the same thread, with any icon still
        // shown: its window procedure lives in this module, so nothing may outlive it.
        class NotifyWindow final : public juce::DeletedAtShutdown
        {
        public:
            static NotifyWindow* get()
            {
                if (instance == nullptr)
                    instance = new NotifyWindow();
                return instance->window != nullptr ? instance : nullptr;
            }

            static NotifyWindow* existing() noexcept { return instance; }

            ~NotifyWindow() override
            {
                for (const UINT id : std::set<UINT>(shown))
                    remove(id);
                if (window != nullptr)
                    DestroyWindow(window);
                if (classAtom != 0)
                    UnregisterClassW(atomName(classAtom), thisModule());
                instance = nullptr;
            }

            bool add(const juce::String& title, const juce::String& text)
            {
                const UINT id = ++nextId;
                NOTIFYICONDATAW data{};
                data.cbSize = sizeof(data);
                data.hWnd = window;
                data.uID = id;
                data.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_INFO | NIF_SHOWTIP;
                data.uCallbackMessage = kCallbackMessage;
                data.hIcon = LoadIconW(nullptr, MAKEINTRESOURCEW(kWarningIcon));
                copyText(data.szTip, std::size(data.szTip), "Spool Deck: " + title);
                copyText(data.szInfoTitle, std::size(data.szInfoTitle), "Spool Deck: " + title);
                copyText(data.szInfo, std::size(data.szInfo), text);
                data.dwInfoFlags = NIIF_WARNING | NIIF_NOSOUND;
                if (!callShell(NIM_ADD, &data))
                    return false;
                data.uVersion = NOTIFYICON_VERSION_4;
                callShell(NIM_SETVERSION, &data);
                shown.insert(id);
                SetTimer(window, kRemoveTimerBase + id, static_cast<UINT>(removeAfterMs()), nullptr);
                return true;
            }

            void remove(UINT id)
            {
                if (shown.erase(id) == 0)
                    return;
                KillTimer(window, kRemoveTimerBase + id);
                NOTIFYICONDATAW data{};
                data.cbSize = sizeof(data);
                data.hWnd = window;
                data.uID = id;
                callShell(NIM_DELETE, &data);
            }

            [[nodiscard]] HWND handle() const noexcept { return window; }
            [[nodiscard]] int count() const noexcept { return static_cast<int>(shown.size()); }

        private:
            NotifyWindow()
            {
                const juce::String className = "SpoolNotify" + juce::String::toHexString(static_cast<juce::pointer_sized_int>(
                                                                    reinterpret_cast<std::uintptr_t>(this)));
                WNDCLASSEXW wc{};
                wc.cbSize = sizeof(wc);
                wc.lpfnWndProc = &NotifyWindow::procedure;
                wc.hInstance = thisModule();
                wc.lpszClassName = className.toWideCharPointer();
                classAtom = RegisterClassExW(&wc);
                if (classAtom == 0)
                    return;
                window = CreateWindowExW(0, atomName(classAtom), L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, thisModule(), nullptr);
                if (window != nullptr)
                    SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
            }

            static LRESULT CALLBACK procedure(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
            {
                auto* self = reinterpret_cast<NotifyWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
                if (self != nullptr && message == kCallbackMessage)
                {
                    // NOTIFYICON_VERSION_4: the event in LOWORD(lParam), the icon's ID in HIWORD(lParam).
                    const UINT event = LOWORD(lParam);
                    if (event == NIN_BALLOONTIMEOUT || event == NIN_BALLOONUSERCLICK || event == NIN_BALLOONHIDE)
                        self->remove(HIWORD(lParam));
                    return 0;
                }
                if (self != nullptr && message == WM_TIMER && wParam > kRemoveTimerBase)
                {
                    self->remove(static_cast<UINT>(wParam - kRemoveTimerBase));
                    return 0;
                }
                return DefWindowProcW(hwnd, message, wParam, lParam);
            }

            static inline NotifyWindow* instance = nullptr;
            ATOM classAtom = 0;
            HWND window = nullptr;
            UINT nextId = 0;
            std::set<UINT> shown;

            JUCE_DECLARE_NON_COPYABLE(NotifyWindow)
        };
       #endif
    }

    void markRenderNotificationSeen() noexcept
    {
        renderNotificationFlag.store(true, std::memory_order_release);
    }

    bool renderNotificationSeen() noexcept
    {
        return renderNotificationFlag.load(std::memory_order_acquire);
    }

    Route routeFor(const juce::String& executableName, const juce::String& setting)
    {
        const juce::String wanted = setting.trim().toLowerCase();
        if (wanted == "log")
            return Route::Log;
        if (wanted == "shell")
            return Route::Shell;
        const juce::String name = juce::File::createFileWithoutCheckingPath(executableName).getFileNameWithoutExtension().toLowerCase();
        // osxflfakehost: the fake host's FL-flavoured program on macOS, where JUCE knows FL by "OsxFL" in the name.
        if (name.startsWith("spool_") || name == "flfakehost" || name == "osxflfakehost" || name == "validator"
            || name == "pluginval")
            return Route::Log;
        return Route::Shell;
    }

    Route route()
    {
        return routeFor(juce::File::getSpecialLocation(juce::File::hostApplicationPath).getFileName(),
                        juce::SystemStats::getEnvironmentVariable("SPOOL_NOTIFICATIONS", {}));
    }

    void show(const juce::String& title, const juce::String& text)
    {
        bool viaShell = route() == Route::Shell;
       #if SPOOL_TEST_FEATURES
        viaShell = viaShell || shellForTest != nullptr;
       #endif
        const bool onMessageThread = juce::MessageManager::existsAndIsCurrentThread();
        bool shown = false;
       #if JUCE_WINDOWS
        if (viaShell && onMessageThread)
            if (auto* window = NotifyWindow::get())
                shown = window->add(title, text);
       #endif
       #if JUCE_WINDOWS
        Log::write("notification: " + title + ": " + text
                   + (shown ? juce::String(" (shown in Windows)")
                            : viaShell ? juce::String(onMessageThread ? " (Windows refused it)" : " (not on the message thread: log only)")
                                       : juce::String(" (log only in this program)")));
       #else
        // System notifications are Windows' (Shell_NotifyIcon) only so far. On macOS one would be posted as the host
        // (UNUserNotificationCenter), which needs the host's permission; until that is built a notification is this log
        // line, and the Deck window's note still tells the user.
        juce::ignoreUnused(shown);
        Log::write("notification: " + title + ": " + text
                   + (viaShell ? juce::String(onMessageThread ? " (macOS notifications are not built yet: log only)"
                                                              : " (not on the message thread: log only)")
                               : juce::String(" (log only in this program)")));
       #endif
    }

   #if SPOOL_TEST_FEATURES
    void setShellForTest(ShellCall call)
    {
        shellForTest = call;
    }

    void setRemoveAfterForTest(int milliseconds)
    {
        removeAfterForTest = milliseconds;
    }

    void* windowForTest()
    {
       #if JUCE_WINDOWS
        if (auto* window = NotifyWindow::existing())
            return window->handle();
       #endif
        return nullptr;
    }

    int iconsShownForTest()
    {
       #if JUCE_WINDOWS
        if (auto* window = NotifyWindow::existing())
            return window->count();
       #endif
        return 0;
    }

    unsigned int callbackMessageForTest()
    {
       #if JUCE_WINDOWS
        return kCallbackMessage;
       #else
        return 0;
       #endif
    }
   #endif
}
