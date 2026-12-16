#pragma once

#include <cstdint>

namespace spool::common
{
    // The allocation counter of development builds (PLAN 2.2: SPOOL_TEST_FEATURES brings "the allocation counter";
    // DESIGN 7.8 and 13.4 #17: zero allocations inside process).
    //
    // With SPOOL_TEST_FEATURES=1, AllocationCounter.cpp replaces the global operator new and delete of the plugin
    // module (each plugin DLL links the static C runtime, so this covers the module's own code and JUCE, and never
    // the host). On macOS the bundle keeps them unexported (cmake/SpoolPlugin.cmake), so the same holds for the
    // module's own code and JUCE; the C++ library is the system's dylib there, so allocations made inside its
    // out-of-line code are not counted. An allocation made on a thread while an AllocationScope is open on it is
    // counted. The processor opens
    // one around its processBlock, so the count is "allocations inside process": JUCE's wrapper around the call is
    // outside it, and so are the threads that build rings and prints.
    //
    // Scope of the count: operator new in all its forms (std containers, std::function, juce::String, new). Memory
    // taken straight from malloc (JUCE's HeapBlock, used by AudioBuffer and MidiBuffer) is not counted.
    //
    // Without SPOOL_TEST_FEATURES nothing is replaced, a scope does nothing and the count stays 0.
    class AllocationScope
    {
    public:
        AllocationScope() noexcept;
        ~AllocationScope();

        AllocationScope(const AllocationScope&) = delete;
        AllocationScope& operator=(const AllocationScope&) = delete;
    };

    // Allocations made inside scopes, on any thread, since the module was loaded.
    [[nodiscard]] std::uint64_t countedAllocations() noexcept;

    // Whether this build counts at all.
    [[nodiscard]] bool allocationCounterBuilt() noexcept;
}
