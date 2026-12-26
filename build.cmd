@echo off
rem Builds bin\Overlook.exe (x64, static CRT, no runtime dependencies).
setlocal
cd /d "%~dp0"
rem Needs Visual Studio 2022 or later (any edition, or the Build Tools) with "Desktop development
rem with C++" and a Windows 11 SDK. Run it from a plain Command Prompt, where vswhere finds the x64 tools, or from
rem an x64 Native Tools one. The usual Developer Command Prompt builds 32-bit programs, so it is refused.
if /i "%VSCMD_ARG_TGT_ARCH%"=="x64" where cl >nul 2>nul && goto :build
if defined VSCMD_ARG_TGT_ARCH if /i not "%VSCMD_ARG_TGT_ARCH%"=="x64" goto :notx64
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" goto :novs
set "VSDIR="
for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
if not defined VSDIR goto :novs
call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
goto :build
:novs
echo Visual Studio with the C++ x64 tools was not found. Install "Desktop development with C++".
exit /b 1
:notx64
echo This prompt builds for %VSCMD_ARG_TGT_ARCH%, and Overlook is x64 only. Run build.cmd from a plain Command Prompt, or from
echo "x64 Native Tools Command Prompt for VS".
exit /b 1

:build

if not exist obj mkdir obj
if not exist bin mkdir bin

rc /nologo /fo obj\app.res res\app.rc || exit /b 1

rem What falls in the weather effects is placed and drawn by these two shaders.
fxc /nologo /O3 /T vs_4_0 /E VsMain /Vn kFallVs /Fh obj\fall_vs.h src\fall.hlsl || exit /b 1
fxc /nologo /O3 /T ps_4_0 /E PsMain /Vn kFallPs /Fh obj\fall_ps.h src\fall.hlsl || exit /b 1

rem /DEPENDENTLOADFLAG:0x800 (LOAD_LIBRARY_SEARCH_SYSTEM32): the DLLs the exe imports load from System32 only,
rem never from the exe's own folder (often Downloads), where a planted dwmapi.dll would otherwise win.
rem /Zi and /DEBUG write bin\Overlook.pdb, which turns the addresses in a crash report into names. The code is the same
rem without it, and /PDBALTPATH keeps this folder's path out of the exe.
cl /nologo /std:c++20 /utf-8 /O2 /Zi /MT /EHsc /W4 /permissive- /GS /sdl /guard:cf ^
   /DUNICODE /D_UNICODE /DWIN32_LEAN_AND_MEAN /DNOMINMAX /D_WIN32_WINNT=0x0A00 ^
   /Iobj /Foobj\ /Fdobj\ ^
   src\main.cpp src\settings.cpp src\desktop.cpp src\render.cpp src\wallpaper.cpp src\color.cpp src\weather.cpp src\weatherline.cpp src\selftest.cpp src\icons.cpp src\media.cpp src\inifile.cpp src\newsettings.cpp src\settingswindow.cpp src\settingsuia.cpp src\weatherfx.cpp src\clouds.cpp src\fall.cpp src\sky.cpp src\net.cpp src\update.cpp src\tools.cpp src\desktopwatch.cpp src\fxwatch.cpp src\screensaver.cpp obj\app.res ^
   /Fe:bin\Overlook.exe ^
   /link /SUBSYSTEM:WINDOWS /MANIFEST:NO /DEBUG /INCREMENTAL:NO /PDBALTPATH:%%_PDB%% /OPT:REF /OPT:ICF /guard:cf /CETCOMPAT /DEPENDENTLOADFLAG:0x800 ^
   user32.lib gdi32.lib shell32.lib ole32.lib advapi32.lib shcore.lib ^
   d2d1.lib dwrite.lib windowscodecs.lib winhttp.lib wtsapi32.lib windowsapp.lib d3d11.lib dxgi.lib dcomp.lib dxguid.lib uuid.lib dwmapi.lib comdlg32.lib uiautomationcore.lib oleacc.lib || exit /b 1

copy /y fonts\OFL.txt bin\OFL.txt >nul
echo Built bin\Overlook.exe
