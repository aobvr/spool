#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <thread>
#include <type_traits>

namespace spool::common
{
    // A sequence lock for one writer and any number of readers (DESIGN 6.11: grouped values go through a sequence
    // lock). The writer is the audio thread publishing what it saw in a block; it never waits and never allocates.
    // A reader (the window's timer, a test) copies the value out and tries again while a write was under way, so it
    // always gets one consistent block's values.
    //
    // The value is held as relaxed atomic 64-bit words with fences around them (Boehm's sequence lock), so a reader
    // that races the writer reads stale or new words but is never a data race. Readers must not run on the audio
    // thread: a reader can spin (yielding) while the writer is part-way through a store.
    template <typename T>
    class SeqLock
    {
        static_assert(std::is_trivially_copyable_v<T>, "a sequence lock copies its value word by word");
        static_assert(std::is_default_constructible_v<T>);

        static constexpr std::size_t kWords = (sizeof(T) + sizeof(std::uint64_t) - 1) / sizeof(std::uint64_t);

    public:
        SeqLock() noexcept { store(T{}); }

        SeqLock(const SeqLock&) = delete;
        SeqLock& operator=(const SeqLock&) = delete;

        // The one writer at a time. Never waits.
        void store(const T& value) noexcept
        {
            std::uint64_t words[kWords] = {};
            std::memcpy(words, &value, sizeof(T));
            const std::uint64_t s = sequence_.load(std::memory_order_relaxed);
            sequence_.store(s + 1, std::memory_order_relaxed);
            std::atomic_thread_fence(std::memory_order_release);
            for (std::size_t i = 0; i < kWords; ++i)
                words_[i].store(words[i], std::memory_order_relaxed);
            sequence_.store(s + 2, std::memory_order_release);
        }

        // Any thread but the writer's. Returns the value of one completed store.
        [[nodiscard]] T load() const noexcept
        {
            std::uint64_t words[kWords];
            for (;;)
            {
                const std::uint64_t before = sequence_.load(std::memory_order_acquire);
                if ((before & 1u) != 0)
                {
                    std::this_thread::yield();
                    continue;
                }
                for (std::size_t i = 0; i < kWords; ++i)
                    words[i] = words_[i].load(std::memory_order_relaxed);
                std::atomic_thread_fence(std::memory_order_acquire);
                if (sequence_.load(std::memory_order_relaxed) == before)
                    break;
            }
            T value;
            std::memcpy(&value, words, sizeof(T));
            return value;
        }

        // How many stores have completed.
        [[nodiscard]] std::uint64_t stores() const noexcept { return sequence_.load(std::memory_order_acquire) / 2; }

    private:
        std::atomic<std::uint64_t> sequence_{0};
        std::array<std::atomic<std::uint64_t>, kWords> words_{};
    };
}
