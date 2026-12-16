#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <thread>

namespace spool
{
    // The Deck's ring (DESIGN 6.6.1, 6.12): stereo float, addressed by absolute input index, in one allocation
    // per channel with mirrored guard zones, so a reader never tests for the wrap.
    //
    // Each channel is laid out as
    //
    //     [ kGuard copies of the last kGuard slots | capacity slots | kGuard copies of the first kGuard slots ]
    //
    // so the pointer that left(i) returns may be read from i - kGuard to i + kGuard. The sinc reader reaches
    // ceil(W) + 1 samples either side of its position: 65 at the Deck's top rate of 2x, 129 at the reader's 4x
    // (SincReader::maxHalfWidth() + 1), and kGuard covers both.
    //
    // The ring holds the newest capacity() frames. Frames are appended with push(), at nextIndex(), which counts
    // up from the index given to restart(). A frame stays readable until capacity() newer ones have been pushed;
    // the owner keeps its reads inside that span (the corridor's far wall, 6.6.3).
    //
    // Construction allocates and zero-fills every page, which takes milliseconds for a 60 s ring: it runs on a
    // worker (SourceRingWorker), never on the audio thread. Everything else is noexcept, allocation-free and
    // lock-free.
    class SourceRing
    {
    public:
        static constexpr int kGuard = 256;

        // Throws std::invalid_argument when capacityFrames < 2 * kGuard, and std::bad_alloc when memory runs out.
        explicit SourceRing(std::int64_t capacityFrames);

        SourceRing(const SourceRing&) = delete;
        SourceRing& operator=(const SourceRing&) = delete;

        [[nodiscard]] std::int64_t capacity() const noexcept { return capacity_; }

        // The next push() stores index `nextIndex`. The stored frames keep their slots but no longer mean anything.
        void restart(std::int64_t nextIndex) noexcept;

        // Appends one frame at nextIndex() and advances it.
        void push(float left, float right) noexcept;

        [[nodiscard]] std::int64_t nextIndex() const noexcept { return next_; }

        // The oldest index still held: nextIndex() - capacity().
        [[nodiscard]] std::int64_t oldestIndex() const noexcept { return next_ - capacity_; }

        // Pointers to the frame of `index`, readable from index - kGuard to index + kGuard.
        [[nodiscard]] const float* left(std::int64_t index) const noexcept { return left_.get() + kGuard + slotOf(index); }
        [[nodiscard]] const float* right(std::int64_t index) const noexcept { return right_.get() + kGuard + slotOf(index); }

        // The thread that built the ring: tests check that a worker did (6.6.1).
        [[nodiscard]] std::thread::id builtOn() const noexcept { return builtOn_; }

    private:
        [[nodiscard]] std::int64_t slotOf(std::int64_t index) const noexcept;

        std::int64_t capacity_;
        std::unique_ptr<float[]> left_;
        std::unique_ptr<float[]> right_;
        std::int64_t next_ = 0;      // the index the next push stores
        std::int64_t nextSlot_ = 0;  // its slot
        std::thread::id builtOn_;
    };

    // The hand-over of a ring from the thread that builds it to the audio thread, and back for freeing (6.11:
    // large objects are built off the audio thread, published by pointer, and freed off the audio thread).
    //
    // Two single-slot atomic mailboxes. offer() and freeReturned() run on one non-audio thread at a time (the
    // ring worker, or the message thread); take(), giveBack() and canGiveBack() run on the audio thread. None of
    // them locks or allocates except offer() and freeReturned(), which free rings.
    class RingMailbox
    {
    public:
        RingMailbox() = default;
        ~RingMailbox(); // frees whatever is still waiting either way

        RingMailbox(const RingMailbox&) = delete;
        RingMailbox& operator=(const RingMailbox&) = delete;

        // Non-audio thread: publishes a ring. A ring offered earlier and not yet taken is displaced and freed here.
        void offer(std::unique_ptr<SourceRing> ring);

        // Non-audio thread: frees the ring the audio thread gave back, if any. Returns whether there was one.
        bool freeReturned();

        // Audio thread: whether a ring is waiting, and taking it (the caller owns it from then on).
        [[nodiscard]] bool hasOffer() const noexcept { return offered_.load(std::memory_order_acquire) != nullptr; }
        [[nodiscard]] SourceRing* take() noexcept { return offered_.exchange(nullptr, std::memory_order_acq_rel); }

        // Audio thread: whether the return slot is free, and handing a ring back into it. giveBack() returns false
        // and leaves the ring with the caller when the slot is still full.
        [[nodiscard]] bool canGiveBack() const noexcept { return returned_.load(std::memory_order_acquire) == nullptr; }
        bool giveBack(SourceRing* ring) noexcept;

        [[nodiscard]] bool hasReturned() const noexcept { return returned_.load(std::memory_order_acquire) != nullptr; }

    private:
        std::atomic<SourceRing*> offered_{nullptr};
        std::atomic<SourceRing*> returned_{nullptr};
    };

    // The worker that builds rings (6.6.1, 6.11): the Deck asks for a ring the first time TAPE is selected (and
    // again when its size or the sample rate changes); the worker allocates and page-touches it on its own thread
    // and offers it through the mailbox. It also frees the rings the audio thread hands back.
    //
    // One worker per plugin instance, owned and joined: the destructor stops the thread and joins it, after
    // finishing a ring it is building. Destroy it before the mailbox it serves. On macOS the thread is named
    // "Spool ring", as the Deck's other threads carry "Spool" names, so a test can find it among the process's.
    class SourceRingWorker
    {
    public:
        explicit SourceRingWorker(RingMailbox& mailbox);
        ~SourceRingWorker();

        SourceRingWorker(const SourceRingWorker&) = delete;
        SourceRingWorker& operator=(const SourceRingWorker&) = delete;

        // Any non-audio thread: build a ring of this many frames and offer it. A request not yet started is
        // replaced by a newer one.
        void request(std::int64_t capacityFrames);

        // How many rings were offered, and whether the last build failed (out of memory, or a bad size).
        [[nodiscard]] std::uint64_t built() const noexcept { return built_.load(std::memory_order_acquire); }
        [[nodiscard]] bool failed() const noexcept { return failed_.load(std::memory_order_acquire); }

    private:
        void run();

        RingMailbox& mailbox_;
        std::mutex mutex_;
        std::condition_variable wake_;
        std::int64_t requested_ = 0; // frames of the pending request; 0 for none
        bool stop_ = false;
        std::atomic<std::uint64_t> built_{0};
        std::atomic<bool> failed_{false};
        std::thread thread_; // last: started once everything above exists
    };
}
