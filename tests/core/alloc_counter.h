#pragma once

// The counting allocator of the core test executable (DESIGN 7.8, 13.3 "Real-time safety"; PLAN T1.07).
// alloc_counter.cpp replaces the global operator new and delete of spool_core_tests (bench_*.cpp files, which
// build spool_core_bench, do not get it) with versions that count every allocation made on a thread while an
// AllocationCounter is alive on that thread.
// Allocations on other threads (a ring worker, say) are not counted, so a test can show that process() itself
// never allocates while a worker builds a ring beside it.
//
//     spool::test::AllocationCounter counter;
//     engine.process(...);
//     CHECK(counter.allocations() == 0);

#include <cstdint>

namespace spool::test
{
    class AllocationCounter
    {
    public:
        AllocationCounter() noexcept;
        ~AllocationCounter();

        AllocationCounter(const AllocationCounter&) = delete;
        AllocationCounter& operator=(const AllocationCounter&) = delete;

        // Allocations and their bytes on this thread since the counter was made.
        [[nodiscard]] std::uint64_t allocations() const noexcept;
        [[nodiscard]] std::uint64_t bytes() const noexcept;

    private:
        std::uint64_t allocations0_;
        std::uint64_t bytes0_;
    };
}
