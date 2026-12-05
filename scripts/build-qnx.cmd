@echo off
rem Cross-compile the headless runner for QNX SDP 8.0.
rem Usage: scripts\build-qnx.cmd [qnx-x86_64-release|qnx-aarch64le-release]
setlocal

set "PRESET=%~1"
if "%PRESET%"=="" set "PRESET=qnx-x86_64-release"

if "%QNX_SDP_DIR%"=="" set "QNX_SDP_DIR=%USERPROFILE%\qnx800"
if not exist "%QNX_SDP_DIR%\qnxsdp-env.bat" (
  echo QNX SDP not found at %QNX_SDP_DIR%. Set QNX_SDP_DIR.
  exit /b 1
)
call "%QNX_SDP_DIR%\qnxsdp-env.bat" >nul || exit /b 1

rem CMake and Ninja come from Visual Studio; no MSVC environment is needed here.
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
rem "call" first: cmd strips the quotes of a for /f command that starts with a quoted path containing (x86)
for /f "usebackq tokens=*" %%i in (`call "%%VSWHERE%%" -latest -products * -property installationPath`) do set "VSDIR=%%i"
set "PATH=%VSDIR%\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin;%VSDIR%\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja;%PATH%"

cd /d "%~dp0.."
cmake --preset %PRESET% || exit /b 1
cmake --build --preset %PRESET% || exit /b 1

endlocal
exit /b 0
