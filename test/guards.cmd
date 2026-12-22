@echo off
rem Builds and runs guards_test.cpp: the package guards' stubs over the real SkyrimSE.exe 1.6.1170, mapped and not started (build the fork first).
rem guards.cmd <unpacked SkyrimSE.exe> <versionlib-1-6-1170-0.bin>      with PLANT=1 it is built with the mistake of 20/12/2026 and must fail
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul
set I=%~dp0..\buildae\dovakarn\vcpkg_installed\x64-windows-static
if not exist "%~dp0out" mkdir "%~dp0out"
set D=
if defined PLANT set D=/DPLANT_SIZED_OPERANDS
cl /nologo /utf-8 /std:c++latest /EHsc /O2 /MT /W3 %D% /I "%I%\include" "%~dp0guards_test.cpp" /Fo"%~dp0out\\" /Fe"%~dp0out\guards.exe" || exit /b 1
"%~dp0out\guards.exe" %*
