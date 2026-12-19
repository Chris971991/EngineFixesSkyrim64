#include "dovakarn_pool_caps.h"

#include "settings.h"

#include <bit>

// Dovakarn (19/12/2026). Two physics mods we serve start a worker pool as big as the PC's logical CPU count, and neither
// has a setting for it:
// - CBPC (cbp.dll 1.7.3) links Microsoft's ConcRT. Its default scheduler gets one virtual processor per logical CPU and
//   every frame's parallel_for wakes all of them; they find nothing and sleep again. Measured (eng-explore, 19/12):
//   up to 3 cores of CPU, two thirds kernel time, with no bounce actor in sight.
// - FSMP (hdtsmp64.dll) links TBB. Its market is sized from governor::default_num_threads (65 workers on a 32-thread
//   PC), and they spin looking for work whenever an SMP actor is near (2 cores at the character stage).
// Both read their size from a static that is still empty when the DLL is mapped. An ntdll DLL-load notification fires
// after mapping and before the DLL's own start-up (CRT init), so the statics are written there:
// - CBPC: s_pDefaultSchedulerPolicy, read by SchedulerBase::GetDefaultScheduler when it creates the default scheduler
//   and copied with SchedulerPolicy::operator= (a 10-value bag). We point it at our own bag: the stock defaults with
//   MaxConcurrency set to our count.
// - FSMP: default_num_threads is a thread-safe function static; we store our count and mark its guard as done.
// Each is done only for the exact build read (image size, PE time stamp, and the instructions the two statics are read
// from); anything else is left as it ships and logged. Finding and measurements: Dovakarn local-tools\rea-findings\
// eng-explore-2026-12-19.md (sites, proof run) and eng-ef-2026-12-19.md (this build).
namespace Patches::DovakarnPoolCaps
{
    namespace
    {
        struct UnicodeString
        {
            USHORT Length, MaximumLength;
            PWSTR  Buffer;
        };
        struct DllLoaded
        {
            ULONG                Flags;
            const UnicodeString* FullDllName;
            const UnicodeString* BaseDllName;
            void*                DllBase;
            ULONG                SizeOfImage;
        };
        using NotifyFn = VOID(CALLBACK*)(ULONG, const DllLoaded*, PVOID);
        using RegisterFn = LONG(NTAPI*)(ULONG, NotifyFn, PVOID, PVOID*);
        using UnregisterFn = LONG(NTAPI*)(PVOID);
        constexpr ULONG kLoaded = 1;

        // What happened to one mod, written under the loader lock (plain values only), logged later
        enum class Outcome : int
        {
            kNotLoaded,
            kCapped,
            kOtherBuild,     // size, time stamp or code differs
            kAlreadySet,     // the static was not empty
            kNotNeeded,      // the cap is not below this PC's logical CPU count
            kLoadedTooEarly  // already loaded when we started watching
        };
        struct Mod
        {
            int           cap = 0;  // 0 = switched off
            Outcome       outcome = Outcome::kNotLoaded;
            std::uint32_t size = 0, stamp = 0;
        };
        Mod   g_cbpc, g_fsmp;
        int   g_cpus = 0;
        PVOID g_cookie = nullptr;

        // ConcRT's policy bag (10 values) and the SchedulerPolicy that points at it
        std::uint32_t g_bag[10]{};
        struct Policy
        {
            std::uint32_t* bag;
        } g_policy{ g_bag };

        bool Same(const std::uint8_t* a_at, std::initializer_list<std::uint8_t> a_want)
        {
            return std::memcmp(a_at, a_want.begin(), a_want.size()) == 0;
        }
        // Target of a RIP-relative instruction a_len bytes long whose last 4 bytes are the displacement
        std::uint8_t* RipTarget(std::uint8_t* a_insn, std::size_t a_len)
        {
            std::int32_t d;
            std::memcpy(&d, a_insn + a_len - 4, 4);
            return a_insn + a_len + d;
        }
        std::uint32_t TimeStamp(const std::uint8_t* a_base)
        {
            const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(a_base);
            const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(a_base + dos->e_lfanew);
            return nt->FileHeader.TimeDateStamp;
        }

        // cbp.dll 1.7.3 (sha256 dbcf06c9...0569): size 0x123000, time stamp 0x6ac2ab07
        void CapCbpc(std::uint8_t* a_base, ULONG a_size)
        {
            g_cbpc.size = a_size;
            g_cbpc.stamp = TimeStamp(a_base);
            if (g_cbpc.cap >= g_cpus) {
                g_cbpc.outcome = Outcome::kNotNeeded;
                return;
            }
            // GetDefaultScheduler +0x52: mov rcx,[s_pDefaultScheduler]; +0x74: mov rdx,[s_pDefaultSchedulerPolicy];
            // test rdx,rdx; je; lea rcx,[rsp+50h]; call SchedulerPolicy::operator= (+0x8fcc4, which copies 0x28 bytes)
            if (a_size != 0x123000 || g_cbpc.stamp != 0x6ac2ab07 ||
                !Same(a_base + 0x85d7a, { 0x48, 0x8B, 0x0D, 0xD7, 0x50, 0x08, 0x00, 0x48, 0x85, 0xC9 }) ||
                !Same(a_base + 0x85d9c, { 0x48, 0x8B, 0x15, 0xBD, 0x50, 0x08, 0x00, 0x48, 0x85, 0xD2, 0x74, 0x0A, 0x48, 0x8D, 0x4C, 0x24, 0x50, 0xE8, 0x12, 0x9F, 0x00, 0x00 }) ||
                !Same(a_base + 0x8fcc4, { 0x48, 0x8B, 0x02, 0x48, 0x8B, 0x11, 0x0F, 0x10, 0x00, 0x0F, 0x11, 0x02, 0x0F, 0x10, 0x48, 0x10, 0x0F, 0x11, 0x4A, 0x10, 0xF2, 0x0F, 0x10, 0x40, 0x20 })) {
                g_cbpc.outcome = Outcome::kOtherBuild;
                return;
            }
            // the stock policy values: kind, MaxConcurrency (-1 = every CPU), MinConcurrency, oversubscription, cache,
            // stack, priority, protocol, progress feedback, WinRT
            const auto* stock = reinterpret_cast<const std::uint32_t*>(a_base + 0xd3700);
            static constexpr std::uint32_t kStock[10]{ 0, 0xFFFFFFFFu, 1, 1, 8, 0, 0, 0, 1, 0 };
            auto** scheduler = reinterpret_cast<void**>(RipTarget(a_base + 0x85d7a, 7));
            auto** policy = reinterpret_cast<Policy**>(RipTarget(a_base + 0x85d9c, 7));
            if (std::memcmp(stock, kStock, sizeof kStock) != 0) {
                g_cbpc.outcome = Outcome::kOtherBuild;
                return;
            }
            if (*scheduler || *policy) {
                g_cbpc.outcome = Outcome::kAlreadySet;
                return;
            }
            std::memcpy(g_bag, kStock, sizeof g_bag);
            g_bag[1] = static_cast<std::uint32_t>(g_cbpc.cap);  // MaxConcurrency (MinConcurrency stays 1)
            *policy = &g_policy;
            g_cbpc.outcome = Outcome::kCapped;
        }

        // hdtsmp64.dll (sha256 ff9c7f3f...667f): size 0x41b000, time stamp 0x6a8f44a9
        void CapFsmp(std::uint8_t* a_base, ULONG a_size)
        {
            g_fsmp.size = a_size;
            g_fsmp.stamp = TimeStamp(a_base);
            if (g_fsmp.cap >= g_cpus) {
                g_fsmp.outcome = Outcome::kNotNeeded;
                return;
            }
            // tbb governor::default_num_threads (+0x1e0340): cmp [guard],eax; jg init; mov eax,[num_threads]; ... and the
            // init path's store: mov [num_threads],eax (+0x1e038c), so the static we write is the one it computes
            if (a_size != 0x41b000 || g_fsmp.stamp != 0x6a8f44a9 ||
                !Same(a_base + 0x1e035f, { 0x39, 0x05, 0x43, 0x51, 0x20, 0x00, 0x7F, 0x0B, 0x8B, 0x05, 0x37, 0x51, 0x20, 0x00 }) ||
                !Same(a_base + 0x1e038c, { 0x89, 0x05, 0x12, 0x51, 0x20, 0x00 })) {
                g_fsmp.outcome = Outcome::kOtherBuild;
                return;
            }
            auto* guard = reinterpret_cast<std::int32_t*>(RipTarget(a_base + 0x1e035f, 6));
            auto* num = reinterpret_cast<std::int32_t*>(RipTarget(a_base + 0x1e0367, 6));
            if (reinterpret_cast<std::uint8_t*>(num) != RipTarget(a_base + 0x1e038c, 6)) {
                g_fsmp.outcome = Outcome::kOtherBuild;
                return;
            }
            if (*guard != 0 || *num != 0) {
                g_fsmp.outcome = Outcome::kAlreadySet;
                return;
            }
            *num = g_fsmp.cap;
            *guard = INT_MIN;  // MSVC thread-safe statics: a guard at or below every thread's epoch (they start at INT_MIN) is done
            g_fsmp.outcome = Outcome::kCapped;
        }

        bool NameIs(const UnicodeString* a_name, std::wstring_view a_want)
        {
            if (!a_name || !a_name->Buffer || a_name->Length / sizeof(wchar_t) != a_want.size())
                return false;
            return ::CompareStringOrdinal(a_name->Buffer, static_cast<int>(a_want.size()), a_want.data(), static_cast<int>(a_want.size()), TRUE) == CSTR_EQUAL;
        }

        // Under the loader lock: no allocation, no logging, no loading
        VOID CALLBACK OnDllLoaded(ULONG a_reason, const DllLoaded* a_dll, PVOID)
        {
            if (a_reason != kLoaded || !a_dll || !a_dll->DllBase)
                return;
            auto* base = static_cast<std::uint8_t*>(a_dll->DllBase);
            if (g_cbpc.cap > 0 && g_cbpc.outcome == Outcome::kNotLoaded && NameIs(a_dll->BaseDllName, L"cbp.dll"))
                CapCbpc(base, a_dll->SizeOfImage);
            else if (g_fsmp.cap > 0 && g_fsmp.outcome == Outcome::kNotLoaded && NameIs(a_dll->BaseDllName, L"hdtsmp64.dll"))
                CapFsmp(base, a_dll->SizeOfImage);
        }

        std::string Describe(const char* a_what, const Mod& a_mod)
        {
            switch (a_mod.outcome) {
            case Outcome::kCapped:
                return fmt::format("{}: worker pool capped at {} threads (the game may use {} logical CPUs)", a_what, a_mod.cap, g_cpus);
            case Outcome::kOtherBuild:
                return fmt::format("{}: not the build this was written for (size {:#x}, time stamp {:#x}), left as it ships", a_what, a_mod.size, a_mod.stamp);
            case Outcome::kAlreadySet:
                return fmt::format("{}: its pool size was already set when it loaded, left as it ships", a_what);
            case Outcome::kNotNeeded:
                return fmt::format("{}: the cap ({}) is not below the game's {} logical CPUs, left as it ships", a_what, a_mod.cap, g_cpus);
            case Outcome::kLoadedTooEarly:
                return fmt::format("{}: already loaded before Engine Fixes, left as it ships", a_what);
            default:
                return fmt::format("{}: not loaded", a_what);
            }
        }
    }

    void Install()
    {
        g_cbpc.cap = std::max(0, Settings::Dovakarn::iCbpcThreads.GetValue());
        g_fsmp.cap = std::max(0, Settings::Dovakarn::iFsmpThreads.GetValue());
        if (g_cbpc.cap == 0 && g_fsmp.cap == 0)
            return;
        if (g_fsmp.cap == 1)
            g_fsmp.cap = 2;  // TBB's concurrency counts the calling thread: 1 would leave FSMP no worker at all
        // What the two pools would size themselves to: the CPUs this process may run on (its affinity), so a cap is
        // never above what they would have used
        g_cpus = static_cast<int>(::GetActiveProcessorCount(ALL_PROCESSOR_GROUPS));
        DWORD_PTR processMask = 0, systemMask = 0;
        if (::GetProcessAffinityMask(::GetCurrentProcess(), &processMask, &systemMask) && processMask)
            g_cpus = std::min(g_cpus, static_cast<int>(std::popcount(static_cast<std::uint64_t>(processMask))));
        if (g_cbpc.cap > 0 && ::GetModuleHandleW(L"cbp.dll"))
            g_cbpc.outcome = Outcome::kLoadedTooEarly;
        if (g_fsmp.cap > 0 && ::GetModuleHandleW(L"hdtsmp64.dll"))
            g_fsmp.outcome = Outcome::kLoadedTooEarly;
        const auto ntdll = ::GetModuleHandleW(L"ntdll.dll");
        const auto reg = ntdll ? reinterpret_cast<RegisterFn>(::GetProcAddress(ntdll, "LdrRegisterDllNotification")) : nullptr;
        const auto status = reg ? reg(0, OnDllLoaded, nullptr, &g_cookie) : -1;
        if (status != 0) {
            logger::warn("thread pool caps: could not watch DLL loads ({:#x}), CBPC and FSMP left as they ship"sv, static_cast<std::uint32_t>(status));
            g_cbpc.cap = g_fsmp.cap = 0;
            return;
        }
        logger::info("thread pool caps: watching for CBPC (cap {}) and FSMP (cap {}), {} logical CPUs"sv, g_cbpc.cap, g_fsmp.cap, g_cpus);
    }

    void Report()
    {
        if (!g_cookie)
            return;
        if (const auto ntdll = ::GetModuleHandleW(L"ntdll.dll"))
            if (const auto unreg = reinterpret_cast<UnregisterFn>(::GetProcAddress(ntdll, "LdrUnregisterDllNotification")))
                unreg(g_cookie);
        g_cookie = nullptr;
        if (g_cbpc.cap > 0)
            logger::info("thread pool caps: {}"sv, Describe("CBPC (cbp.dll)", g_cbpc));
        if (g_fsmp.cap > 0)
            logger::info("thread pool caps: {}"sv, Describe("FSMP (hdtsmp64.dll)", g_fsmp));
    }
}
