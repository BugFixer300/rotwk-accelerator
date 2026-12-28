@echo off
rem One click: the release in ..\dist - tapi32.dll (the accelerator, loaded by the game itself from its own folder), d3d9.dll + dxvk\ (DXVK chosen for the graphics card), dxvk.conf,
rem bfme2_accel.ini, README.txt and INSTALL.txt. Needs Visual Studio 2022 Build Tools with the C++ workload.
setlocal
set VCV=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars32.bat
if not exist "%VCV%" set VCV=C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars32.bat
if not exist "%VCV%" ( echo Visual Studio 2022 Build Tools not found - install them with "Desktop development with C++". & pause & exit /b 1 )
call "%VCV%" >nul 2>&1
cd /d "%~dp0"
echo === rpmalloc ===
cl /nologo /O2 /MT /W3 /I..\vendor\rpmalloc /DENABLE_ADAPTIVE_THREAD_CACHE=1 /DGLOBAL_CACHE_MULTIPLIER=2 /c ..\vendor\rpmalloc\rpmalloc.c
if errorlevel 1 ( echo RPMALLOC BUILD FAILED & pause & exit /b 2 )
echo === tapi32.dll (the accelerator - copy it into the game folder beside game.dat) ===
rc /nologo /d AOTR_PROXY /fo version_proxy.res version.rc
if errorlevel 1 ( echo RESOURCE BUILD FAILED & pause & exit /b 3 )
cl /nologo /O2 /MT /W3 /DAOTR_PROD /DAOTR_PROXY /LD /I..\vendor\rpmalloc /Fo:proxy_ /Fe:tapi32.new.dll aotr_accel.cpp rpmalloc.obj version_proxy.res /link kernel32.lib user32.lib advapi32.lib /MAP
if errorlevel 1 ( echo TAPI32 BUILD FAILED & pause & exit /b 4 )
echo === d3d9.dll (picks DXVK 3.2.1, DXVK 2.6.2 or Windows' Direct3D 9 for this PC's graphics card) ===
cl /nologo /O2 /MT /W3 /GS- /LD /Fo:select_ /Fe:d3d9.new.dll d3d9_select.cpp /link kernel32.lib user32.lib libcmt.lib libvcruntime.lib libucrt.lib /ENTRY:SelEntry /MAP
if errorlevel 1 ( echo D3D9 SELECTOR BUILD FAILED & pause & exit /b 5 )
set ACC=..\dist\accelerator
if not exist ..\dist mkdir ..\dist
if exist "..\dist\BFME2 Accelerator" if not exist "%ACC%" move "..\dist\BFME2 Accelerator" "%ACC%" >nul
if exist "..\dist\BFME2 Accelerator" rmdir /s /q "..\dist\BFME2 Accelerator"
if not exist "%ACC%\dxvk" mkdir "%ACC%\dxvk"
rem files an earlier build put loose in dist (now inside the accelerator folder)
if exist ..\dist\dxvk rmdir /s /q ..\dist\dxvk
if exist ..\dist\dxvk.conf del /q ..\dist\dxvk.conf
if exist ..\dist\bfme2_accel.ini if not exist "%ACC%\bfme2_accel.ini" move /y ..\dist\bfme2_accel.ini "%ACC%\bfme2_accel.ini" >nul
copy /y tapi32.new.dll ..\dist\tapi32.dll >nul
copy /y d3d9.new.dll ..\dist\d3d9.dll >nul
copy /y ..\vendor\dxvk\d3d9_dxvk3.dll "%ACC%\dxvk\d3d9_dxvk3.dll" >nul
copy /y ..\vendor\dxvk\d3d9_dxvk2.dll "%ACC%\dxvk\d3d9_dxvk2.dll" >nul
copy /y ..\vendor\dxvk\d3d9_dxvk1.dll "%ACC%\dxvk\d3d9_dxvk1.dll" >nul
copy /y ..\vendor\dxvk\README.txt "%ACC%\dxvk\README.txt" >nul
copy /y ..\packaging\dxvk.conf "%ACC%\dxvk.conf" >nul
copy /y ..\packaging\README.txt ..\dist\README.txt >nul
copy /y ..\packaging\INSTALL.txt ..\dist\INSTALL.txt >nul
rem the settings as shipped; a settings file that is already there (yours) is left alone
if not exist "%ACC%\bfme2_accel.ini" copy /y ..\packaging\bfme2_accel.default.ini "%ACC%\bfme2_accel.ini" >nul
echo.
echo === done: ..\dist ===
dir /b /s ..\dist
pause
