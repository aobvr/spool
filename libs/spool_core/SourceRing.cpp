#include "spool_core/SourceRing.h"

#include <chrono>
#include <cstddef>
#include <new>
#include <stdexcept>
#include <utility>

#if defined(__APPLE__)
#include <pthread.h>
#endif

namespace spool
{
    namespace
    {
        // One channel: capacity slots and a guard zone either side, zero-filled. Writing every float touches every
        // page, so the audio thread never meets a page the system has not mapped yet (7.8).
        std::unique_ptr<float[]> zeroedChannel(std::int64_t capacity)
        {
            const auto size = static_cast<std::size_t>(capacity + 2 * SourceRing::kGuard);
            std::unique_ptr<float[]> channel(new float[size]);
            float* data = channel.get();
            for (std::size_t i = 0; i < size; ++i)
                data[i] = 0.0f;
            return channel;
        }
    }

    // ---- SourceRing ----

    SourceRing::SourceRing(std::int64_t capacityFrames)
        : capacity_(capacityFrames), builtOn_(std::this_thread::get_id())
    {
        if (capacityFrames < 2 * kGuard)
            throw std::invalid_argument("SourceRing: the capacity must be at least twice the guard zone");
        left_ = zeroedChannel(capacity_);
        right_ = zeroedChannel(capacity_);
    }

    void SourceRing::restart(std::int64_t nextIndex) noexcept
    {
        next_ = nextIndex;
        nextSlot_ = 0;
    }

    void SourceRing::push(float left, float right) noexcept
    {
        const std::int64_t slot = nextSlot_;
        float* const l = left_.get();
        float* const r = right_.get();
        l[kGuard + slot] = left;
        r[kGuard + slot] = right;
        // The mirrors: the first kGuard slots are copied after the end, the last kGuard before the start.
        if (slot < kGuard)
        {
            l[kGuard + capacity_ + slot] = left;
            r[kGuard + capacity_ + slot] = right;
        }
        if (slot >= capacity_ - kGuard)
        {
            l[slot - (capacity_ - kGuard)] = left;
            r[slot - (capacity_ - kGuard)] = right;
        }
        nextSlot_ = slot + 1 == capacity_ ? 0 : slot + 1;
        ++next_;
    }

    std::int64_t SourceRing::slotOf(std::int64_t index) const noexcept
    {
        // The slot of the next push is nextSlot_; index lies `back` pushes before it. Every read the engine makes is
        // within the capacity behind the write position, so one correction usually suffices; any other index is
        // still mapped consistently.
        const std::int64_t back = next_ - index;
        std::int64_t slot = nextSlot_ - back;
        if (slot >= 0 && slot < capacity_)
            return slot;
        slot %= capacity_;
        return slot < 0 ? slot + capacity_ : slot;
    }

    // ---- RingMailbox ----

    RingMailbox::~RingMailbox()
    {
        delete offered_.exchange(nullptr);
        delete returned_.exchange(nullptr);
    }

    void RingMailbox::offer(std::unique_ptr<SourceRing> ring)
    {
        // exchange: a ring displaced here was never taken, so the audio thread cannot be using it.
        delete offered_.exchange(ring.release(), std::memory_order_acq_rel);
    }

    bool RingMailbox::freeReturned()
    {
        SourceRing* ring = returned_.exchange(nullptr, std::memory_order_acq_rel);
        delete ring;
        return ring != nullptr;
    }

    bool RingMailbox::giveBack(SourceRing* ring) noexcept
    {
        // Only the audio thread fills this slot and only the other side empties it, so a free slot stays free
        // until this store.
        if (returned_.load(std::memory_order_acquire) != nullptr)
            return false;
        returned_.store(ring, std::memory_order_release);
        return true;
    }

    // ---- SourceRingWorker ----

    SourceRingWorker::SourceRingWorker(RingMailbox& mailbox) : mailbox_(mailbox), thread_([this] { run(); }) {}

    SourceRingWorker::~SourceRingWorker()
    {
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            stop_ = true;
        }
        wake_.notify_all();
        thread_.join();
    }

    void SourceRingWorker::request(std::int64_t capacityFrames)
    {
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            requested_ = capacityFrames > 0 ? capacityFrames : -1; // -1: a request that cannot be built
        }
        wake_.notify_all();
    }

    void SourceRingWorker::run()
    {
#if defined(__APPLE__)
        // macOS names only the calling thread. The Deck's fake-host scenarios find its threads by name there
        // (tests/fakehost/scenarios/deck_12_capture_end.cpp).
        pthread_setname_np("Spool ring");
#endif
        std::unique_lock<std::mutex> lock(mutex_);
        for (;;)
        {
            // Wake for a request or to stop, and every 100 ms to free a ring the audio thread handed back.
            wake_.wait_for(lock, std::chrono::milliseconds(100), [this] { return stop_ || requested_ != 0; });
            if (stop_)
                return;
            const std::int64_t frames = std::exchange(requested_, 0);
            lock.unlock();
            mailbox_.freeReturned();
            if (frames != 0)
            {
                try
                {
                    if (frames < 0)
                        throw std::invalid_argument("SourceRingWorker: no ring of that size");
                    mailbox_.offer(std::make_unique<SourceRing>(frames));
                    failed_.store(false, std::memory_order_release);
                    built_.fetch_add(1, std::memory_order_acq_rel);
                }
                catch (const std::exception&)
                {
                    // Out of memory, or a size the ring refuses: TAPE stays IDLE, and the window can say why.
                    failed_.store(true, std::memory_order_release);
                }
            }
            lock.lock();
        }
    }
}
