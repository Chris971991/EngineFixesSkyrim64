# Engine Fixes

> **Dovakarn fork.** This branch is SSE Engine Fixes 7.0.20 by aers (https://github.com/aers/EngineFixesSkyrim64),
> for Skyrim 1.6.1170, with these changes made for the Dovakarn multiplayer server:
> - The BSLightingShader force-alpha-test fix, which runs once per draw call, caches the shader vtable address at
>   install, tests the alpha-test flag first and calls the original function through its trampoline directly instead
>   of SafetyHook's lock-taking `call()`. Behaviour is unchanged.
> - The allocator leaves memory that was written to after it was freed out and logs who freed it (DOVAKARN-BUILD.md).
> - From the Engine Fixes Unofficial Patch for 1.6.1170 (JamesB0ndage, https://github.com/JamesB0ndage/EngineFixesSkyrim64,
>   branch `release/nexus`, MIT; Nexus 197862): stuck mouse buttons (by zndxcvbn/dem0nd, upstream Engine Fixes PR #87,
>   `bStuckMouseButtons`; Dovakarn: only a menu that takes the mouse triggers it, and every held button is released),
>   the smithing menu crash after tempering (`bSmithingMenuStaleEntry`), and the shadow map patch's misaligned stack
>   (aers/EngineFixesSkyrim64#102). Commit authors kept.
> - `[Dovakarn]` switches in EngineFixes.toml: AI package race crash guards (`src/fixes/dovakarn_package_guards.h`,
>   derived from Crowd Engine 2.2.5 by uniwars, GPL-3.0-or-later; see Licence below), libdeflate for compressed plugin records and LZ4 1.10 for
>   archives, with decompression timing (idea from Faster Decompression by Asciim0v; libdeflate by Eric Biggers, MIT;
>   LZ4 by Yann Collet, BSD-2-Clause; their licence texts are in [licenses](licenses)), and thread caps for the worker pools of CBPC and FSMP (`iCbpcThreads`,
>   `iFsmpThreads`), set before those plugins start, for the exact builds Dovakarn serves only.
> How to build it: [DOVAKARN-BUILD.md](DOVAKARN-BUILD.md).
> All credit for Engine Fixes goes to aers; please report problems with this build to Dovakarn, not upstream.
>
> **Licence.** The Engine Fixes code by aers stays MIT ([LICENSE](LICENSE), copyright aers), as do the cherry-picked
> Unofficial Patch fixes. `src/fixes/dovakarn_package_guards.h` is derived from Crowd Engine 2.2.5 by uniwars
> (GPL-3.0-or-later), with Dovakarn's changes listed in its header, so it is GPL-3.0-or-later. A DLL built from this
> branch includes that file, so the combined DLL is distributed under GPL-3.0-or-later; the full text is
> [COPYING-GPL-3.0.txt](COPYING-GPL-3.0.txt) and this repository is its source. libdeflate (MIT) and LZ4 (BSD-2-Clause)
> keep their own licences ([licenses](licenses)).
