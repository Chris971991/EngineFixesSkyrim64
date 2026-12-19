@echo off
rem Builds and runs lz4_test.cpp (archive LZ4 decoding, bFastLZ4) against the LZ4 1.10 the DLL links (build the fork first).
rem Usage: lz4.cmd <archives>. Each archive is decoded the game's way with source chunks of 4093, 4096, 65536 and 262144
rem bytes. Set LZ4171=<lz4 r131 (1.7.1) lib folder> to also build the test against the game's own LZ4 version: each
rem chunk size then runs both, and any LZ4 file whose output differs between them fails the run.
setlocal
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d "%~dp0"
set I=..\buildae\dovakarn\vcpkg_installed\x64-windows-static
if not exist out\110 mkdir out\110
cl /nologo /std:c++20 /EHsc /O2 /MT /I %I%\include lz4_test.cpp /Foout\110\ /Feout\lz4-110.exe /link %I%\lib\lz4.lib || exit /b 1
if defined LZ4171 (
  if not exist out\171 mkdir out\171
  cl /nologo /std:c++20 /EHsc /O2 /MT /wd4996 /I %LZ4171% lz4_test.cpp %LZ4171%\lz4.c %LZ4171%\lz4frame.c %LZ4171%\lz4hc.c %LZ4171%\xxhash.c /Foout\171\ /Feout\lz4-171.exe || exit /b 1
)
if "%~1"=="" exit /b 0
set FAIL=0
for %%c in (4093 4096 65536 262144) do (
  if defined LZ4171 (
    out\lz4-171.exe --chunk %%c --sums out\sums-171-%%c.txt %* || set FAIL=1
  )
  out\lz4-110.exe --chunk %%c --sums out\sums-110-%%c.txt %* || set FAIL=1
  if defined LZ4171 (
    fc /b out\sums-171-%%c.txt out\sums-110-%%c.txt >nul || (echo FAIL: LZ4 1.10 and the game's 1.7.1 differ with %%c-byte chunks ^(out\sums-*-%%c.txt^) & set FAIL=1)
  )
)
if not defined LZ4171 echo NOTE: LZ4171 not set: LZ4 1.10 was checked alone, not compared file by file with the game's 1.7.1
if %FAIL%==0 (echo LZ4 TEST PASS) else (echo LZ4 TEST FAILED)
exit /b %FAIL%
