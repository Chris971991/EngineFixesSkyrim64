# Building the Dovakarn fork of Engine Fixes

This is SSE Engine Fixes 7.0.20 by aers (https://github.com/aers/EngineFixesSkyrim64, MIT) with one performance
change: the BSLightingShader force-alpha-test fix (`src/fixes/bslightingshader_force_alpha_test.h`) runs once per draw
call, so it now caches the shader vtable address at install, tests the alpha-test flag first, and calls the original
function through its trampoline directly instead of SafetyHook's lock-taking `call()`. Behaviour is unchanged.

1. Visual Studio 2026 (18) with the C++ workload and vcpkg (`VCPKG_ROOT` set).
2. `git submodule update --init --recursive`
3. `cmake --preset dovakarn-vs18-release-ae` then `cmake --build --preset dovakarn-release-ae`
   (`CMakeUserPresets.json`: the official AE release preset on the VS 18 generator, with `COPY_BUILD` off).
4. Output: `buildae/dovakarn/Release/EngineFixes.dll` (+ `.pdb`), for Skyrim 1.6.1170.

## The heap guard (13/12/2026)

`cmake/ports/tbb/dovakarn-heap-guard.diff` patches the allocator this DLL gives the game. Memory written to after it was freed, or
freed twice, damages the allocator's list of free blocks; the stock one then crashes at a later, unrelated allocation. Ours checks each
link (it must point into its own 16 KB slab), leaves the damaged block out, carries on, and writes one `heap damage` line to
`EngineFixes.log`: the block's size, what it holds now and who was allocating or freeing. Those lines are what names the writer, so read
them. `test\run.cmd` damages memory on purpose and proves it; the unpatched allocator crashes on the same test. Cost: under 1 ns a
malloc and free pair.

Since 14/12/2026 the line also says who freed the block last (`src/memory/last_freer.h`: one store per free into an 8 MB table beside the
memory): usually the destructor of the kind of object whose old pointer is still in use. Exported as `DovakarnLastFreer(address)` for the
client's crash guards. A damaged block that another thread freed now stays out of use too, so the client can watch it. `test\run.cmd time`
measures the cost: nothing measurable on blocks used over and over, about 10 ns a free (within the noise) over 400 MB of scattered ones.

## Round 2 (19/12/2026, branch `dovakarn/fixes2`)

- Three fixes from the Engine Fixes Unofficial Patch for 1.6.1170 (JamesB0ndage, MIT), cherry-picked with their authors:
  stuck mouse buttons (upstream PR #87, with our change: only a menu that takes the mouse triggers it, every held button
  is released), the smithing menu's freed entry after tempering (`bSmithingMenuStaleEntry`), the shadow map stub's
  stack alignment.
- `src/fixes/dovakarn_package_guards.h`: AI package race crash guards, `[Dovakarn]` switches in EngineFixes.toml. The
  file is derived from Crowd Engine 2.2.5 (uniwars, GPL-3.0-or-later; its source was read while writing it) and is
  GPL-3.0-or-later, not MIT (COPYING-GPL-3.0.txt). A DLL that includes it is distributed under GPL-3.0-or-later as a
  whole, with this branch (`dovakarn/r68`) as its source; aers' Engine Fixes code stays MIT. Byte-checked;
  catches are logged every 30 s (EngineFixes.log and, through `DovakarnHeapDamageSink`, the Dovakarn client's log).
- `src/patches/dovakarn_fast_decompress.cpp`: compressed plugin records inflate with libdeflate (vcpkg `libdeflate`,
  decompression + zlib only); `bDecompressStats` logs every loading screen's decompression time. `test\inflate.cmd
  <plugins>` runs the same code over every compressed record of real plugins (sizes, untouched streams on refusal,
  speed); with `ZLIB127` set to zlib 1.2.7's source it times the game's own zlib version on the same records.
  `bFastLZ4` decodes archive (BSA) files with LZ4 1.10 (vcpkg `lz4`) instead of the game's LZ4 1.7.1. `test\lz4.cmd
  <archives>` decodes every LZ4 file of real archives the game's way (sizes, frame ends, damaged frames, speed); with
  `LZ4171` set to LZ4 r131's `lib` folder it builds the same test against 1.7.1 and runs both alternately.
- `src/patches/dovakarn_pool_caps.cpp`: `iCbpcThreads` / `iFsmpThreads` cap CBPC's ConcRT pool and FSMP's TBB pool
  (both one thread per logical CPU as they ship, neither has a setting). The preload `Initialize()` registers an ntdll
  DLL-load notification; when cbp.dll or hdtsmp64.dll is mapped, before its own start-up, the pool-size static is set.
  Only for the builds read (cbp.dll 1.7.3 size 0x123000 stamp 0x6ac2ab07; hdtsmp64.dll size 0x41b000 stamp 0x6a8f44a9)
  and their instruction bytes; anything else is left as it ships. The outcome is logged at kPostLoad.
- A fresh build folder makes vcpkg resolve the 2024 baseline's port versions from git and build boost from source (45+
  minutes). Copying another fork worktree's `buildae\dovakarn\vcpkg_installed` with the same `cmake/ports` and
  configuring with `-DVCPKG_MANIFEST_INSTALL=OFF` skips that (libdeflate v1.25 and LZ4 v1.10.0 then built once from
  source with `/MT`, their CMake files in `share\libdeflate` and `share\lz4`).

## The package guards stopped every game from starting (found and fixed 22/12/2026)

The build of 20/12/2026 (d7bcfa9) ended in an unhandled C++ exception inside `Initialize()`, before the game's own code ran. Cause: the
stubs in `dovakarn_package_guards.h` jumped and called through `qword[...]`. Xbyak 7.28 refuses a sized operand there and throws
`ERR_BAD_MEM_SIZE` ("bad mem size") while the first stub is assembled; `ptr[...]`, as in Engine Fixes' other stubs, is accepted. Nothing
was wrong with the guarded places or their bytes, and the log only stopped after "installed weapon block scaling fix".

- Every operand is `ptr[...]` now, and a guard that cannot be built is named in the log and left out: it no longer ends the game.
- The five `[Dovakarn]` guard switches are **off by default** until they have been through a game run. On for one PC: a file
  `Data\SKSE\Plugins\EngineFixesCustom.toml` with `[Dovakarn]` and the switches as `= true` (read once, at the game's start).
- `test\guards.cmd <unpacked SkyrimSE.exe> <versionlib-1-6-1170-0.bin>` maps the real exe without starting it, installs the guards over
  it and enters all 25 places with healthy, missing and freed objects: 1,344 checks. `PLANT=1` builds it with the old mistake, and it fails.
  Run it after any change to that header, before the DLL goes near a game.
