#pragma once

// Dovakarn: guards against AI package races that crash the game when many actors run AI at once.
//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Derived from, word for word the notice on line 1 of Crowd Engine 2.2.5's src/EngineFixes.cpp:
//   Crowd Engine - Copyright (C) 2026 uniwars - GPL-3.0-or-later (see LICENSE.txt)
//
// LICENCE: GPL-3.0-or-later, NOT MIT like the rest of this fork's own code (the full text is COPYING-GPL-3.0.txt).
// This file is DERIVED FROM Crowd Engine 2.2.5 by uniwars (Nexus 202730, GPL-3.0-or-later, as line 1 of its source and its README say;
// src/EngineFixes.cpp): the crash sites, the 20-entry package accessor table (ids, order, lengths, bytes, branch
// offsets and targets) and the stub shapes (null and zero paths, a counter per stub) follow it. All credit for finding
// and fixing these crashes goes to uniwars. What Dovakarn changed: the code is retyped in our own style; every site is
// rechecked against SkyrimSE.exe 1.6.1170 and byte-checked again at install (a difference skips that site and logs it);
// the "is this a live object" test uses the game's .rdata range instead of the whole image; each guard counts its
// catches and Report() logs them to EngineFixes.log and the Dovakarn client's log; every guard has its own switch.
// A build of Engine Fixes that includes this file is distributed under GPL-3.0-or-later as a whole, with its source
// published (see README.md); aers' Engine Fixes code in it stays MIT.
//
// What happens: high-process actors run their AI on job threads in parallel, and one actor's AI can change another
// actor's package (a crime alarm hands every witness an alarm package, combat start, dialogue interrupts). The game
// reads the other actor's package without a lock, so it sometimes finds it gone (null) or already freed. Each guard
// below checks the exact bytes it replaces first and does nothing if they differ (another game version, or another
// mod got there first). Every guard counts how often it caught something; Report() writes changes to the log.

namespace Fixes::DovakarnPackageGuards
{
    namespace detail
    {
        // One counter per guard kind, read by Report()
        enum Kind : std::size_t
        {
            kNullPackageAfterInterrupt,
            kStalePackageData,
            kStalePackageObject,
            kNullPathTarget,
            kPackageAccessor,
            kNullMoveController,
            kKindCount
        };

        inline constexpr std::string_view kKindText[kKindCount]{
            "a null package after a dialogue or combat interrupt ended",
            "freed package data about to be used when a package was set",
            "freed package data about to be destroyed a second time",
            "an actor's package target that vanished during a path check",
            "a null package read by a package accessor",
            "a null movement owner in an actor's movement controller",
        };

        // Where each guard's counter lives (inside its stub, so the stub can count without touching a register)
        inline std::vector<volatile std::uint32_t*> g_counters[kKindCount];
        inline std::uint64_t                        g_reported[kKindCount]{};

        inline bool Expect(std::uintptr_t a_at, std::span<const std::uint8_t> a_bytes)
        {
            return std::memcmp(reinterpret_cast<const void*>(a_at), a_bytes.data(), a_bytes.size()) == 0;
        }

        // The target of a rel32 call or jump whose 4-byte displacement starts at a_disp
        inline std::uintptr_t Rel32Target(std::uintptr_t a_disp)
        {
            std::int32_t d;
            std::memcpy(&d, reinterpret_cast<const void*>(a_disp), 4);
            return a_disp + 4 + d;
        }

        // The game's read-only data section: every game class's vtable lies in it
        inline std::pair<std::uintptr_t, std::uintptr_t> VtableRange()
        {
            const auto seg = REL::Module::get().segment(REL::Segment::rdata);
            return { seg.address(), seg.address() + seg.size() };
        }

        // Copies a finished stub into the trampoline (within 2 GB of the game), notes its counter, and points the
        // patched bytes at it: a rel32 jump, the rest of the replaced bytes filled with int3 (never executed)
        inline bool Place(Xbyak::CodeGenerator& a_code, const Xbyak::Label& a_counter, Kind a_kind, std::uintptr_t a_site, std::size_t a_length)
        {
            a_code.ready();
            const auto counterOffset = reinterpret_cast<const std::uint8_t*>(a_counter.getAddress()) - a_code.getCode();
            auto*      stub = static_cast<std::uint8_t*>(SKSE::GetTrampoline().allocate(a_code));
            const auto disp = reinterpret_cast<std::intptr_t>(stub) - static_cast<std::intptr_t>(a_site + 5);
            if (disp < INT32_MIN || disp > INT32_MAX) {
                logger::error("package guards: stub out of reach of {:X}, not installed"sv, a_site);
                return false;
            }
            g_counters[a_kind].push_back(reinterpret_cast<volatile std::uint32_t*>(stub + counterOffset));

            std::uint8_t patch[0x40];
            std::memset(patch, 0xCC, sizeof(patch));
            patch[0] = 0xE9;
            const auto rel = static_cast<std::int32_t>(disp);
            std::memcpy(patch + 1, &rel, 4);
            REL::safe_write(a_site, patch, a_length);
            return true;
        }

        // Actor::EndInterruptPackage path, AE id 39187 +0xCC: restoring the stored package reads
        // [package + 0xD8] with no null check; null now reads as -1, which the next instruction already skips.
        inline void NullPackageAfterInterrupt()
        {
            const REL::Relocation<std::uintptr_t> fn{ REL::ID(39187) };
            const auto                            site = fn.address() + 0xCC;
            static constexpr std::uint8_t         bytes[]{ 0x48, 0x8B, 0x4F, 0x20, 0x8B, 0x89, 0xD8, 0x00, 0x00, 0x00, 0x83, 0xF9, 0xFF };  // mov rcx,[rdi+20h]; mov ecx,[rcx+D8h]; cmp ecx,-1
            if (!Expect(site, bytes)) {
                logger::warn("package guards: unexpected code at 39187+0xCC, the interrupt guard is not installed"sv);
                return;
            }
            struct Code : Xbyak::CodeGenerator
            {
                Xbyak::Label counter;
                Code(std::uintptr_t a_back)
                {
                    Xbyak::Label gone, back;
                    mov(rcx, qword[rdi + 0x20]);
                    test(rcx, rcx);
                    jz(gone);
                    mov(ecx, dword[rcx + 0xD8]);
                    jmp(ptr[rip + back]);
                    L(gone);
                    lock();
                    inc(dword[rip + counter]);
                    mov(ecx, 0xFFFFFFFF);
                    jmp(ptr[rip + back]);
                    L(back);
                    dq(a_back);
                    L(counter);
                    dd(0);
                }
            } code(site + 10);
            Place(code, code.counter, kNullPackageAfterInterrupt, site, 10);
        }

        // ActorPackage::SetPackage, AE id 38959 +0x5C: the old package data at [this + 0x10] gets a virtual call; when
        // another actor's job already freed it, its "vtable" is garbage. A vtable outside the game's read-only data
        // detaches the pointer (null, which the function handles) instead of calling through it.
        inline void StalePackageData()
        {
            const REL::Relocation<std::uintptr_t> fn{ REL::ID(38959) };
            const auto                            site = fn.address() + 0x5C;
            static constexpr std::uint8_t         bytes[]{ 0x48, 0x8B, 0x4F, 0x10, 0x45, 0x33, 0xFF, 0x48, 0x85, 0xC9, 0x74, 0x08, 0x48, 0x8B, 0x01, 0xFF, 0x50, 0x10 };
            if (!Expect(site, bytes)) {
                logger::warn("package guards: unexpected code at 38959+0x5C, the set-package guard is not installed"sv);
                return;
            }
            const auto [lo, hi] = VtableRange();
            struct Code : Xbyak::CodeGenerator
            {
                Xbyak::Label counter;
                Code(std::uintptr_t a_back, std::uintptr_t a_lo, std::uintptr_t a_hi)
                {
                    Xbyak::Label bad, resume, back, vlo, vhi;
                    mov(rcx, qword[rdi + 0x10]);
                    xor_(r15d, r15d);
                    test(rcx, rcx);
                    jz(resume);
                    mov(rax, qword[rcx]);  // rax is written again on both paths after the patch
                    cmp(rax, qword[rip + vlo]);
                    jb(bad);
                    cmp(rax, qword[rip + vhi]);
                    jae(bad);
                    L(resume);
                    jmp(ptr[rip + back]);  // test rcx, rcx follows
                    L(bad);
                    mov(qword[rdi + 0x10], 0);
                    lock();
                    inc(dword[rip + counter]);
                    xor_(ecx, ecx);
                    jmp(ptr[rip + back]);
                    L(back);
                    dq(a_back);
                    L(vlo);
                    dq(a_lo);
                    L(vhi);
                    dq(a_hi);
                    L(counter);
                    dd(0);
                }
            } code(site + 7, lo, hi);
            Place(code, code.counter, kStalePackageData, site, 7);
        }

        // AE id 39186 +0xD3: replacing the package data held at [r14 + 0x70] first destroys the old object through its
        // virtual destructor; when it was already freed by another actor's job the call jumps into the heap. The old
        // object is now destroyed only when its vtable is a game vtable.
        inline void StalePackageObject()
        {
            const REL::Relocation<std::uintptr_t> fn{ REL::ID(39186) };
            const auto                            site = fn.address() + 0xD3;
            static constexpr std::uint8_t         bytes[]{ 0x4C, 0x8B, 0x00, 0xBA, 0x01, 0x00, 0x00, 0x00, 0x48, 0x8B, 0xC8, 0x41, 0xFF, 0x10 };  // mov r8,[rax]; mov edx,1; mov rcx,rax; call [r8]
            if (!Expect(site, bytes)) {
                logger::warn("package guards: unexpected code at 39186+0xD3, the package destroy guard is not installed"sv);
                return;
            }
            const auto [lo, hi] = VtableRange();
            struct Code : Xbyak::CodeGenerator
            {
                Xbyak::Label counter;
                Code(std::uintptr_t a_back, std::uintptr_t a_lo, std::uintptr_t a_hi)
                {
                    Xbyak::Label bad, back, vlo, vhi;
                    mov(r8, qword[rax]);
                    cmp(r8, qword[rip + vlo]);
                    jb(bad);
                    cmp(r8, qword[rip + vhi]);
                    jae(bad);
                    mov(edx, 1);
                    mov(rcx, rax);
                    call(ptr[r8]);  // same stack depth as the game's own call: reached by a jump
                    jmp(ptr[rip + back]);
                    L(bad);
                    lock();
                    inc(dword[rip + counter]);
                    jmp(ptr[rip + back]);
                    L(back);
                    dq(a_back);
                    L(vlo);
                    dq(a_lo);
                    L(vhi);
                    dq(a_hi);
                    L(counter);
                    dd(0);
                }
            } code(site + sizeof(bytes), lo, hi);
            Place(code, code.counter, kStalePackageObject, site, sizeof(bytes));
        }

        // AE id 39213 +0x1B7 (an actor job's path / package target check): [rdi + 0x20] was checked for null at +0x190,
        // then read again twice without a lock. Each read is checked now; gone takes the game's own "no" path (+0x543).
        inline void NullPathTarget()
        {
            const REL::Relocation<std::uintptr_t> fn{ REL::ID(39213) };
            const REL::Relocation<std::uintptr_t> check{ REL::ID(29614) };
            const auto                            site = fn.address() + 0x1B7;
            const auto                            fail = fn.address() + 0x543;
            // mov rdx,r14; mov rcx,[rdi+20h]; call <29614>; test al,al; je <fail>; mov rcx,[rdi+20h]; cmp byte [rcx+24h],0; je <fail>
            static constexpr std::uint8_t a[]{ 0x49, 0x8B, 0xD6, 0x48, 0x8B, 0x4F, 0x20, 0xE8 };
            static constexpr std::uint8_t b[]{ 0x84, 0xC0, 0x0F, 0x84 };
            static constexpr std::uint8_t c[]{ 0x48, 0x8B, 0x4F, 0x20, 0x80, 0x79, 0x24, 0x00, 0x0F, 0x84 };
            if (!Expect(site, a) || Rel32Target(site + 8) != check.address() || !Expect(site + 0x0C, b) || Rel32Target(site + 0x10) != fail ||
                !Expect(site + 0x14, c) || Rel32Target(site + 0x1E) != fail) {
                logger::warn("package guards: unexpected code at 39213+0x1B7, the path target guard is not installed"sv);
                return;
            }
            struct Code : Xbyak::CodeGenerator
            {
                Xbyak::Label counter;
                Code(std::uintptr_t a_back, std::uintptr_t a_fail, std::uintptr_t a_check)
                {
                    Xbyak::Label gone, no, back, failAt, checkAt;
                    mov(rdx, r14);
                    mov(rcx, qword[rdi + 0x20]);
                    test(rcx, rcx);
                    jz(gone);
                    call(ptr[rip + checkAt]);  // same stack depth as the game's own call
                    test(al, al);
                    jz(no);
                    mov(rcx, qword[rdi + 0x20]);
                    test(rcx, rcx);
                    jz(gone);
                    cmp(byte[rcx + 0x24], 0);
                    je(no);
                    jmp(ptr[rip + back]);  // rcx = [rdi + 20h], as the game's code after the patch expects
                    L(gone);
                    lock();
                    inc(dword[rip + counter]);
                    L(no);
                    jmp(ptr[rip + failAt]);
                    L(back);
                    dq(a_back);
                    L(failAt);
                    dq(a_fail);
                    L(checkAt);
                    dq(a_check);
                    L(counter);
                    dd(0);
                }
            } code(site + 0x22, fail, check.address());
            Place(code, code.counter, kNullPathTarget, site, 0x22);
        }

        // TESPackage accessors (AE ids 29501 to 29614): small functions that read the package's flags, type or data at
        // +0x20 to +0x30. Callers on job threads pass another actor's package while it is being cleared. Guarding the
        // accessor's entry covers every caller: a null package now answers 0 ("no", "none") instead of crashing.
        struct Accessor
        {
            std::uint32_t id;
            std::uint8_t  length;         // bytes moved into the stub (whole instructions, none RIP-relative)
            std::uint8_t  bytes[7];
            std::uint8_t  branchAt;       // 0, or the offset of a 2-byte jcc ending the moved bytes
            std::uint8_t  branchTarget;   // its target, from the function's start
        };
        // Bytes and lengths read from the 1.6.1170 exe; no branch in the game lands inside any moved range
        inline constexpr Accessor kAccessors[]{
            { 29501, 7, { 0x0F, 0xB6, 0x41, 0x20, 0xC0, 0xE8, 0x06 }, 0, 0 },  // movzx eax,byte [rcx+20h]; shr al,6
            { 29502, 7, { 0x0F, 0xB6, 0x41, 0x20, 0xC0, 0xE8, 0x07 }, 0, 0 },
            { 29503, 6, { 0x8B, 0x41, 0x20, 0xC1, 0xE8, 0x0A }, 0, 0 },        // mov eax,[rcx+20h]; shr eax,0Ah
            { 29504, 6, { 0x8B, 0x41, 0x20, 0xC1, 0xE8, 0x0B }, 0, 0 },
            { 29506, 6, { 0x8B, 0x41, 0x20, 0xC1, 0xE8, 0x0E }, 0, 0 },
            { 29508, 6, { 0x8B, 0x41, 0x20, 0xC1, 0xE8, 0x0F }, 0, 0 },
            { 29510, 7, { 0x48, 0x8B, 0x41, 0x30, 0x48, 0x85, 0xC0 }, 0, 0 },  // mov rax,[rcx+30h]; test rax,rax
            { 29512, 7, { 0x0F, 0xB6, 0x51, 0x24, 0x80, 0xFA, 0x0F }, 0, 0 },  // movzx edx,byte [rcx+24h]; cmp dl,0Fh
            { 29517, 7, { 0x0F, 0xB6, 0x51, 0x24, 0x80, 0xFA, 0x0F }, 0, 0 },
            { 29541, 5, { 0x0F, 0xBE, 0x41, 0x25, 0xC3 }, 0, 0 },              // movsx eax,byte [rcx+25h]; ret
            { 29543, 5, { 0x0F, 0xB6, 0x41, 0x26, 0xC3 }, 0, 0 },
            { 29555, 6, { 0x0F, 0xB6, 0x41, 0x24, 0x2C, 0x12 }, 0, 0 },        // movzx eax,byte [rcx+24h]; sub al,12h
            { 29570, 6, { 0x80, 0x79, 0x24, 0x10, 0x75, 0x05 }, 4, 0x0B },     // cmp byte [rcx+24h],10h; jne +0Bh
            { 29571, 6, { 0x80, 0x79, 0x24, 0x0D, 0x75, 0x05 }, 4, 0x0B },
            { 29572, 6, { 0x80, 0x79, 0x24, 0x01, 0x75, 0x05 }, 4, 0x0B },
            { 29573, 6, { 0x80, 0x79, 0x24, 0x0E, 0x75, 0x05 }, 4, 0x0B },
            { 29574, 6, { 0x80, 0x79, 0x24, 0x02, 0x75, 0x05 }, 4, 0x0B },
            { 29581, 6, { 0x0F, 0xBE, 0x41, 0x24, 0x32, 0xD2 }, 0, 0 },        // movsx eax,byte [rcx+24h]; xor dl,dl
            { 29584, 6, { 0x80, 0x79, 0x24, 0x02, 0x74, 0x06 }, 4, 0x0C },     // cmp byte [rcx+24h],2; je +0Ch
            { 29614, 6, { 0x40, 0x57, 0x48, 0x83, 0xEC, 0x30 }, 0, 0 },        // push rdi; sub rsp,30h
        };

        inline void PackageAccessors()
        {
            int installed = 0;
            for (const auto& a : kAccessors) {
                const REL::Relocation<std::uintptr_t> fn{ REL::ID(a.id) };
                const auto                            entry = fn.address();
                if (!Expect(entry, { a.bytes, a.length })) {
                    logger::warn("package guards: unexpected code at {}, its accessor guard is not installed"sv, a.id);
                    continue;
                }
                struct Code : Xbyak::CodeGenerator
                {
                    Xbyak::Label counter;
                    Code(const Accessor& a_acc, std::uintptr_t a_entry)
                    {
                        Xbyak::Label null, rest, taken;
                        test(rcx, rcx);
                        jz(null);
                        if (a_acc.branchAt) {
                            for (std::uint8_t i = 0; i < a_acc.branchAt; ++i)
                                db(a_acc.bytes[i]);
                            if (a_acc.bytes[a_acc.branchAt] == 0x75)
                                jne(taken);
                            else
                                je(taken);
                        } else {
                            for (std::uint8_t i = 0; i < a_acc.length; ++i)
                                db(a_acc.bytes[i]);
                        }
                        jmp(ptr[rip + rest]);
                        L(null);
                        lock();
                        inc(dword[rip + counter]);
                        xor_(eax, eax);
                        ret();
                        Xbyak::Label takenAt;
                        L(taken);
                        jmp(ptr[rip + takenAt]);
                        L(rest);
                        dq(a_entry + a_acc.length);
                        L(takenAt);
                        dq(a_entry + a_acc.branchTarget);
                        L(counter);
                        dd(0);
                    }
                } code(a, entry);
                if (Place(code, code.counter, kPackageAccessor, entry, a.length))
                    ++installed;
            }
            logger::info("package guards: {} of {} package accessors guarded"sv, installed, std::size(kAccessors));
        }

        // MovementControllerNPC, AE id 41702 +0x1B: reads [[this + 0x90] + 0x1F8] without checking the first pointer,
        // which is null while the actor is being torn down. Null now takes the same branch as a zero field (+0x3C).
        inline void NullMoveController()
        {
            const REL::Relocation<std::uintptr_t> fn{ REL::ID(41702) };
            const auto                            site = fn.address() + 0x1B;
            // mov rcx,[rcx+90h]; cmp qword [rcx+1F8h],0; je +3Ch
            static constexpr std::uint8_t bytes[]{ 0x48, 0x8B, 0x89, 0x90, 0x00, 0x00, 0x00, 0x48, 0x83, 0xB9, 0xF8, 0x01, 0x00, 0x00, 0x00, 0x74, 0x10 };
            if (!Expect(site, bytes)) {
                logger::warn("package guards: unexpected code at 41702+0x1B, the movement controller guard is not installed"sv);
                return;
            }
            struct Code : Xbyak::CodeGenerator
            {
                Xbyak::Label counter;
                Code(std::uintptr_t a_cont, std::uintptr_t a_zero)
                {
                    Xbyak::Label null, zero, contAt, zeroAt;
                    mov(rcx, qword[rcx + 0x90]);
                    test(rcx, rcx);
                    jz(null);
                    cmp(qword[rcx + 0x1F8], 0);
                    je(zero);
                    jmp(ptr[rip + contAt]);
                    L(null);
                    lock();
                    inc(dword[rip + counter]);
                    L(zero);
                    jmp(ptr[rip + zeroAt]);
                    L(contAt);
                    dq(a_cont);
                    L(zeroAt);
                    dq(a_zero);
                    L(counter);
                    dd(0);
                }
            } code(site + sizeof(bytes), fn.address() + 0x3C);
            Place(code, code.counter, kNullMoveController, site, sizeof(bytes));
        }
    }

    inline void Install()
    {
#ifdef SKYRIM_AE
        if (REL::Module::get().version() != SKSE::RUNTIME_SSE_1_6_1170) {
            logger::info("package guards: written for 1.6.1170 only, not installed"sv);
            return;
        }
        // A guard that cannot be built is left out and named in the log; it never stops the game from starting
        const auto install = [](const REX::TOML::Bool<>& a_switch, std::string_view a_what, auto... a_guards) {
            if (!a_switch.GetValue())
                return;
            try {
                (a_guards(), ...);
            } catch (const std::exception& e) {
                logger::error("package guards: the {} guard could not be built ({}), it is left out"sv, a_what, e.what());
            }
        };
        install(Settings::Dovakarn::bNullPackageAfterInterrupt, "interrupt"sv, detail::NullPackageAfterInterrupt);
        install(Settings::Dovakarn::bStalePackageData, "freed package"sv, detail::StalePackageData, detail::StalePackageObject);
        install(Settings::Dovakarn::bNullPathTarget, "path target"sv, detail::NullPathTarget);
        install(Settings::Dovakarn::bPackageAccessorGuards, "package accessor"sv, detail::PackageAccessors);
        install(Settings::Dovakarn::bNullMoveController, "movement controller"sv, detail::NullMoveController);
        ::FlushInstructionCache(::GetCurrentProcess(), nullptr, 0);
        std::size_t sites = 0;
        for (const auto& c : detail::g_counters)
            sites += c.size();
        logger::info("installed Dovakarn package race guards ({} places)"sv, sites);
#endif
    }

    // Lines for what the guards caught since the last call, empty when nothing new
    inline std::vector<std::string> NewCatches()
    {
        std::vector<std::string> lines;
        for (std::size_t k = 0; k < detail::kKindCount; ++k) {
            std::uint64_t total = 0;
            for (const auto* c : detail::g_counters[k])
                total += *c;
            if (total != detail::g_reported[k]) {
                lines.push_back(fmt::format("package guard: caught {} {} time(s) ({} since the game started); the game carried on",
                    detail::kKindText[k], total - detail::g_reported[k], total));
                detail::g_reported[k] = total;
            }
        }
        return lines;
    }
}
