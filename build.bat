@echo off
setlocal
pushd "%~dp0" || exit /b 1
if "%~1"=="" (set "PLAYER_PYTHON=.venv\Scripts\python.exe") else (set "PLAYER_PYTHON=%~1")
"%PLAYER_PYTHON%" -m PyInstaller --clean --noconfirm --workpath build\waveledge --distpath dist\waveledge Waveledge.spec
set "PLAYER_BUILD_EXIT=%ERRORLEVEL%"
popd
exit /b %PLAYER_BUILD_EXIT%
