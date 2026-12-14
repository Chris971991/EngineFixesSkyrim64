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
