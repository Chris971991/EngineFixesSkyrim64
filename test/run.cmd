@echo off
rem Builds and runs heap_guard_test.cpp against the allocator EngineFixes.dll is linked with (build the fork first).
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d "%~dp0"
set I=..\buildae\dovakarn\vcpkg_installed\x64-windows-static
if not exist out mkdir out
cl /nologo /std:c++20 /EHsc /O2 /MT /D__TBB_NO_IMPLICIT_LINKAGE=1 /D__TBBMALLOC_NO_IMPLICIT_LINKAGE=1 /I %I%\include heap_guard_test.cpp /Foout\ /Feout\guard.exe /link %I%\lib\tbbmalloc.lib Advapi32.lib || exit /b 1
out\guard.exe %*
