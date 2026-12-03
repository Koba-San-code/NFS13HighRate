@echo off
rem Builds build\NFS13HighRate.asi (32-bit DLL) with MSVC. Usage: build.cmd [debug]
setlocal
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" ( echo vswhere not found - install Visual Studio 2022 Build Tools with "Desktop development with C++" & exit /b 1 )
for /f "usebackq tokens=*" %%i in (`call "%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSINSTALL=%%i"
if "%VSINSTALL%"=="" ( echo MSVC x86 toolset not found & exit /b 1 )
call "%VSINSTALL%\VC\Auxiliary\Build\vcvars32.bat" >nul 2>&1 || exit /b 1

cd /d "%~dp0"
if not exist build mkdir build
if /i "%1"=="audiocap" (
  rem dev tool: WASAPI loopback recorder for audio A/B tests
  cl /nologo /std:c++17 /W3 /EHsc /O2 /MT /Fo"build\\" scripts\audiocap.cpp /Fe"build\audiocap.exe" /link ole32.lib || exit /b 1
  echo OK: build\audiocap.exe
  exit /b 0
)
set "OPT=/O2 /DNDEBUG"
if /i "%1"=="debug" set "OPT=/Od /Zi /D_DEBUG"
rem /MT: static CRT (no redistributable needed); /arch:SSE2 is the x86 default; /fp:precise keeps float math exact
rc /nologo /fo build\version.res src\version.rc || exit /b 1
cl /nologo /std:c++17 /W4 /wd4100 /wd4201 /wd4324 /EHsc /MT /GS /fp:precise %OPT% /DWIN32_LEAN_AND_MEAN /DNOMINMAX /DUNICODE /D_UNICODE ^
   /Fo"build\\" /Fd"build\\" src\main.cpp src\config.cpp src\diag.cpp src\patch.cpp src\display.cpp src\timecore.cpp src\ratefix.cpp src\audiofix.cpp ^
   /LD /Fe"build\NFS13HighRate.asi" ^
   build\version.res /link /NOLOGO /DLL /SAFESEH /DYNAMICBASE /NXCOMPAT /OPT:REF /OPT:ICF user32.lib winmm.lib || exit /b 1
del build\NFS13HighRate.exp build\NFS13HighRate.lib build\version.res 2>nul
copy /y dist\NFS13HighRate.ini build\NFS13HighRate.ini >nul
echo OK: build\NFS13HighRate.asi
