```bat
@echo off
rem Builds VH-BT Real Walk on Windows with MSVC.
rem Builds tests, DLL, analysis tool and generates the INI.
setlocal
set CONFIG=%~1
if "%CONFIG%"=="" set CONFIG=Release

if defined VCToolsInstallDir goto :build

set "VSINSTALLER=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer"
for /f "usebackq delims=" %%i in (`"%VSINSTALLER%\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
if not defined VSDIR goto :novs

set "PATH=%PATH%;%VSINSTALLER%"
call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1

:build
cd /d "%~dp0"
set BUILD=build\msvc-%CONFIG%

cmake -S . -B %BUILD% -G Ninja -DCMAKE_BUILD_TYPE=%CONFIG% || exit /b 1
cmake --build %BUILD% || exit /b 1

%BUILD%\freewalk_generate_ini.exe || exit /b 1

ctest --test-dir %BUILD% --output-on-failure || exit /b 1

echo.
echo Built DLL: %BUILD%\VH-BT-Real-Walk.dll
exit /b 0

:novs
echo Visual Studio with C++ tools was not found.
exit /b 1
```
