// The counting allocator (see alloc_counter.h): every form of the global operator new and delete is replaced, so
// nothing reaches the C runtime's own versions, and an allocation is counted when the calling thread has an
// AllocationCounter alive. The counters are thread_local and constant-initialised, so reading them inside
// operator new needs no allocation and no lock.

#include "alloc_counter.h"

#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <new>
#if defined(_WIN32)
#include <malloc.h>
#endif

namespace
{
    thread_local int tCounting = 0; // AllocationCounters alive on this thread
    thread_local std::uint64_t tAllocations = 0;
    thread_local std::uint64_t tBytes = 0;

    void note(std::size_t size) noexcept
    {
        if (tCounting > 0)
        {
            ++tAllocations;
            tBytes += size;
        }
    }

    void* allocate(std::size_t size) noexcept
    {
        note(size);
        return std::malloc(size == 0 ? 1 : size);
    }

    void* allocateAligned(std::size_t size, std::align_val_t alignment) noexcept
    {
        note(size);
#if defined(_WIN32)
        return _aligned_malloc(size == 0 ? 1 : size, static_cast<std::size_t>(alignment));
#else
        // posix_memalign wants a power of two that is a multiple of sizeof(void*); its memory is freed with free.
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
}

namespace spool::test
{
    AllocationCounter::AllocationCounter() noexcept : allocations0_(tAllocations), bytes0_(tBytes)
    {
        ++tCounting;
    }

    AllocationCounter::~AllocationCounter()
    {
        --tCounting;
    }

    std::uint64_t AllocationCounter::allocations() const noexcept
    {
        return tAllocations - allocations0_;
    }

    std::uint64_t AllocationCounter::bytes() const noexcept
    {
        return tBytes - bytes0_;
    }
}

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
