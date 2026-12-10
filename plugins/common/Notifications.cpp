#include "common/Notifications.h"

#include "common/Log.h"

#include <atomic>

namespace spool::common::notifications
{
    namespace
    {
        // One per module: every Deck instance in the process shares it.
        std::atomic<bool> renderNotificationFlag{false};
        static_assert(std::atomic<bool>::is_always_lock_free, "set from the audio thread");
    }

    void markRenderNotificationSeen() noexcept
    {
        renderNotificationFlag.store(true, std::memory_order_release);
    }

    bool renderNotificationSeen() noexcept
    {
        return renderNotificationFlag.load(std::memory_order_acquire);
    }

    void show(const juce::String& title, const juce::String& text)
    {
        Log::write("notification (shown as a Windows notification from MS3): " + title + ": " + text);
    }
}
