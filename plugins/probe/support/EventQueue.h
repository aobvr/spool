#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <type_traits>

namespace spool::probe
{
    // A bounded multi-producer, single-consumer queue of plain records (D. Vyukov's bounded queue).
    //
    // Any thread may push, the audio thread included: a push is a compare-and-swap loop on one
    // index and a copy into a cell, with no allocation, no lock and no system call. When the queue
    // is full the record is dropped and push returns false; the caller counts the loss. Only the
    // owning writer thread pops.
    //
    // Two pushes made by one thread come out in the order they were made. Records from different
    // threads interleave in the order their pushes won the index.
    template <typename T>
    class EventQueue
    {
        static_assert (std::is_trivially_copyable_v<T>);

    public:
        // capacity must be a power of two.
        explicit EventQueue (std::size_t capacity)
            : mask (capacity - 1), cells (std::make_unique<Cell[]> (capacity))
        {
            for (std::size_t i = 0; i < capacity; ++i)
                cells[i].sequence.store (i, std::memory_order_relaxed);
        }

        EventQueue (const EventQueue&) = delete;
        EventQueue& operator= (const EventQueue&) = delete;

        std::size_t capacity() const noexcept { return mask + 1; }

        bool push (const T& value) noexcept
        {
            auto position = enqueuePosition.load (std::memory_order_relaxed);
            Cell* cell = nullptr;

            for (;;)
            {
                cell = &cells[position & mask];
                const auto sequence = cell->sequence.load (std::memory_order_acquire);
                const auto difference = static_cast<std::intptr_t> (sequence) - static_cast<std::intptr_t> (position);

                if (difference == 0)
                {
                    if (enqueuePosition.compare_exchange_weak (position, position + 1, std::memory_order_relaxed))
                        break;
                }
                else if (difference < 0)
                {
                    return false; // full
                }
                else
                {
                    position = enqueuePosition.load (std::memory_order_relaxed);
                }
            }

            cell->value = value;
            cell->sequence.store (position + 1, std::memory_order_release);
            return true;
        }

        // Consumer only.
        bool pop (T& out) noexcept
        {
            auto& cell = cells[dequeuePosition & mask];
            const auto sequence = cell.sequence.load (std::memory_order_acquire);

            if (static_cast<std::intptr_t> (sequence) - static_cast<std::intptr_t> (dequeuePosition + 1) < 0)
                return false; // empty, or the next record is still being written

            out = cell.value;
            cell.sequence.store (dequeuePosition + mask + 1, std::memory_order_release);
            ++dequeuePosition;
            return true;
        }

    private:
        struct Cell
        {
            std::atomic<std::size_t> sequence { 0 };
            T value {};
        };

        // The producers' and the consumer's indices are kept a cache line apart.
        const std::size_t mask;
        std::unique_ptr<Cell[]> cells;
        char padding0[64] {};
        std::atomic<std::size_t> enqueuePosition { 0 };
        char padding1[64] {};
        std::size_t dequeuePosition = 0;
    };

    // A single-producer, single-consumer ring of interleaved float frames, for the capture WAV.
    // The audio thread pushes whole blocks (all or nothing) and the writer thread pops. Lock-free;
    // the storage is allocated once, by the constructor.
    class AudioFifo
    {
    public:
        // capacityFloats must be a power of two.
        explicit AudioFifo (std::size_t capacityFloats)
            : mask (capacityFloats - 1), data (std::make_unique<float[]> (capacityFloats))
        {
        }

        AudioFifo (const AudioFifo&) = delete;
        AudioFifo& operator= (const AudioFifo&) = delete;

        std::size_t capacity() const noexcept { return mask + 1; }

        // Producer: writes count floats, or nothing if they do not fit.
        bool push (const float* values, std::size_t count) noexcept
        {
            const auto w = writePosition.load (std::memory_order_relaxed);
            const auto r = readPosition.load (std::memory_order_acquire);

            if (count > capacity() - (w - r))
                return false;

            for (std::size_t i = 0; i < count; ++i)
                data[(w + i) & mask] = values[i];

            writePosition.store (w + count, std::memory_order_release);
            return true;
        }

        // Producer: writes the count floats fill(0) .. fill(count - 1), or nothing if they do not
        // fit. Used to interleave channels without a scratch buffer.
        template <typename Fill>
        bool pushWith (std::size_t count, Fill&& fill) noexcept
        {
            const auto w = writePosition.load (std::memory_order_relaxed);
            const auto r = readPosition.load (std::memory_order_acquire);

            if (count > capacity() - (w - r))
                return false;

            for (std::size_t i = 0; i < count; ++i)
                data[(w + i) & mask] = fill (i);

            writePosition.store (w + count, std::memory_order_release);
            return true;
        }

        // Consumer: copies up to maxCount floats, returns how many.
        std::size_t pop (float* out, std::size_t maxCount) noexcept
        {
            const auto r = readPosition.load (std::memory_order_relaxed);
            const auto w = writePosition.load (std::memory_order_acquire);
            const auto available = w - r;
            const auto count = available < maxCount ? available : maxCount;

            for (std::size_t i = 0; i < count; ++i)
                out[i] = data[(r + i) & mask];

            readPosition.store (r + count, std::memory_order_release);
            return count;
        }

        // Consumer: floats waiting.
        std::size_t available() const noexcept
        {
            return writePosition.load (std::memory_order_acquire) - readPosition.load (std::memory_order_relaxed);
        }

    private:
        const std::size_t mask;
        std::unique_ptr<float[]> data;
        char padding0[64] {};
        std::atomic<std::size_t> writePosition { 0 };
        char padding1[64] {};
        std::atomic<std::size_t> readPosition { 0 };
    };
}
