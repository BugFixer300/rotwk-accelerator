@echo off
rem The DIAGNOSTIC build (build 178): the same accelerator as build_release.bat, plus the frame-by-frame performance report
rem ("diag:" lines, aotr_perfdiag.inc) and the game-thread sampler ("gs:" lines, every second below 60 fps). For testing only.
rem Output: ..\dist_diag\tapi32.dll and d3d9.dll - put them in the game folder instead of the release ones; the accelerator
rem folder (settings, caches, DXVK) stays as it is. Needs Visual Studio 2022 Build Tools with the C++ workload.
setlocal
set VCV=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars32.bat
if not exist "%VCV%" set VCV=C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars32.bat
if not exist "%VCV%" ( echo Visual Studio 2022 Build Tools not found - install them with "Desktop development with C++". & pause & exit /b 1 )
call "%VCV%" >nul 2>&1
cd /d "%~dp0"
echo === rpmalloc ===
cl /nologo /O2 /MT /W3 /I..\vendor\rpmalloc /DENABLE_ADAPTIVE_THREAD_CACHE=1 /DGLOBAL_CACHE_MULTIPLIER=2 /c ..\vendor\rpmalloc\rpmalloc.c
if errorlevel 1 ( echo RPMALLOC BUILD FAILED & pause & exit /b 2 )
echo === tapi32.dll - DIAGNOSTIC ===
rc /nologo /d AOTR_PROXY /fo version_proxy.res version.rc
if errorlevel 1 ( echo RESOURCE BUILD FAILED & pause & exit /b 3 )
cl /nologo /O2 /MT /W3 /DAOTR_PROD /DAOTR_PROXY /DAOTR_DIAGBUILD /LD /I..\vendor\rpmalloc /Fo:diag_ /Fe:tapi32.diag.dll aotr_accel.cpp rpmalloc.obj version_proxy.res /link kernel32.lib user32.lib advapi32.lib /MAP
if errorlevel 1 ( echo TAPI32 DIAGNOSTIC BUILD FAILED & pause & exit /b 4 )
echo === d3d9.dll (the same selector as the release) ===
cl /nologo /O2 /MT /W3 /GS- /LD /Fo:select_ /Fe:d3d9.new.dll d3d9_select.cpp /link kernel32.lib user32.lib libcmt.lib libvcruntime.lib libucrt.lib /ENTRY:SelEntry /MAP
if errorlevel 1 ( echo D3D9 SELECTOR BUILD FAILED & pause & exit /b 5 )
if not exist ..\dist_diag mkdir ..\dist_diag
copy /y tapi32.diag.dll ..\dist_diag\tapi32.dll >nul
copy /y d3d9.new.dll ..\dist_diag\d3d9.dll >nul
copy /y ..\packaging\DIAGNOSTIC_TEST.txt ..\dist_diag\DIAGNOSTIC_TEST.txt >nul
echo.
echo === done: ..\dist_diag ===
dir /b ..\dist_diag
pause
