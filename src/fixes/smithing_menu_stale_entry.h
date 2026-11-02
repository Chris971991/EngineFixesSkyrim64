#pragma once

#include <cstring>
#include <vector>

// SmithingMenu::UpdateSmithingList (vfunc 02, AE ID 51360) rebuilds the recipe list after an
// item is tempered. It first destroys and frees the InventoryEntryData of every recipe, then,
// before the list is rebuilt, calls a function (AE +0x97) that updates the Scaleform UI. The UI
// can call back into the game synchronously, and that callback loads the 3D preview of the
// selected recipe, passing an entry that was freed a moment earlier
// (Inventory3DManager::LoadInventoryItem, AE ID 51757). Usually the freed memory still holds
// the old data and nothing happens; when it was reused, the smithing menu crashes.
//
// Fix: the entries are kept alive until that UI update has returned, then destroyed and freed
// exactly as the game would have. The three call sites are verified byte for byte first; if
// the code differs (another game version, or another mod patched it) nothing is installed.

namespace Fixes::SmithingMenuStaleEntry
{
    namespace detail
    {
#ifdef SKYRIM_AE
        inline constexpr REL::ID          kUpdateSmithingList{ 51360 };
        inline constexpr std::ptrdiff_t   kDtorCall = 0x6B;   // call InventoryEntryData::~InventoryEntryData
        inline constexpr std::ptrdiff_t   kFreeCall = 0x78;   // call operator delete(entry, 0x18)
        inline constexpr std::ptrdiff_t   kUpdateCall = 0x97; // call <UI update>(this, -1)

        // bytes right before each call (call opcode E8 included at the end)
        inline constexpr std::uint8_t kDtorPattern[] = { 0x48, 0x8B, 0xCF, 0xE8 };                                // mov rcx, rdi
        inline constexpr std::uint8_t kFreePattern[] = { 0xBA, 0x18, 0x00, 0x00, 0x00, 0x48, 0x8B, 0xCF, 0xE8 };  // mov edx, 18h; mov rcx, rdi
        inline constexpr std::uint8_t kUpdatePattern[] = { 0xBA, 0xFF, 0xFF, 0xFF, 0xFF, 0x48, 0x8B, 0xCB, 0xE8 }; // mov edx, -1; mov rcx, rbx
#endif

        inline REL::Relocation<void(void*)>              g_destroyEntry;
        inline REL::Relocation<void(void*, std::size_t)> g_freeEntry;
        inline REL::Relocation<void*(void*, std::int64_t, void*, void*)> g_updateUI;

        // Entries whose destruction is postponed. Only touched on the thread running the menu.
        inline std::vector<void*> g_pending;

        inline void DestroyLater(void* a_entry)
        {
            g_pending.push_back(a_entry);
        }

        inline void FreeLater(void*, std::size_t)
        {
            // freed together with its destruction, after the UI update
        }

        inline void* UpdateUIThenRelease(void* a_menu, std::int64_t a_index, void* a_r8, void* a_r9)
        {
            // take this rebuild's entries now: a nested rebuild during the UI update handles its own
            std::vector<void*> pending;
            pending.swap(g_pending);

            void* result = g_updateUI(a_menu, a_index, a_r8, a_r9);

            for (void* entry : pending) {
                g_destroyEntry(entry);
                g_freeEntry(entry, 0x18);
            }
            return result;
        }

        template <std::size_t N>
        inline bool Matches(std::uintptr_t a_call, const std::uint8_t (&a_pattern)[N])
        {
            const auto* bytes = reinterpret_cast<const std::uint8_t*>(a_call - (N - 1));
            return std::memcmp(bytes, a_pattern, N) == 0;
        }

        inline bool Install()
        {
#ifdef SKYRIM_AE
            const REL::Relocation<std::uintptr_t> function{ kUpdateSmithingList };
            const std::uintptr_t                  dtorCall = function.address() + kDtorCall;
            const std::uintptr_t                  freeCall = function.address() + kFreeCall;
            const std::uintptr_t                  updateCall = function.address() + kUpdateCall;

            if (!Matches(dtorCall, kDtorPattern) || !Matches(freeCall, kFreePattern) || !Matches(updateCall, kUpdatePattern)) {
                logger::warn("smithing menu stale entry fix: unexpected code in SmithingMenu::UpdateSmithingList (another mod patched it?), not installed"sv);
                return false;
            }

            g_pending.reserve(256);
            auto& trampoline = SKSE::GetTrampoline();
            g_destroyEntry = trampoline.write_call<5>(dtorCall, DestroyLater);
            g_freeEntry = trampoline.write_call<5>(freeCall, FreeLater);
            g_updateUI = trampoline.write_call<5>(updateCall, UpdateUIThenRelease);
            return true;
#else
            logger::info("smithing menu stale entry fix: not available for this game version yet"sv);
            return false;
#endif
        }
    }

    inline void Install()
    {
        if (detail::Install())
            logger::info("installed smithing menu stale entry fix"sv);
    }
}
