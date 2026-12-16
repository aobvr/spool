// The development builds' allocation counter (see AllocationCounter.h). Every form of the global operator new and
// delete is replaced, as in tests/core/alloc_counter.cpp, so nothing in the module reaches the C runtime's own
// versions. The per-thread depth is thread_local and constant-initialised, so checking it inside operator new needs no
// allocation and no lock.

#include "common/AllocationCounter.h"

#ifndef SPOOL_TEST_FEATURES
 #define SPOOL_TEST_FEATURES 0
#endif

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdlib>
#include <new>
#if defined(_WIN32)
#include <malloc.h>
#endif

namespace
{
    thread_local int scopeDepth = 0;
    std::atomic<std::uint64_t> counted{0};

   #if SPOOL_TEST_FEATURES
    void note() noexcept
    {
        if (scopeDepth > 0)
            counted.fetch_add(1, std::memory_order_relaxed);
    }

    void* allocate(std::size_t size) noexcept
    {
        note();
        return std::malloc(size == 0 ? 1 : size);
    }

    void* allocateAligned(std::size_t size, std::align_val_t alignment) noexcept
    {
        note();
       #if defined(_WIN32)
        return _aligned_malloc(size == 0 ? 1 : size, static_cast<std::size_t>(alignment));
       #else
        // posix_memalign wants a power of two that is a multiple of sizeof(void*); its memory is freed with free, as
        // libc++'s own aligned new does, so memory from either side can be freed by the other.
        void* p = nullptr;
        const std::size_t align = std::max(static_cast<std::size_t>(alignment), sizeof(void*));
        return posix_memalign(&p, align, size == 0 ? 1 : size) == 0 ? p : nullptr;
       #endif
    }

    void freeAligned(void* p) noexcept
    {
       #if defined(_WIN32)
        _aligned_free(p);
       #else
        std::free(p);
       #endif
    }
   #endif
}

namespace spool::common
{
    AllocationScope::AllocationScope() noexcept
    {
        ++scopeDepth;
    }

    AllocationScope::~AllocationScope()
    {
        --scopeDepth;
    }

    std::uint64_t countedAllocations() noexcept
    {
        return counted.load(std::memory_order_relaxed);
    }

    bool allocationCounterBuilt() noexcept
    {
        return SPOOL_TEST_FEATURES != 0;
    }
}

#if SPOOL_TEST_FEATURES

void* operator new(std::size_t size)
{
    if (void* p = allocate(size))
        return p;
    throw std::bad_alloc();
}

void* operator new[](std::size_t size)
{
    if (void* p = allocate(size))
        return p;
    throw std::bad_alloc();
}

void* operator new(std::size_t size, const std::nothrow_t&) noexcept
{
    return allocate(size);
}

void* operator new[](std::size_t size, const std::nothrow_t&) noexcept
{
    return allocate(size);
}

void* operator new(std::size_t size, std::align_val_t alignment)
{
    if (void* p = allocateAligned(size, alignment))
        return p;
    throw std::bad_alloc();
}

void* operator new[](std::size_t size, std::align_val_t alignment)
{
    if (void* p = allocateAligned(size, alignment))
        return p;
    throw std::bad_alloc();
}

void* operator new(std::size_t size, std::align_val_t alignment, const std::nothrow_t&) noexcept
{
    return allocateAligned(size, alignment);
}

void* operator new[](std::size_t size, std::align_val_t alignment, const std::nothrow_t&) noexcept
{
    return allocateAligned(size, alignment);
}

void operator delete(void* p) noexcept
{
    std::free(p);
}

void operator delete[](void* p) noexcept
{
    std::free(p);
}

void operator delete(void* p, std::size_t) noexcept
{
    std::free(p);
}

void operator delete[](void* p, std::size_t) noexcept
{
    std::free(p);
}

void operator delete(void* p, const std::nothrow_t&) noexcept
{
    std::free(p);
}

void operator delete[](void* p, const std::nothrow_t&) noexcept
{
    std::free(p);
}

void operator delete(void* p, std::align_val_t) noexcept
{
    freeAligned(p);
}

void operator delete[](void* p, std::align_val_t) noexcept
{
    freeAligned(p);
}

void operator delete(void* p, std::size_t, std::align_val_t) noexcept
{
    freeAligned(p);
}

void operator delete[](void* p, std::size_t, std::align_val_t) noexcept
{
    freeAligned(p);
}

void operator delete(void* p, std::align_val_t, const std::nothrow_t&) noexcept
{
    freeAligned(p);
}

void operator delete[](void* p, std::align_val_t, const std::nothrow_t&) noexcept
{
    freeAligned(p);
}

#endif
