@echo off
rem Configure, build and test the Windows host build.
rem Usage: scripts\build-windows.cmd [windows-debug|windows-release]
setlocal

set "PRESET=%~1"
if "%PRESET%"=="" set "PRESET=windows-debug"

if "%SIGNALLAB_QT_DIR%"=="" set "SIGNALLAB_QT_DIR=C:\Qt\6.8.3\msvc2022_64"

set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
rem "call" first: cmd strips the quotes of a for /f command that starts with a quoted path containing (x86)
for /f "usebackq tokens=*" %%i in (`call "%%VSWHERE%%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
if "%VSDIR%"=="" (
  echo Visual Studio with C++ tools not found.
  exit /b 1
)

rem vcvars64 may report an error from its own vswhere lookup and still set up the environment:
rem check the compiler instead of its exit code
call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul
where cl >nul 2>nul || (echo MSVC environment not set up by vcvars64.bat & exit /b 1)

cd /d "%~dp0.."
cmake --preset %PRESET% || exit /b 1
cmake --build --preset %PRESET% || exit /b 1

rem Make Studio start by double-click: Qt runtime next to the exe, plus the offscreen
rem platform plugin used by the automated UI tests (windeployqt only copies "windows").
set "BIN=build\%PRESET%"
if exist "%BIN%\signallab-studio.exe" (
  set "DEPLOY_MODE=--release"
  if /i "%PRESET%"=="windows-debug" set "DEPLOY_MODE=--debug"
  call "%SIGNALLAB_QT_DIR%\bin\windeployqt.exe" %DEPLOY_MODE% --no-translations --no-system-d3d-compiler --no-opengl-sw "%BIN%\signallab-studio.exe" >nul || exit /b 1
  if /i "%PRESET%"=="windows-debug" (
    copy /y "%SIGNALLAB_QT_DIR%\plugins\platforms\qoffscreend.dll" "%BIN%\platforms\" >nul
  ) else (
    copy /y "%SIGNALLAB_QT_DIR%\plugins\platforms\qoffscreen.dll" "%BIN%\platforms\" >nul
  )
)

ctest --preset %PRESET% || exit /b 1

endlocal
