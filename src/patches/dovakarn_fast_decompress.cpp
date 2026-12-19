#include "dovakarn_fast_decompress.h"

#include "dovakarn_inflate_core.h"

#include "settings.h"

// Dovakarn (19/12/2026). SkyrimSE.exe 1.6.1170 carries zlib 1.2.7 (2012) and an LZ4 frame decoder of the same era.
//
// - Plugin records: compressed records (NPC_, NAVM, LAND and more) are inflated by AE id 14032 in one call: a fresh
//   z_stream, the whole record in, the whole output buffer, inflate(strm, Z_NO_FLUSH), success only on Z_STREAM_END.
//   That is exactly libdeflate's whole-buffer shape, so that one call site goes to libdeflate (Eric Biggers, MIT),
//   which decodes the same data two to three times faster. Anything libdeflate does not finish (a record bigger than
//   its buffer, bad data) is handed to the game's own inflate unchanged, so the result is never worse than before.
// - Timing (bDecompressStats): every inflate call site and the archive (BSA) LZ4 frame decoder are timed, and each
//   loading screen logs how long it took and how much of it was spent decompressing, all threads and main thread.
//   bFastInflateAB alternates the game's inflate and libdeflate per loading screen, for an A/B in one game.
//
// Idea credit: Faster Decompression (Asciim0v, Nexus 174643); its code was not used.
namespace Patches::DovakarnFastDecompress
{
    namespace
    {
        using InflateFn = int (*)(ZStream*, int);
        using Lz4fDecompressFn = std::size_t (*)(void*, void*, std::size_t*, const void*, std::size_t*, const void*);

        InflateFn        g_inflate = nullptr;  // the game's inflate (AE id 56875)
        Lz4fDecompressFn g_lz4f = nullptr;     // the game's LZ4F_decompress (AE id 110000)

        std::atomic<bool> g_fast{ false };
        bool              g_stats = false;
        bool              g_ab = false;
        DWORD             g_mainThread = 0;

        // One decoder's running totals
        struct Totals
        {
            std::atomic<std::uint64_t> calls{ 0 }, bytesOut{ 0 }, ticks{ 0 }, mainTicks{ 0 }, fastCalls{ 0 }, fastFallbacks{ 0 };

            struct Snap
            {
                std::uint64_t calls, bytesOut, ticks, mainTicks, fastCalls, fastFallbacks;
            };
            Snap Take() const
            {
                return { calls.load(), bytesOut.load(), ticks.load(), mainTicks.load(), fastCalls.load(), fastFallbacks.load() };
            }
            void Add(std::uint64_t a_bytes, std::uint64_t a_ticks)
            {
                calls.fetch_add(1, std::memory_order_relaxed);
                bytesOut.fetch_add(a_bytes, std::memory_order_relaxed);
                ticks.fetch_add(a_ticks, std::memory_order_relaxed);
                if (::GetCurrentThreadId() == g_mainThread)
                    mainTicks.fetch_add(a_ticks, std::memory_order_relaxed);
            }
        };
        Totals g_records, g_otherZlib, g_archives;

        std::uint64_t Now()
        {
            LARGE_INTEGER t;
            ::QueryPerformanceCounter(&t);
            return static_cast<std::uint64_t>(t.QuadPart);
        }
        double Ms(std::uint64_t a_ticks)
        {
            static const double perMs = [] {
                LARGE_INTEGER f;
                ::QueryPerformanceFrequency(&f);
                return static_cast<double>(f.QuadPart) / 1000.0;
            }();
            return static_cast<double>(a_ticks) / perMs;
        }

        // One libdeflate decompressor per thread (records are read by the main thread and the loading threads)
        libdeflate_decompressor* Decompressor()
        {
            thread_local std::unique_ptr<libdeflate_decompressor, decltype(&libdeflate_free_decompressor)> d{ libdeflate_alloc_decompressor(), &libdeflate_free_decompressor };
            return d.get();
        }

        bool TryFast(ZStream* a_s, int a_flush)
        {
            return InflateWhole(Decompressor(), a_s, a_flush);
        }

        int InflateRecords(ZStream* a_s, int a_flush)
        {
            const auto t0 = g_stats ? Now() : 0;
            const auto out0 = a_s->totalOut;
            int        result;
            if (g_fast.load(std::memory_order_relaxed)) {
                if (TryFast(a_s, a_flush)) {
                    result = kZStreamEnd;
                    if (g_stats)
                        g_records.fastCalls.fetch_add(1, std::memory_order_relaxed);
                } else {
                    result = g_inflate(a_s, a_flush);
                    if (g_stats)
                        g_records.fastFallbacks.fetch_add(1, std::memory_order_relaxed);
                }
            } else {
                result = g_inflate(a_s, a_flush);
            }
            if (g_stats)
                g_records.Add(a_s->totalOut - out0, Now() - t0);
            return result;
        }

        int InflateOther(ZStream* a_s, int a_flush)
        {
            const auto t0 = Now();
            const auto out0 = a_s->totalOut;
            const int  result = g_inflate(a_s, a_flush);
            g_otherZlib.Add(a_s->totalOut - out0, Now() - t0);
            return result;
        }

        std::size_t Lz4fTimed(void* a_ctx, void* a_dst, std::size_t* a_dstSize, const void* a_src, std::size_t* a_srcSize, const void* a_opts)
        {
            const auto t0 = Now();
            const auto r = g_lz4f(a_ctx, a_dst, a_dstSize, a_src, a_srcSize, a_opts);
            g_archives.Add(a_dstSize ? *a_dstSize : 0, Now() - t0);
            return r;
        }

        // A rel32 call at a_site to a_expected, or 0
        std::uintptr_t CallSite(std::uint64_t a_id, std::ptrdiff_t a_offset, std::uintptr_t a_expected)
        {
            const REL::Relocation<std::uintptr_t> fn{ REL::ID(a_id) };
            const auto                            site = fn.address() + a_offset;
            if (*reinterpret_cast<const std::uint8_t*>(site) != 0xE8)
                return 0;
            std::int32_t d;
            std::memcpy(&d, reinterpret_cast<const void*>(site + 1), 4);
            return site + 5 + d == a_expected ? site : 0;
        }

        std::string Line(const char* a_what, const Totals::Snap& a_a, const Totals::Snap& a_b)
        {
            const auto calls = a_b.calls - a_a.calls;
            const auto mb = static_cast<double>(a_b.bytesOut - a_a.bytesOut) / (1024.0 * 1024.0);
            const auto ms = Ms(a_b.ticks - a_a.ticks);
            return fmt::format("{}: {} calls, {:.1f} MB out, {:.1f} ms on all threads ({:.0f} MB/s), {:.1f} ms on the main thread", a_what, calls, mb, ms,
                ms > 0 ? mb * 1000.0 / ms : 0.0, Ms(a_b.mainTicks - a_a.mainTicks));
        }

        struct LoadingScreens : RE::BSTEventSink<RE::MenuOpenCloseEvent>
        {
            std::uint64_t     openedAt = 0;
            Totals::Snap      records{}, other{}, archives{};
            int               count = 0;
            bool              fastThisOne = false;

            RE::BSEventNotifyControl ProcessEvent(const RE::MenuOpenCloseEvent* a_event, RE::BSTEventSource<RE::MenuOpenCloseEvent>*) override
            {
                if (!a_event || a_event->menuName != RE::LoadingMenu::MENU_NAME)
                    return RE::BSEventNotifyControl::kContinue;
                if (a_event->opening) {
                    ++count;
                    if (g_ab)
                        g_fast.store(count % 2 == 0, std::memory_order_relaxed);  // 1st: the game's own, 2nd: libdeflate, ...
                    fastThisOne = g_fast.load(std::memory_order_relaxed);
                    openedAt = Now();
                    records = g_records.Take();
                    other = g_otherZlib.Take();
                    archives = g_archives.Take();
                } else if (openedAt) {
                    const auto r = g_records.Take();
                    logger::info("decompression: loading screen {} ({} for plugin records) took {:.0f} ms; {}; {}; {}"sv, count,
                        fastThisOne ? "libdeflate" : "the game's zlib", Ms(Now() - openedAt), Line("plugin records", records, r),
                        Line("other zlib", other, g_otherZlib.Take()), Line("archives (LZ4)", archives, g_archives.Take()));
                    if (fastThisOne && r.fastFallbacks != records.fastFallbacks)
                        logger::info("decompression: {} plugin records went to the game's inflate (libdeflate did not finish them)"sv, r.fastFallbacks - records.fastFallbacks);
                    openedAt = 0;
                }
                return RE::BSEventNotifyControl::kContinue;
            }
        };
    }

    void Install()
    {
#ifdef SKYRIM_AE
        g_mainThread = ::GetCurrentThreadId();  // preload runs on the game's main thread
        const bool fast = Settings::Dovakarn::bFastInflate.GetValue();
        g_stats = Settings::Dovakarn::bDecompressStats.GetValue();
        g_ab = g_stats && Settings::Dovakarn::bFastInflateAB.GetValue();
        if (!fast && !g_stats)
            return;
        if (REL::Module::get().version() != SKSE::RUNTIME_SSE_1_6_1170) {
            logger::info("fast decompression: written for 1.6.1170 only, not installed"sv);
            return;
        }
        const REL::Relocation<std::uintptr_t> inflate{ REL::ID(56875) };
        g_inflate = reinterpret_cast<InflateFn>(inflate.address());
        g_fast.store(fast, std::memory_order_relaxed);

        auto&      trampoline = SKSE::GetTrampoline();
        const auto records = CallSite(14032, 0x211, inflate.address());  // the plugin record decompression (TESFile)
        if (!records) {
            logger::warn("fast decompression: unexpected code at 14032+0x211, not installed"sv);
            return;
        }
        trampoline.write_call<5>(records, InflateRecords);

        if (g_stats) {
            // every other caller of inflate in 1.6.1170 (save games, Scaleform, Havok, archives' zlib, ...): timed only
            static constexpr std::pair<std::uint64_t, std::ptrdiff_t> others[]{ { 35933, 0xD3 }, { 69321, 0xCF }, { 84628, 0x6C }, { 84628, 0xAB }, { 88092, 0xF6 },
                { 88100, 0x213 }, { 89454, 0x230 }, { 90150, 0x9E }, { 90176, 0x289 }, { 110096, 0x56 } };
            int hooked = 0;
            for (const auto& [id, off] : others) {
                if (const auto site = CallSite(id, off, inflate.address())) {
                    trampoline.write_call<5>(site, InflateOther);
                    ++hooked;
                }
            }
            const REL::Relocation<std::uintptr_t> lz4f{ REL::ID(110000) };
            if (const auto site = CallSite(69666, 0x1AA, lz4f.address())) {  // the archive stream's LZ4 frame decoding
                g_lz4f = reinterpret_cast<Lz4fDecompressFn>(lz4f.address());
                trampoline.write_call<5>(site, Lz4fTimed);
            } else {
                logger::warn("fast decompression: unexpected code at 69666+0x1AA, archive timing off"sv);
            }
            logger::info("decompression timing on: plugin records, {} other zlib callers, archives{}"sv, hooked, g_ab ? "; A/B per loading screen" : "");
        }
        logger::info("installed Dovakarn fast decompression (plugin records: {})"sv, fast ? "libdeflate" : "the game's zlib");
#endif
    }

    void OnDataLoaded()
    {
        if (!g_inflate || !g_stats)
            return;
        const Totals::Snap zero{};
        logger::info("decompression before the main menu ({} for plugin records): {}; {}; {}"sv, g_fast.load() ? "libdeflate" : "the game's zlib",
            Line("plugin records", zero, g_records.Take()), Line("other zlib", zero, g_otherZlib.Take()), Line("archives (LZ4)", zero, g_archives.Take()));
        static LoadingScreens sink;
        if (auto* ui = RE::UI::GetSingleton())
            ui->AddEventSink<RE::MenuOpenCloseEvent>(&sink);
    }
}
