@echo off
rem Builds and runs lz4_test.cpp (archive LZ4 decoding, bFastLZ4) against the LZ4 1.10 the DLL links (build the fork first).
rem set LZ4171=<lz4 r131 (1.7.1) lib folder> to also build and run it against the game's own LZ4 version, alternately.
rem Arguments: [--chunk <source bytes per call>] <archives>; run it with several chunk sizes (odd, 4096, 65536, 262144).
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d "%~dp0"
set I=..\buildae\dovakarn\vcpkg_installed\x64-windows-static
if not exist out\110 mkdir out\110
cl /nologo /std:c++20 /EHsc /O2 /MT /I %I%\include lz4_test.cpp /Foout\110\ /Feout\lz4-110.exe /link %I%\lib\lz4.lib || exit /b 1
if defined LZ4171 (
  if not exist out\171 mkdir out\171
  cl /nologo /std:c++20 /EHsc /O2 /MT /wd4996 /I %LZ4171% lz4_test.cpp %LZ4171%\lz4.c %LZ4171%\lz4frame.c %LZ4171%\lz4hc.c %LZ4171%\xxhash.c /Foout\171\ /Feout\lz4-171.exe || exit /b 1
  out\lz4-171.exe %* || exit /b 1
  out\lz4-110.exe %* || exit /b 1
  out\lz4-171.exe %* || exit /b 1
)
out\lz4-110.exe %*
