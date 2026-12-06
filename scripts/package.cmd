@echo off
rem Builds the Windows package dist\SignalLab-<version>-win64.zip:
rem   Studio and the Windows runtime with the Qt and MSVC runtime DLLs next to them,
rem   the QNX 8.0 x86_64 builds of signallab-runtime / -vboard / -load, examples, docs, licenses.
rem Usage: scripts\package.cmd   (after build-windows.cmd windows-release and build-qnx.cmd)
setlocal

if "%SIGNALLAB_QT_DIR%"=="" set "SIGNALLAB_QT_DIR=C:\Qt\6.8.3\msvc2022_64"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
rem "call" first: cmd strips the quotes of a for /f command that starts with a quoted path containing (x86)
for /f "usebackq tokens=*" %%i in (`call "%%VSWHERE%%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
if "%VSDIR%"=="" (
  echo Visual Studio with C++ tools not found.
  exit /b 1
)
rem Packaging needs no compiler: the MSVC runtime is taken from the installation below.

cd /d "%~dp0.."
set "WIN=build\windows-release"
set "QNX=build\qnx-x86_64-release"
for %%f in ("%WIN%\signallab-studio.exe" "%WIN%\signallab-runtime.exe" "%QNX%\signallab-runtime" "%QNX%\signallab-vboard" "%QNX%\signallab-load" "%QNX%\signallab-ctl") do (
  if not exist %%f (
    echo missing %%~f: run scripts\build-windows.cmd windows-release and scripts\build-qnx.cmd first
    exit /b 1
  )
)
for /f "usebackq tokens=*" %%v in (`"%WIN%\signallab-runtime.exe" --version`) do set "VER=%%v"
set "NAME=SignalLab-%VER%-win64"
set "OUT=dist\%NAME%"
if exist "%OUT%" rmdir /s /q "%OUT%"
if exist "dist\%NAME%.zip" del "dist\%NAME%.zip"
mkdir "%OUT%" "%OUT%\qnx-x86_64" "%OUT%\examples" "%OUT%\docs\images" "%OUT%\licenses" || exit /b 1

rem Windows programs and their runtime
copy /y "%WIN%\signallab-studio.exe" "%OUT%\" >nul || exit /b 1
copy /y "%WIN%\signallab-runtime.exe" "%OUT%\" >nul || exit /b 1
call "%SIGNALLAB_QT_DIR%\bin\windeployqt.exe" --release --no-translations --no-system-d3d-compiler --no-opengl-sw --no-compiler-runtime "%OUT%\signallab-studio.exe" >nul || exit /b 1
rem No DirectX shader compiler (dxcompiler.dll, dxil.dll): Studio uses Qt Widgets only (no Qt Quick,
rem OpenGL or RHI), which never loads it; windeployqt adds it only inside a Visual Studio environment.
if exist "%OUT%\dxcompiler.dll" del "%OUT%\dxcompiler.dll"
if exist "%OUT%\dxil.dll" del "%OUT%\dxil.dll"
copy /y "%SIGNALLAB_QT_DIR%\plugins\platforms\qoffscreen.dll" "%OUT%\platforms\" >nul
rem MSVC runtime, app-local (allowed by the Visual Studio redistribution terms)
set "CRT="
rem the newest toolset version that has an x64 runtime (VC\Redist\MSVC\<version>\x64)
for /d %%v in ("%VSDIR%\VC\Redist\MSVC\1*") do for /d %%d in ("%%v\x64\Microsoft.VC*.CRT") do set "CRT=%%d"
if "%CRT%"=="" (
  echo MSVC runtime redistributable not found under %VSDIR%\VC\Redist\MSVC
  exit /b 1
)
copy /y "%CRT%\*.dll" "%OUT%\" >nul || exit /b 1

rem QNX programs (Studio finds them in qnx-x86_64 next to itself)
copy /y "%QNX%\signallab-runtime" "%OUT%\qnx-x86_64\" >nul || exit /b 1
copy /y "%QNX%\signallab-vboard" "%OUT%\qnx-x86_64\" >nul || exit /b 1
copy /y "%QNX%\signallab-load" "%OUT%\qnx-x86_64\" >nul || exit /b 1
copy /y "%QNX%\signallab-ctl" "%OUT%\qnx-x86_64\" >nul || exit /b 1

rem Examples, documentation, licenses
copy /y examples\*.slpipe.json "%OUT%\examples\" >nul || exit /b 1
mkdir "%OUT%\examples\recordings"
copy /y examples\recordings\*.csv "%OUT%\examples\recordings\" >nul || exit /b 1
rem Python blocks with their trained models, and the Python SDK (design time only)
mkdir "%OUT%\examples\blocks"
copy /y examples\blocks\*.* "%OUT%\examples\blocks\" >nul || exit /b 1
rem Example ONNX models
mkdir "%OUT%\examples\models"
copy /y examples\models\*.onnx "%OUT%\examples\models\" >nul || exit /b 1
rem Tutorials (Help menu) and the same text as pages
mkdir "%OUT%\examples\tutorials"
copy /y examples\tutorials\*.md "%OUT%\examples\tutorials\" >nul || exit /b 1
mkdir "%OUT%\docs\tutorials"
copy /y docs\tutorials\*.md "%OUT%\docs\tutorials\" >nul || exit /b 1
mkdir "%OUT%\python\signallab"
copy /y python\signallab\*.py "%OUT%\python\signallab\" >nul || exit /b 1
copy /y python\requirements.lock.txt "%OUT%\python\" >nul || exit /b 1
rem Data preparation for the projects on real data (docs/PROJECTS.md) and their published results
mkdir "%OUT%\python\tools"
copy /y python\tools\get_project_data.py "%OUT%\python\tools\" >nul || exit /b 1
copy /y python\tools\get_ims_data.py "%OUT%\python\tools\" >nul || exit /b 1
copy /y python\tools\sl_paths.py "%OUT%\python\tools\" >nul || exit /b 1
mkdir "%OUT%\docs\projects"
copy /y docs\projects\*.json "%OUT%\docs\projects\" >nul || exit /b 1
rem QNX target: the script that builds and starts the QNX 8.0 VirtualBox VM (needs the QNX SDP)
mkdir "%OUT%\scripts"
copy /y scripts\qnx-vm.cmd "%OUT%\scripts\" >nul || exit /b 1
copy /y README.md "%OUT%\" >nul || exit /b 1
copy /y CHANGELOG.md "%OUT%\" >nul || exit /b 1
copy /y LICENSE "%OUT%\LICENSE.txt" >nul || exit /b 1
copy /y THIRD_PARTY_NOTICES.md "%OUT%\" >nul || exit /b 1
for %%f in (STUDIO PROTOCOL BLOCK_SDK DSP_CONTRACT WRITE_A_BLOCK PYTHON_BLOCKS REAL_DATA ONNX PROJECTS ALGORITHM_ANALYSIS) do copy /y docs\%%f.md "%OUT%\docs\" >nul
copy /y docs\images\*.png "%OUT%\docs\images\" >nul
rem the video's cover, linked from the README
mkdir "%OUT%\docs\devpost"
copy /y docs\devpost\cover.png "%OUT%\docs\devpost\" >nul || exit /b 1
copy /y docs\images\*.svg "%OUT%\docs\images\" >nul 2>nul
rem What the README links to, so that its links work in the package too: the codelab, the video
rem script, the ADRs, the licence under its repository name and the QNX EULA where it is in the repository
mkdir "%OUT%\docs\codelab\images" "%OUT%\docs\adr" "%OUT%\installer"
copy /y docs\codelab\*.md "%OUT%\docs\codelab\" >nul || exit /b 1
copy /y docs\codelab\images\*.png "%OUT%\docs\codelab\images\" >nul || exit /b 1
copy /y docs\VIDEO_SCRIPT.md "%OUT%\docs\" >nul || exit /b 1
copy /y docs\adr\*.md "%OUT%\docs\adr\" >nul || exit /b 1
copy /y LICENSE "%OUT%\LICENSE" >nul || exit /b 1
copy /y installer\QNX_EULA.txt "%OUT%\installer\" >nul || exit /b 1
rem links to files the package does not have (sources, planning documents) point to the repository on GitHub
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\package_links.ps1 -Out "%OUT%" || exit /b 1
copy /y third_party\pocketfft\LICENSE.md "%OUT%\licenses\pocketfft-LICENSE.md" >nul
copy /y third_party\nlohmann_json\LICENSE.MIT "%OUT%\licenses\nlohmann_json-LICENSE.MIT" >nul
copy /y third_party\doctest\LICENSE.txt "%OUT%\licenses\doctest-LICENSE.txt" >nul
rem Qt is used under the LGPL-3.0: ship its text and the GPL-3.0 it builds on.
copy /y third_party\qt\LGPL-3.0.txt "%OUT%\licenses\" >nul || exit /b 1
copy /y third_party\qt\GPL-3.0.txt "%OUT%\licenses\" >nul || exit /b 1
rem The QNX programs are distributed under BlackBerry's Exhibit B EULA: ship its text with them.
copy /y installer\QNX_EULA.txt "%OUT%\licenses\" >nul || exit /b 1

powershell -NoProfile -Command "Compress-Archive -Path '%OUT%' -DestinationPath 'dist\%NAME%.zip' -Force" || exit /b 1
for %%z in ("dist\%NAME%.zip") do echo Package: %%~fz  (%%~zz bytes)
endlocal
exit /b 0
