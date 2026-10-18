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
