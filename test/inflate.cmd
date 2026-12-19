@echo off
rem Builds and runs inflate_test.cpp (the plugin-record fast inflate) against the libdeflate the DLL links (build the fork first).
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d "%~dp0"
set I=..\buildae\dovakarn\vcpkg_installed\x64-windows-static
if not exist out mkdir out
rem set ZLIB127=<zlib 1.2.7 source folder> to also time the game's own zlib version on the same records
if defined ZLIB127 (
  cl /nologo /std:c++20 /EHsc /O2 /MT /DDOV_ZLIB_BENCH /I %I%\include /I %ZLIB127% inflate_test.cpp %ZLIB127%\adler32.c %ZLIB127%\crc32.c %ZLIB127%\inffast.c %ZLIB127%\inflate.c %ZLIB127%\inftrees.c %ZLIB127%\zutil.c /Foout\ /Feout\inflate.exe /link %I%\lib\deflatestatic.lib || exit /b 1
) else (
  cl /nologo /std:c++20 /EHsc /O2 /MT /I %I%\include inflate_test.cpp /Foout\ /Feout\inflate.exe /link %I%\lib\deflatestatic.lib || exit /b 1
)
out\inflate.exe %*
