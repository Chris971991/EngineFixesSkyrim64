#include "allocator.h"
#include "last_freer.h"

#include <intrin.h>

#include <tbb/scalable_allocator.h>

// Dovakarn (cmake/ports/tbb/dovakarn-heap-guard.diff): told when the allocator finds memory that was written to after it was freed, or
// freed twice. The allocator carries on without that memory; the log line below is what names the writer.
using HeapDamageFn = void (*)(int a_kind, void* a_object, void* a_value, std::size_t a_objectSize);
extern "C" std::atomic<HeapDamageFn> dovHeapDamage;

// The Dovakarn client (SkyrimPlatform, PlayerCrashGuards.cpp) puts its own log's writer here, so a line also reaches the log that crash
// reports carry. Called inside the allocator: it must not allocate or free the game's memory.
static std::atomic<void (*)(const char* a_line)> g_heapDamageSink{ nullptr };
extern "C" __declspec(dllexport) void DovakarnHeapDamageSink(void (*a_sink)(const char* a_line)) { g_heapDamageSink.store(a_sink, std::memory_order_release); }

void Memory::Allocator::ToClientLog(const char* a_line)
{
    if (const auto sink = g_heapDamageSink.load(std::memory_order_acquire))
        sink(a_line);
}

// For the client's own crash guards: the code that last freed the block at this address, 0 when that is not known
extern "C" __declspec(dllexport) std::uintptr_t DovakarnLastFreer(const void* a_mem) { return Memory::LastFreer::Of(a_mem); }

namespace Memory::Allocator
{
    static std::string PlaceText(const void* a_at)
    {
        HMODULE module = nullptr;
        char    path[MAX_PATH]{};
        if (::GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, static_cast<const char*>(a_at), &module) &&
            ::GetModuleFileNameA(module, path, MAX_PATH)) {
            const std::string_view full(path);
            return fmt::format("{}+{:X}", full.substr(full.find_last_of('\\') + 1), reinterpret_cast<std::uintptr_t>(a_at) - reinterpret_cast<std::uintptr_t>(module));
        }
        return fmt::format("{}", a_at);
    }

    static std::string StackText()
    {
        void*       frames[14]{};
        const auto  count = ::RtlCaptureStackBackTrace(3, 14, frames, nullptr); // past this, OnHeapDamage and the allocator's report
        std::string text;
        for (std::uint16_t i = 0; i < count; ++i)
            text += " " + PlaceText(frames[i]);
        return text;
    }

    static void OnHeapDamage(int a_kind, void* a_object, void* a_value, std::size_t a_objectSize)
    {
        static std::atomic<int> reports{ 0 };
        if (reports.fetch_add(1) >= 40)
            return;
        const char* what = a_kind == 2 ? "freed twice" : "written to after it was freed";
        // what the memory holds now: the layout of the first 64 bytes names the kind of object still in use
        std::string held;
        const auto* words = static_cast<const std::uint64_t*>(a_object);
        for (std::size_t i = 0; i < std::min<std::size_t>(a_objectSize, 64) / sizeof(std::uint64_t); ++i)
            held += fmt::format(" {:016X}", words[i]);
        const auto freer = LastFreer::Of(a_object);
        const auto line = fmt::format("heap damage: a block of {} bytes at {} was {} (link {}); the game carries on without it. Holds:{} | Last freed by: {} | Found by:{}", a_objectSize, a_object, what, a_value, held, freer ? PlaceText(reinterpret_cast<const void*>(freer)) : "not known", StackText());
        logger::error("{}", line);
        spdlog::default_logger()->flush();
        if (const auto sink = g_heapDamageSink.load(std::memory_order_acquire))
            sink(line.c_str());
    }

    class CRTAllocator final : public IAllocator
    {
    public:
        [[nodiscard]] void* Allocate(std::size_t a_size) override
        {
            return malloc(a_size);
        }
        [[nodiscard]] void* AllocateAligned(std::size_t a_size, std::size_t a_alignment) override
        {
            return _aligned_malloc(a_size, a_alignment);
        }
        [[nodiscard]] void* Reallocate(void* a_oldMem, std::size_t a_newSize) override
        {
            return realloc(a_oldMem, a_newSize);
        }
        [[nodiscard]] void* ReallocateAligned(void* a_oldMem, std::size_t a_newSize, std::size_t a_alignment) override
        {
            return _aligned_realloc(a_oldMem, a_newSize, a_alignment);
        }
        size_t Size(void* a_mem) override
        {
            return _msize(a_mem);
        }
        void Deallocate(void* a_mem) override
        {
            free(a_mem);
        }
        void DeallocateAligned(void* a_mem) override
        {
            _aligned_free(a_mem);
        }
        void ReplaceImports() override
        {
            logger::info("imports not replaced as they already use the CRT allocator"sv);
        }
    };

    // The exe's own calls to the C library's free
    static void ImportedFree(void* a_mem)
    {
        LastFreer::Note(a_mem, _ReturnAddress());
        scalable_free(a_mem);
    }
    static void ImportedAlignedFree(void* a_mem)
    {
        LastFreer::Note(a_mem, _ReturnAddress());
        scalable_aligned_free(a_mem);
    }

    class TBBAllocator final : public IAllocator
    {
    public:
        [[nodiscard]] void* Allocate(std::size_t a_size) override
        {
            return scalable_malloc(a_size);
        }
        [[nodiscard]] void* AllocateAligned(std::size_t a_size, std::size_t a_alignment) override
        {
            return scalable_aligned_malloc(a_size, a_alignment);
        }
        [[nodiscard]] void* Reallocate(void* a_oldMem, std::size_t a_newSize) override
        {
            return scalable_realloc(a_oldMem, a_newSize);
        }
        [[nodiscard]] void* ReallocateAligned(void* a_oldMem, std::size_t a_newSize, std::size_t a_alignment) override
        {
            return scalable_aligned_realloc(a_oldMem, a_newSize, a_alignment);
        }
        size_t Size(void* a_mem) override
        {
            return scalable_msize(a_mem);
        }
        void Deallocate(void* a_mem) override
        {
            return scalable_free(a_mem);
        }
        void DeallocateAligned(void* a_mem) override
        {
            return scalable_aligned_free(a_mem);
        }
        void ReplaceImports() override
        {
            SKSE::PatchIAT(scalable_calloc, "API-MS-WIN-CRT-HEAP-L1-1-0.DLL", "calloc");
            SKSE::PatchIAT(ImportedFree, "API-MS-WIN-CRT-HEAP-L1-1-0.DLL", "free");
            SKSE::PatchIAT(scalable_malloc, "API-MS-WIN-CRT-HEAP-L1-1-0.DLL", "malloc");
            SKSE::PatchIAT(scalable_msize, "API-MS-WIN-CRT-HEAP-L1-1-0.DLL", "_msize");
            SKSE::PatchIAT(ImportedAlignedFree, "API-MS-WIN-CRT-HEAP-L1-1-0.DLL", "_aligned_free");
            SKSE::PatchIAT(scalable_aligned_malloc, "API-MS-WIN-CRT-HEAP-L1-1-0.DLL", "_aligned_malloc");
            logger::info("imports replaced with tbb allocator functions");
        }
    };

    static IAllocator* _allocator;

    void SetAllocator(const AllocatorKind a_kind)
    {
        switch (a_kind) {
        case CRT:
            _allocator = new CRTAllocator();
            break;
        case TBB:
            _allocator = new TBBAllocator();
            dovHeapDamage.store(&OnHeapDamage, std::memory_order_release);
            break;
        }
    }

    IAllocator* GetAllocator() { return _allocator; }
}