@echo off
rem Builds the Windows installer dist\SignalLab-<version>-setup.exe with Inno Setup 6:
rem   the package of scripts\package.cmd (Studio, the Windows and QNX programs, examples, docs)
rem   and the Plant 07 demo data (installer\DATA_NOTICE.txt), taken from the data folder
rem   (Documents\SignalLab\data or SIGNALLAB_DATA):
rem     ims_m01_scenario.csv   python\tools\get_ims_data.py --scenario
rem     skab\valve1\1.csv      python\tools\get_project_data.py skab
rem Usage: scripts\installer.cmd   (after build-windows.cmd windows-release and build-qnx.cmd)
rem   ISCC   Inno Setup's compiler (default: found in the user's or the machine's Programs)
setlocal

cd /d "%~dp0.."
call scripts\package.cmd || exit /b 1
for /f "usebackq tokens=*" %%v in (`"build\windows-release\signallab-runtime.exe" --version`) do set "VER=%%v"

if "%ISCC%"=="" (
  for %%p in ("%LOCALAPPDATA%\Programs\Inno Setup 6\ISCC.exe" "%ProgramFiles(x86)%\Inno Setup 6\ISCC.exe" "%ProgramFiles%\Inno Setup 6\ISCC.exe") do (
    if exist %%p set "ISCC=%%~p"
  )
)
if "%ISCC%"=="" (
  echo Inno Setup 6 not found: winget install JRSoftware.InnoSetup, or set ISCC.
  exit /b 1
)

rem The data folder, as python\tools\sl_paths.py finds it (Documents may be redirected)
set "SRC=%SIGNALLAB_DATA%"
if "%SRC%"=="" for /f "usebackq tokens=*" %%d in (`powershell -NoProfile -Command "[Environment]::GetFolderPath('MyDocuments')"`) do set "SRC=%%d\SignalLab\data"
for %%f in ("%SRC%\ims_m01_scenario.csv" "%SRC%\skab\valve1\1.csv" "%SRC%\skab\LICENSE.txt") do (
  if not exist %%f (
    echo missing %%~f: see the comment at the top of this script
    exit /b 1
  )
)
set "DATA=dist\installer-data"
if exist "%DATA%" rmdir /s /q "%DATA%"
mkdir "%DATA%\skab\valve1" || exit /b 1
copy /y "%SRC%\ims_m01_scenario.csv" "%DATA%\" >nul || exit /b 1
copy /y "%SRC%\skab\valve1\1.csv" "%DATA%\skab\valve1\" >nul || exit /b 1
copy /y "%SRC%\skab\LICENSE.txt" "%DATA%\skab\" >nul || exit /b 1
copy /y installer\DATA_NOTICE.txt "%DATA%\README.txt" >nul || exit /b 1

rem The licence page: SignalLab's MIT licence, then the QNX components and BlackBerry's Exhibit B EULA
set "LIC=dist\installer-license.txt"
rem UTF-8 with a byte-order mark, so that Inno Setup shows the names in the licence correctly
powershell -NoProfile -Command "$t = [IO.File]::ReadAllText('LICENSE') + [Environment]::NewLine + [Environment]::NewLine + [IO.File]::ReadAllText('installer\QNX_EULA.txt'); [IO.File]::WriteAllText('%LIC%', $t, (New-Object Text.UTF8Encoding $true))" || exit /b 1
findstr /C:"[EXHIBIT-B-TEXT" installer\QNX_EULA.txt >nul && echo WARNING: installer\QNX_EULA.txt still lacks the text of Exhibit B: paste it before publishing a release
"%ISCC%" /Q "/DVersion=%VER%" "/DSourceDir=%CD%\dist\SignalLab-%VER%-win64" "/DDataDir=%CD%\%DATA%" "/DLicenseFile=%CD%\%LIC%" installer\signallab.iss || exit /b 1
for %%z in ("dist\SignalLab-%VER%-setup.exe") do echo Installer: %%~fz  (%%~zz bytes)
endlocal
exit /b 0
