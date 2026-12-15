@echo off
setlocal
pushd "%~dp0" || exit /b 1
if not exist out mkdir out
if not exist out exit /b 1
set "TEMP=%CD%\out"
set "TMP=%TEMP%"
if /i "%VSCMD_ARG_TGT_ARCH%"=="x64" goto compile
for /f "delims=" %%i in ('"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -prerelease -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath') do set "VSROOT=%%i"
if not defined VSROOT (
    if exist "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" set "VSROOT=C:\Program Files\Microsoft Visual Studio\18\Community"
)
if not defined VSROOT (
    if exist "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" set "VSROOT=C:\Program Files\Microsoft Visual Studio\2022\Community"
)
if not defined VSROOT (
    echo Use an x64 MSVC developer prompt with C++20 tools installed.
    exit /b 1
)
call "%VSROOT%\VC\Auxiliary\Build\vcvars64.bat" || exit /b 1

:compile
set "FLAGS=/nologo /std:c++20 /permissive- /utf-8 /EHsc /W4 /WX /O2 /Gy /MT /DNOMINMAX /I..\include"
pushd out
cl %FLAGS% /c ..\src\color.cpp ..\src\theme.cpp ..\src\palette.cpp ..\src\theme_manager.cpp || exit /b 1
lib /nologo color.obj theme.obj palette.obj theme_manager.obj /OUT:wave_theme.lib || exit /b 1
cl %FLAGS% ..\tests\theme_tests.cpp wave_theme.lib /Fetheme_tests.exe /link /incremental:no /opt:ref /opt:icf || exit /b 1
theme_tests.exe || exit /b 1
cl %FLAGS% ..\tests\theme_bench.cpp wave_theme.lib /Fetheme_bench.exe /link /incremental:no /opt:ref /opt:icf || exit /b 1
theme_bench.exe || exit /b 1
popd
popd
