@echo off
setlocal
set VSLANG=1033
where cl.exe >nul 2>&1
if errorlevel 1 (
  echo Run this script in an x64 Native Tools Command Prompt for Visual Studio.
  exit /b 1
)
cmake -S "%~dp0." -B "%~dp0build" -G Ninja -DCMAKE_BUILD_TYPE=Release
if not "%errorlevel%"=="0" exit /b %errorlevel%
cmake --build "%~dp0build"
if not "%errorlevel%"=="0" exit /b %errorlevel%
ctest --test-dir "%~dp0build" --output-on-failure
