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
set "FLAGS=/nologo /std:c++20 /permissive- /utf-8 /EHsc /W4 /WX /O2 /Gy /MT /DUNICODE /D_UNICODE /DWINRT_NO_SOURCE_LOCATION /DNOMINMAX /I..\include"
set "LIBS=windowsapp.lib winhttp.lib ole32.lib"
pushd out
cl %FLAGS% /c ..\src\utf8.cpp ..\src\parser.cpp ..\src\timeline.cpp ..\src\matching.cpp ..\src\cache.cpp ..\src\local_provider.cpp ..\src\lrclib_provider.cpp ..\src\service.cpp || exit /b 1
lib /nologo utf8.obj parser.obj timeline.obj matching.obj cache.obj local_provider.obj lrclib_provider.obj service.obj /OUT:wave_lyrics.lib || exit /b 1
cl %FLAGS% ..\tests\lyrics_tests.cpp wave_lyrics.lib %LIBS% /Felyrics_tests.exe /link /incremental:no /opt:ref /opt:icf || exit /b 1
lyrics_tests.exe || exit /b 1
cl %FLAGS% ..\tests\provider_tests.cpp wave_lyrics.lib %LIBS% /Feprovider_tests.exe /link /incremental:no /opt:ref /opt:icf || exit /b 1
provider_tests.exe || exit /b 1
cl %FLAGS% ..\tests\lyrics_bench.cpp wave_lyrics.lib %LIBS% /Felyrics_bench.exe /link /incremental:no /opt:ref /opt:icf || exit /b 1
lyrics_bench.exe || exit /b 1
cl %FLAGS% ..\tests\lrclib_smoke.cpp wave_lyrics.lib %LIBS% /Felrclib_smoke.exe || exit /b 1
popd
popd
