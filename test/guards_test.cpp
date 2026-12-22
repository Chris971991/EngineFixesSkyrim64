// SPDX-License-Identifier: GPL-3.0-or-later (it includes src/fixes/dovakarn_package_guards.h)
//
// Runs the package guards' stubs outside the game. The real SkyrimSE.exe 1.6.1170 (a decrypted local copy) is mapped as an
// image, none of it is started; the guards install over it exactly as they do in the game, and every stub is then entered at
// the game's own address with made-up objects: a healthy one must leave the game's code with the registers the game's own
// instructions would have left, a missing or freed one must take the safe way out and be counted.
//
//   test\guards.cmd <unpacked SkyrimSE.exe> <versionlib-1-6-1170-0.bin>
//
// PLANT_SIZED_OPERANDS builds it with the mistake that stopped every game from starting (20/12/2026): it must then report that
// no guard could be built.
#include <windows.h>

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <exception>
#include <fstream>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#define FMT_HEADER_ONLY
#include <fmt/format.h>
#include <xbyak/xbyak.h>

using namespace std::literals;

// What the header needs of CommonLib and of the settings
namespace test
{
    inline std::uintptr_t                                   base = 0;
    inline std::unordered_map<std::uint64_t, std::uint64_t> ids;
    inline std::vector<std::string>                         problems;  // warnings and errors the guards logged
    inline std::uint8_t*                                    pool = nullptr;
    inline std::size_t                                      used = 0;
}
namespace logger
{
    template <class... A>
    void info(fmt::format_string<A...> f, A&&... a) { fmt::print("  log: {}\n", fmt::format(f, std::forward<A>(a)...)); }
    template <class... A>
    void warn(fmt::format_string<A...> f, A&&... a) { test::problems.push_back(fmt::format(f, std::forward<A>(a)...)); }
    template <class... A>
    void error(fmt::format_string<A...> f, A&&... a) { test::problems.push_back(fmt::format(f, std::forward<A>(a)...)); }
}
namespace REL
{
    struct ID { std::uint64_t id; explicit ID(std::uint64_t i) : id(i) {} };
    struct Segment
    {
        enum Name { rdata };
        std::uintptr_t at;
        std::size_t    length;
        std::uintptr_t address() const { return at; }
        std::size_t    size() const { return length; }
    };
    struct Module
    {
        static Module& get() { static Module m; return m; }
        int            version() const { return 1170; }
        Segment        segment(Segment::Name) const
        {
            const auto dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(test::base);
            const auto nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(test::base + dos->e_lfanew);
            auto       s = IMAGE_FIRST_SECTION(nt);
            for (int i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++s)
                if (std::memcmp(s->Name, ".rdata", 7) == 0)
                    return { test::base + s->VirtualAddress, s->Misc.VirtualSize };
            return {};
        }
    };
    template <class T>
    struct Relocation
    {
        std::uintptr_t at;
        explicit(false) Relocation(ID i) : at(test::base + test::ids.at(i.id)) {}
        std::uintptr_t address() const { return at; }
    };
    inline void safe_write(std::uintptr_t to, const void* from, std::size_t n)
    {
        DWORD old = 0;
        VirtualProtect(reinterpret_cast<void*>(to), n, PAGE_EXECUTE_READWRITE, &old);
        std::memcpy(reinterpret_cast<void*>(to), from, n);
        VirtualProtect(reinterpret_cast<void*>(to), n, old, &old);
    }
}
namespace SKSE
{
    inline constexpr int RUNTIME_SSE_1_6_1170 = 1170;
    struct Trampoline
    {
        void* allocate(Xbyak::CodeGenerator& code)
        {
            const auto at = test::pool + test::used;
            std::memcpy(at, code.getCode(), code.getSize());
            test::used += (code.getSize() + 15) & ~std::size_t{ 15 };
            return at;
        }
    };
    inline Trampoline& GetTrampoline() { static Trampoline t; return t; }
}
namespace REX::TOML
{
    template <class = void>
    struct Bool { bool on = true; bool GetValue() const { return on; } };
}
namespace Settings::Dovakarn
{
    inline REX::TOML::Bool<> bNullPackageAfterInterrupt, bStalePackageData, bNullPathTarget, bPackageAccessorGuards, bNullMoveController;
}

#define SKYRIM_AE
#ifdef PLANT_SIZED_OPERANDS
#    define ptr qword
#endif
#include "../src/fixes/dovakarn_package_guards.h"
#undef ptr

namespace G = Fixes::DovakarnPackageGuards::detail;

namespace
{
    int  g_failed = 0, g_checked = 0;
    void Check(bool ok, const std::string& what)
    {
        ++g_checked;
        if (!ok) {
            ++g_failed;
            fmt::print("FAIL  {}\n", what);
        }
    }

    bool LoadIds(const char* path)
    {
        std::ifstream f(path, std::ios::binary);
        const auto    rd = [&]<class T>(T) { T v{}; f.read(reinterpret_cast<char*>(&v), sizeof(v)); return v; };
        if (!f || rd(std::int32_t{}) != 2)
            return false;
        for (int i = 0; i < 4; ++i)
            rd(std::int32_t{});
        f.ignore(rd(std::int32_t{}));
        const std::uint64_t size = rd(std::int32_t{});
        const int           count = rd(std::int32_t{});
        std::uint64_t       id = 0, off = 0;
        const auto          next = [&](int kind, std::uint64_t was) -> std::uint64_t {
            switch (kind) {
            case 0: return rd(std::uint64_t{});
            case 1: return was + 1;
            case 2: return was + rd(std::uint8_t{});
            case 3: return was - rd(std::uint8_t{});
            case 4: return was + rd(std::uint16_t{});
            case 5: return was - rd(std::uint16_t{});
            case 6: return rd(std::uint16_t{});
            default: return rd(std::uint32_t{});
            }
        };
        for (int i = 0; i < count; ++i) {
            const auto kind = rd(std::uint8_t{});
            id = next(kind & 0xF, id);
            const bool scaled = (kind >> 4) & 8;
            off = next((kind >> 4) & 7, scaled ? off / size : off);
            if (scaled)
                off *= size;
            test::ids[id] = off;
        }
        return static_cast<bool>(f);
    }

    // The registers the stubs and the code around them use
    struct Regs
    {
        std::uint64_t rax = 0x1111, rcx = 0x2222, rdx = 0x3333, r8 = 0x4444, r9 = 0x5555, rdi = 0x6666, r14 = 0x7777, r15 = 0x8888;
        std::uint64_t rsp = 0;    // out: how far the stack pointer moved
        std::uint64_t zero = 0;   // out: the zero flag
        std::uint64_t exit = 99;  // out: which of the exits it left by
    };
    Regs          g_regs;
    std::uint64_t g_stack = 0;

    std::vector<std::uint8_t> AbsoluteJump(const void* to)
    {
        std::vector<std::uint8_t> b{ 0xFF, 0x25, 0, 0, 0, 0 };
        const auto                a = reinterpret_cast<std::uint64_t>(to);
        b.insert(b.end(), reinterpret_cast<const std::uint8_t*>(&a), reinterpret_cast<const std::uint8_t*>(&a) + 8);
        return b;
    }
    struct Patched  // bytes of the mapped game changed for a while
    {
        std::uintptr_t            at;
        std::vector<std::uint8_t> was;
        Patched(std::uintptr_t a, const std::vector<std::uint8_t>& now) : at(a), was(reinterpret_cast<std::uint8_t*>(a), reinterpret_cast<std::uint8_t*>(a) + now.size())
        {
            REL::safe_write(at, now.data(), now.size());
        }
        ~Patched() { REL::safe_write(at, was.data(), was.size()); }
        Patched(const Patched&) = delete;
    };

    // Enters the game's code at `at` with `in`, and stops where it reaches one of `exits`
    Regs RunFrom(std::uintptr_t at, const Regs& in, std::vector<std::uintptr_t> exits)
    {
        struct Enter : Xbyak::CodeGenerator
        {
            Enter()
            {
                for (const auto& r : { rbx, rbp, rsi, rdi, r12, r13, r14, r15 })
                    push(r);
                sub(rsp, 0x48);  // 16-aligned, with room for a callee's shadow space
                mov(r10, reinterpret_cast<std::uint64_t>(&g_stack));
                mov(qword[r10], rsp);
                mov(r11, rcx);
                mov(r10, reinterpret_cast<std::uint64_t>(&g_regs));
                mov(rax, qword[r10 + 0x00]);
                mov(rcx, qword[r10 + 0x08]);
                mov(rdx, qword[r10 + 0x10]);
                mov(r8, qword[r10 + 0x18]);
                mov(r9, qword[r10 + 0x20]);
                mov(rdi, qword[r10 + 0x28]);
                mov(r14, qword[r10 + 0x30]);
                mov(r15, qword[r10 + 0x38]);
                jmp(r11);
            }
        } static enter;
        struct Leave : Xbyak::CodeGenerator
        {
            explicit Leave(std::uint32_t which)
            {
                mov(r10, reinterpret_cast<std::uint64_t>(&g_regs));
                mov(qword[r10 + 0x00], rax);
                setz(al);
                movzx(eax, al);
                mov(qword[r10 + 0x48], rax);
                mov(qword[r10 + 0x08], rcx);
                mov(qword[r10 + 0x10], rdx);
                mov(qword[r10 + 0x18], r8);
                mov(qword[r10 + 0x20], r9);
                mov(qword[r10 + 0x28], rdi);
                mov(qword[r10 + 0x30], r14);
                mov(qword[r10 + 0x38], r15);
                mov(eax, which);
                mov(qword[r10 + 0x50], rax);
                mov(r11, reinterpret_cast<std::uint64_t>(&g_stack));
                mov(rax, rsp);
                sub(rax, qword[r11]);
                mov(qword[r10 + 0x40], rax);
                mov(rsp, qword[r11]);
                add(rsp, 0x48);
                for (const auto& r : { r15, r14, r13, r12, rdi, rsi, rbp, rbx })
                    pop(r);
                ret();
            }
        } static leave0{ 0 }, leave1{ 1 };
        g_regs = in;
        std::vector<std::unique_ptr<Patched>> stops;
        for (std::size_t i = 0; i < exits.size(); ++i)
            stops.push_back(std::make_unique<Patched>(exits[i], AbsoluteJump(i ? leave1.getCode() : leave0.getCode())));
        enter.getCode<void (*)(std::uintptr_t)>()(at);
        return g_regs;
    }

    std::uint32_t Caught(G::Kind kind)
    {
        std::uint32_t n = 0;
        for (const auto* c : G::g_counters[kind])
            n += *c;
        return n;
    }

    // An accessor's answer, or how it died
    std::uint64_t Ask(std::uintptr_t fn, void* package, void* other)
    {
        __try {
            return reinterpret_cast<std::uint64_t (*)(void*, void*)>(fn)(package, other);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return 0xDEAD000000000000ull;
        }
    }

    struct Seen { int calls = 0; void* self = nullptr; std::uint64_t arg = 0; bool aligned = false; bool answer = true; } g_seen;
    std::uint64_t Record(void* self, std::uint64_t arg)
    {
        ++g_seen.calls;
        g_seen.self = self;
        g_seen.arg = arg;
        g_seen.aligned = (reinterpret_cast<std::uintptr_t>(_AddressOfReturnAddress()) & 15) == 8;
        return g_seen.answer;
    }
}

int main(int argc, char** argv)
{
    setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc < 3)
        return puts("guards.cmd <unpacked SkyrimSE.exe 1.6.1170> <versionlib-1-6-1170-0.bin>"), 2;
    if (!LoadIds(argv[2]))
        return fmt::print("no address library at {}\n", argv[2]), 2;
    test::base = reinterpret_cast<std::uintptr_t>(LoadLibraryExA(argv[1], nullptr, DONT_RESOLVE_DLL_REFERENCES));
    if (!test::base)
        return fmt::print("cannot map {} ({})\n", argv[1], GetLastError()), 2;
    // The trampoline's memory: within reach of the game's image, as SKSE's
    for (auto at = test::base - 0x10000; !test::pool && at > test::base - 0x70000000; at -= 0x10000)
        test::pool = static_cast<std::uint8_t*>(VirtualAlloc(reinterpret_cast<void*>(at), 0x4000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    if (!test::pool)
        return puts("no memory near the game"), 2;

    // What the accessors answer before anything is changed: packages of every type and with many flags
    std::vector<std::array<std::uint8_t, 0x100>> packages;
    for (int type = 0; type < 0x40; ++type) {
        auto& p = packages.emplace_back();
        for (std::size_t i = 0; i < p.size(); ++i)
            p[i] = static_cast<std::uint8_t>(type * 37 + i * 91);
        std::memset(p.data() + 0x30, 0, 0xD0);
        p[0x24] = static_cast<std::uint8_t>(type);
    }
    std::array<std::uint8_t, 0x100> other{};
    std::vector<std::uint64_t>      before;
    for (const auto& a : G::kAccessors)
        for (auto& p : packages)
            before.push_back(Ask(test::base + test::ids.at(a.id), p.data(), other.data()));

    std::string thrown;
    try {
        Fixes::DovakarnPackageGuards::Install();
    } catch (const std::exception& e) {
        thrown = e.what();
    }
    Check(thrown.empty(), "Install() let an error out (this stops the game from starting): " + thrown);
    for (const auto& p : test::problems)
        Check(false, "the guards logged a problem: " + p);
    std::size_t places = 0;
    for (const auto& c : G::g_counters)
        places += c.size();
    Check(places == 25, fmt::format("25 places guarded, not {}", places));
    if (places != 25)
        return fmt::print("{} of {} checks failed\n", g_failed, g_checked), 1;
    fmt::print("  {} bytes of stubs\n", test::used);

    // 1. The accessors: the same answers as before, and "none" for no package
    std::size_t n = 0, asked = 0;
    for (const auto& a : G::kAccessors) {
        const auto fn = test::base + test::ids.at(a.id);
        for (auto& p : packages) {
            const auto now = Ask(fn, p.data(), other.data());
            asked += now != 0xDEAD000000000000ull;
            Check(now == before[n], fmt::format("{} for a package of type {:X}: {:X}, the game says {:X}", a.id, p[0x24], now, before[n]));
            ++n;
        }
        const auto was = Caught(G::kPackageAccessor);
        Check(Ask(fn, nullptr, other.data()) == 0, fmt::format("{} for no package answers none", a.id));
        Check(Caught(G::kPackageAccessor) == was + 1, fmt::format("{} for no package is counted", a.id));
    }
    fmt::print("  accessors: {} answers compared, {} of them a value and not a crash\n", n, asked);
    Check(asked >= 19 * packages.size(), "the accessors were really asked");

    alignas(16) std::uint64_t object[0x100]{}, owner[0x100]{};
    const auto                fnAt = [](std::uint64_t id) { return test::base + test::ids.at(id); };
    const auto                count = [](G::Kind kind, auto run) { const auto was = Caught(kind); const auto r = run(); return std::pair{ r, Caught(kind) - was }; };

    // 2. A package gone after an interrupt: ecx is what [package + D8h] held, or -1
    {
        const auto site = fnAt(39187) + 0xCC;
        Regs       in;
        in.rdi = reinterpret_cast<std::uint64_t>(owner);
        reinterpret_cast<std::uint32_t*>(object)[0xD8 / 4] = 0x1234567;
        owner[0x20 / 8] = reinterpret_cast<std::uint64_t>(object);
        auto [a, caughtA] = count(G::kNullPackageAfterInterrupt, [&] { return RunFrom(site, in, { site + 10 }); });
        Check(a.exit == 0 && a.rcx == 0x1234567 && a.rdi == in.rdi && a.rax == in.rax && a.rdx == in.rdx && a.rsp == 0 && caughtA == 0, "interrupt guard, a package that is there");
        owner[0x20 / 8] = 0;
        auto [b, caughtB] = count(G::kNullPackageAfterInterrupt, [&] { return RunFrom(site, in, { site + 10 }); });
        Check(b.exit == 0 && b.rcx == 0xFFFFFFFF && b.rdi == in.rdi && b.rsp == 0 && caughtB == 1, "interrupt guard, no package");
    }

    // A place in the game's read-only data that says "call Record": a vtable the guards take for one of the game's
    const auto rdata = REL::Module::get().segment(REL::Segment::rdata);
    const auto vtable = rdata.address() + 0x1000;
    const auto record = reinterpret_cast<std::uint64_t>(&Record);
    REL::safe_write(vtable, &record, 8);
    std::uint64_t heapVtable[4]{ record, record, record, record };

    // 3. Package data about to be used while a package is set
    {
        const auto site = fnAt(38959) + 0x5C;
        Regs       in;
        in.rdi = reinterpret_cast<std::uint64_t>(owner);
        const auto run = [&] { return count(G::kStalePackageData, [&] { return RunFrom(site, in, { site + 7 }); }); };
        for (const auto& [vt, live] : { std::pair{ vtable, true }, std::pair{ rdata.address(), true }, std::pair{ rdata.address() + rdata.size() - 8, true },
                 std::pair{ rdata.address() - 8, false }, std::pair{ rdata.address() + rdata.size(), false }, std::pair{ reinterpret_cast<std::uintptr_t>(heapVtable), false },
                 std::pair{ std::uintptr_t{ 0 }, false } }) {
            object[0] = vt;
            owner[2] = reinterpret_cast<std::uint64_t>(object);
            const auto [r, caught] = run();
            const auto kept = live ? reinterpret_cast<std::uint64_t>(object) : 0;
            Check(r.exit == 0 && r.rcx == kept && owner[2] == kept && r.r15 == 0 && r.rdi == in.rdi && r.rsp == 0 && caught == (live ? 0u : 1u),
                fmt::format("set-package guard, a vtable at {:X} ({})", vt, live ? "the game's" : "not the game's"));
        }
        owner[2] = 0;
        const auto [r, caught] = run();
        Check(r.exit == 0 && r.rcx == 0 && r.r15 == 0 && caught == 0, "set-package guard, no data at all is not a catch");
    }

    // 4. Package data about to be destroyed
    {
        const auto site = fnAt(39186) + 0xD3;
        Regs       in;
        in.rax = reinterpret_cast<std::uint64_t>(object);
        const auto run = [&] { g_seen = {}; return count(G::kStalePackageObject, [&] { return RunFrom(site, in, { site + 14 }); }); };
        object[0] = vtable;
        const auto [a, caughtA] = run();
        Check(a.exit == 0 && g_seen.calls == 1 && g_seen.self == object && g_seen.arg == 1 && g_seen.aligned && a.r14 == in.r14 && a.rdi == in.rdi && a.rsp == 0 && caughtA == 0,
            "destroy guard, a live object is destroyed once through its own function");
        object[0] = reinterpret_cast<std::uint64_t>(heapVtable);
        const auto [b, caughtB] = run();
        Check(b.exit == 0 && g_seen.calls == 0 && b.r14 == in.r14 && b.rsp == 0 && caughtB == 1, "destroy guard, a freed object is not called");
    }

    // 5. A package target that vanishes during a path check
    {
        const auto    fn = fnAt(39213), site = fn + 0x1B7;
        const Patched asked{ fnAt(29614), AbsoluteJump(reinterpret_cast<const void*>(&Record)) };
        Regs          in;
        in.rdi = reinterpret_cast<std::uint64_t>(owner);
        const auto run = [&](void* target, bool answer, std::uint8_t type) {
            g_seen = {};
            g_seen.answer = answer;
            owner[4] = reinterpret_cast<std::uint64_t>(target);
            reinterpret_cast<std::uint8_t*>(object)[0x24] = type;
            return count(G::kNullPathTarget, [&] { return RunFrom(site, in, { site + 0x22, fn + 0x543 }); });
        };
        const auto [a, caughtA] = run(object, true, 5);
        Check(a.exit == 0 && a.rcx == reinterpret_cast<std::uint64_t>(object) && g_seen.calls == 1 && g_seen.self == object && g_seen.arg == in.r14 && g_seen.aligned && a.rsp == 0 && caughtA == 0,
            "path target guard, a target that is there");
        const auto [b, caughtB] = run(object, false, 5);
        Check(b.exit == 1 && g_seen.calls == 1 && caughtB == 0, "path target guard, the game's own no");
        const auto [c, caughtC] = run(object, true, 0);
        Check(c.exit == 1 && g_seen.calls == 1 && caughtC == 0, "path target guard, the game's own no for type 0");
        const auto [d, caughtD] = run(nullptr, true, 5);
        Check(d.exit == 1 && g_seen.calls == 0 && d.rsp == 0 && caughtD == 1, "path target guard, no target");
    }

    // 6. An actor being torn down in its movement controller
    {
        const auto fn = fnAt(41702), site = fn + 0x1B;
        Regs       in;
        in.rcx = reinterpret_cast<std::uint64_t>(owner);
        const auto run = [&](void* mover, std::uint64_t field) {
            owner[0x90 / 8] = reinterpret_cast<std::uint64_t>(mover);
            object[0x1F8 / 8] = field;
            return count(G::kNullMoveController, [&] { return RunFrom(site, in, { site + 17, fn + 0x3C }); });
        };
        const auto [a, caughtA] = run(object, 7);
        Check(a.exit == 0 && a.rcx == reinterpret_cast<std::uint64_t>(object) && a.zero == 0 && caughtA == 0, "movement guard, an owner with a value");
        const auto [b, caughtB] = run(object, 0);
        Check(b.exit == 1 && b.rcx == reinterpret_cast<std::uint64_t>(object) && b.zero == 1 && caughtB == 0, "movement guard, an owner with none");
        const auto [c, caughtC] = run(nullptr, 0);
        // (its zero flag is the counter's, not the game's: the code there sets the flags again before it reads them)
        Check(c.exit == 1 && c.rcx == 0 && c.rsp == 0 && caughtC == 1, "movement guard, no owner");
    }

    // 7. The lines for the log
    Check(Fixes::DovakarnPackageGuards::NewCatches().size() == G::kKindCount, "a line for each kind that caught something");
    Check(Fixes::DovakarnPackageGuards::NewCatches().empty(), "and none twice");

    fmt::print("{} of {} checks failed\n", g_failed, g_checked);
    return g_failed ? 1 : 0;
}
