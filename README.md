# Engine Fixes

> **Dovakarn fork.** This branch (`dovakarn/perf`) is SSE Engine Fixes 7.0.20 by aers
> (https://github.com/aers/EngineFixesSkyrim64) with one performance change made for the Dovakarn multiplayer server:
> the BSLightingShader force-alpha-test fix, which runs once per draw call, now caches the shader vtable address at
> install, tests the alpha-test flag first and calls the original function through its trampoline directly instead of
> SafetyHook's lock-taking `call()`. Behaviour is unchanged. How to build it: [DOVAKARN-BUILD.md](DOVAKARN-BUILD.md).
> MIT licensed like the original ([LICENSE](LICENSE), copyright aers). All credit for Engine Fixes goes to aers; please
> report problems with this build to Dovakarn, not upstream.
