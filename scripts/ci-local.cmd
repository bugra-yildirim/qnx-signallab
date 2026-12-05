@echo off
rem The continuous-integration checks, run on this PC (the same steps as .github/workflows/ci.yml):
rem   1. portable core (engine, blocks, DSP, ONNX interpreter, runtime) with MSVC, without Qt,
rem      in a fresh build folder, and its unit, parity and runtime tests;
rem   2. the Python SDK tests (with .venv when it exists, else the python on PATH).
rem The Linux (GCC) build of the same core: scripts/ci-linux.sh on a Linux machine.
rem Usage: scripts\ci-local.cmd
setlocal

set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
rem "call" first: cmd strips the quotes of a for /f command that starts with a quoted path containing (x86)
for /f "usebackq tokens=*" %%i in (`call "%%VSWHERE%%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
if "%VSDIR%"=="" (
  echo Visual Studio with C++ tools not found.
  exit /b 1
)
call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul
where cl >nul 2>nul || (echo MSVC environment not set up by vcvars64.bat & exit /b 1)

cd /d "%~dp0.."
set "B=build\ci-windows"
if exist "%B%" rmdir /s /q "%B%"

echo === core: configure, build, test (MSVC, no Qt)
cmake -S . -B "%B%" -G Ninja -DCMAKE_BUILD_TYPE=Release -DSIGNALLAB_BUILD_DESKTOP=OFF -DSIGNALLAB_BUILD_TESTS=ON || exit /b 1
cmake --build "%B%" || exit /b 1
ctest --test-dir "%B%" --output-on-failure || exit /b 1

echo === Python SDK tests
set "PY=python"
if exist ".venv\Scripts\python.exe" set "PY=.venv\Scripts\python.exe"
"%PY%" -m pytest python/tests -q || exit /b 1

echo === ci-local: all checks passed
endlocal
exit /b 0
