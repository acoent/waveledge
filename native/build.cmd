@echo off
setlocal
pushd "%~dp0" || exit /b 1
if not exist out mkdir out
if not exist out exit /b 1
set "TEMP=%CD%\out"
set "TMP=%TEMP%"
if /i "%VSCMD_ARG_TGT_ARCH%"=="x64" goto compile
for /f "delims=" %%i in ('"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath') do set "VSROOT=%%i"
if not defined VSROOT (
    echo Use an x64 MSVC developer prompt with the Windows SDK and C++/WinRT headers.
    exit /b 1
)
call "%VSROOT%\VC\Auxiliary\Build\vcvars64.bat" || exit /b 1

:compile
call theme\build.cmd || exit /b 1
call lyrics\build.cmd || exit /b 1
set "FLAGS=/nologo /std:c++20 /permissive- /utf-8 /EHsc /W4 /O2 /Gy /MT /DUNICODE /D_UNICODE /DWINRT_NO_SOURCE_LOCATION /DNOMINMAX /Isrc /I..\lyrics\include /I..\theme\include"
pushd out
rc /nologo /fo waveledge.res ..\src\waveledge.rc || exit /b 1
cl %FLAGS% /I..\src ..\tests\model.cpp /Fetests.exe || exit /b 1
tests.exe || exit /b 1
cl %FLAGS% /I..\src ..\tests\controls.cpp /Fecontrols.exe || exit /b 1
controls.exe || exit /b 1
cl %FLAGS% /I..\src ..\tests\view.cpp ..\src\render.cpp /Fetestrender.exe /link waveledge.res windowsapp.lib ole32.lib user32.lib dwrite.lib ..\theme\out\wave_theme.lib d2d1.lib windowscodecs.lib || exit /b 1
testrender.exe || exit /b 1
cl %FLAGS% /I..\src ..\tests\motion.cpp render.obj /Femotion.exe /link waveledge.res windowsapp.lib ole32.lib user32.lib dwrite.lib ..\theme\out\wave_theme.lib d2d1.lib windowscodecs.lib || exit /b 1
motion.exe || exit /b 1
cl %FLAGS% /I..\src ..\tests\lifecycle_test.cpp ..\src\settings.cpp ..\src\lifecycle.cpp /Felifecycle_test.exe /link comdlg32.lib user32.lib shell32.lib ole32.lib uuid.lib windowsapp.lib || exit /b 1
lifecycle_test.exe || exit /b 1
cl %FLAGS% /I..\src ..\tests\stress.cpp render.obj settings.obj /Festress.exe /link waveledge.res windowsapp.lib oleacc.lib oleaut32.lib uuid.lib user32.lib shell32.lib ole32.lib ..\theme\out\wave_theme.lib d2d1.lib dwrite.lib windowscodecs.lib psapi.lib || exit /b 1
if /i "%~1"=="profile" (
    cl %FLAGS% /I..\src /DWAVE_PROFILE ..\tests\lifetime.cpp ..\tests\stress.cpp render.obj settings.obj /Felifetime.exe /link waveledge.res windowsapp.lib oleacc.lib oleaut32.lib uuid.lib user32.lib shell32.lib ole32.lib ..\theme\out\wave_theme.lib d2d1.lib dwrite.lib windowscodecs.lib psapi.lib || exit /b 1
    popd
    popd
    exit /b 0
)
cl %FLAGS% /I..\src /DWAVE_INTEGRATION ..\tests\lyrics_integration.cpp ..\tests\stress.cpp ..\src\lyrics_controller.cpp render.obj settings.obj ..\lyrics\out\wave_lyrics.lib /Felyrics_integration.exe /link waveledge.res windowsapp.lib winhttp.lib oleacc.lib oleaut32.lib uuid.lib user32.lib shell32.lib ole32.lib ..\theme\out\wave_theme.lib d2d1.lib dwrite.lib windowscodecs.lib psapi.lib || exit /b 1
lyrics_integration.exe || exit /b 1
cl %FLAGS% /I..\src ..\tests\visuals.cpp ..\src\overlay.cpp ..\src\lifecycle.cpp ..\src\settings_window.cpp stress.obj render.obj settings.obj /Fevisuals.exe /link waveledge.res windowsapp.lib comdlg32.lib dwmapi.lib oleacc.lib oleaut32.lib uuid.lib user32.lib shell32.lib ole32.lib gdi32.lib ..\theme\out\wave_theme.lib d2d1.lib dwrite.lib windowscodecs.lib psapi.lib || exit /b 1
visuals.exe || exit /b 1
cl %FLAGS% /I..\src ..\tests\settings_ui.cpp ..\src\settings_window.cpp render.obj settings.obj /Fesettings_ui.exe /link waveledge.res windowsapp.lib dwmapi.lib oleacc.lib oleaut32.lib uuid.lib user32.lib shell32.lib ole32.lib gdi32.lib ..\theme\out\wave_theme.lib d2d1.lib dwrite.lib windowscodecs.lib || exit /b 1
settings_ui.exe || exit /b 1
cl %FLAGS% /I..\src ..\src\overlay.cpp ..\src\lifecycle.cpp ..\src\settings.cpp ..\src\settings_window.cpp ..\src\audio.cpp ..\src\media.cpp ..\src\render.cpp ..\src\lyrics_controller.cpp ..\src\main.cpp ..\lyrics\out\wave_lyrics.lib winhttp.lib /FeWaveledgeNative.exe /link /subsystem:windows /incremental:no /opt:ref /opt:icf waveledge.res comdlg32.lib dwmapi.lib oleacc.lib oleaut32.lib shell32.lib uuid.lib windowsapp.lib ole32.lib user32.lib gdi32.lib dwrite.lib ..\theme\out\wave_theme.lib d2d1.lib windowscodecs.lib || exit /b 1
cl %FLAGS% /I..\src ..\tests\desktop.cpp overlay.obj lifecycle.obj settings.obj settings_window.obj audio.obj media.obj render.obj lyrics_controller.obj ..\lyrics\out\wave_lyrics.lib winhttp.lib /Fedesktop.exe /link /subsystem:console waveledge.res /incremental:no /opt:ref /opt:icf comdlg32.lib dwmapi.lib oleacc.lib oleaut32.lib shell32.lib uuid.lib windowsapp.lib ole32.lib user32.lib gdi32.lib dwrite.lib ..\theme\out\wave_theme.lib d2d1.lib windowscodecs.lib || exit /b 1
desktop.exe || exit /b 1
popd
popd
