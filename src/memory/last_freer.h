#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>

// Dovakarn: who freed a block last. When freed memory turns out to have been written to, the code that freed it names the kind of object
// whose old pointer is still in use: Skyrim frees most objects from their own class's destructor. One store per free into a fixed table,
// beside the memory and never in it, so nothing the game reads changes. A later free 16 MB (or a multiple) away takes the entry over;
// the upper part of the address kept with it tells that apart, and the answer is then "not known", never a wrong one.
// Standalone: test\heap_guard_test.cpp runs it as it is
namespace Memory::LastFreer
{
    inline constexpr std::size_t kEntries = std::size_t{ 1 } << 20;
    inline constexpr std::uintptr_t kCallerMask = 0xFFFF'FFFF'FFFF;
    inline std::atomic<std::uint64_t> g_entries[kEntries];

    inline std::uint64_t TagOf(std::uintptr_t a_at) { return (a_at >> 24) << 48; }

    inline void Note(const void* a_mem, const void* a_caller) noexcept
    {
        const auto at = reinterpret_cast<std::uintptr_t>(a_mem);
        g_entries[(at >> 4) & (kEntries - 1)].store(TagOf(at) | (reinterpret_cast<std::uintptr_t>(a_caller) & kCallerMask), std::memory_order_relaxed);
    }

    inline std::uintptr_t Of(const void* a_mem) noexcept
    {
        const auto at = reinterpret_cast<std::uintptr_t>(a_mem);
        const auto entry = g_entries[(at >> 4) & (kEntries - 1)].load(std::memory_order_relaxed);
        return (entry & ~kCallerMask) == TagOf(at) ? entry & kCallerMask : 0;
    }
}
