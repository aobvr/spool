// The counting allocator itself (alloc_counter.h): it must see allocations on its own thread, or a "zero
// allocations in process()" check would prove nothing, and it must not see other threads'.

#include "alloc_counter.h"

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <thread>
#include <vector>

namespace
{
    std::vector<int>* volatile gKeep = nullptr;
}

TEST_CASE("Counting allocator: counts this thread's allocations and only while it lives", "[realtime]")
{
    std::uint64_t inside = 0;
    {
        spool::test::AllocationCounter counter;
        auto* v = new std::vector<int>(100); // two allocations: the vector and its storage
        gKeep = v;
        delete gKeep;
        gKeep = nullptr;
        inside = counter.allocations();
        CHECK(counter.bytes() >= 100 * sizeof(int));

        // Another thread's allocations are not counted here.
        std::uint64_t before = counter.allocations();
        std::thread worker([] {
            auto* w = new std::vector<int>(1000);
            gKeep = w;
            delete gKeep;
            gKeep = nullptr;
        });
        const std::uint64_t afterStart = counter.allocations(); // std::thread allocates its start-up state here
        worker.join();
        CHECK(counter.allocations() == afterStart);
        CHECK(afterStart >= before);
    }
    CHECK(inside == 2);

    spool::test::AllocationCounter later;
    CHECK(later.allocations() == 0);
}
