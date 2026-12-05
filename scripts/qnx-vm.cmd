@echo off
rem Build / start / stop the local QNX 8.0 x86_64 VirtualBox target with mkqnximage.
rem Usage: scripts\qnx-vm.cmd build|run|stop|ip
rem   QNX_VM_DIR   VM working directory (default %USERPROFILE%\qnx_vm\signallab)
rem   QNX_SDP_DIR  SDP install (default %USERPROFILE%\qnx800)
rem   QNX_SSH_PUB  public key allowed to log in as root (default %USERPROFILE%\.ssh\id_ed25519.pub)
rem   QNX_VM_NAME  VM / QNX hostname (default signallab-qnx)
rem   QNX_VM_IP    static IP on the VirtualBox host-only network (default 192.168.56.10)
setlocal

set "ACTION=%~1"
if "%ACTION%"=="" set "ACTION=build"
if "%QNX_VM_DIR%"=="" set "QNX_VM_DIR=%USERPROFILE%\qnx_vm\signallab"
if "%QNX_SDP_DIR%"=="" set "QNX_SDP_DIR=%USERPROFILE%\qnx800"
if "%QNX_SSH_PUB%"=="" set "QNX_SSH_PUB=%USERPROFILE%\.ssh\id_ed25519.pub"
if "%QNX_VM_NAME%"=="" set "QNX_VM_NAME=signallab-qnx"
if "%QNX_VM_IP%"=="" set "QNX_VM_IP=192.168.56.10"

call "%QNX_SDP_DIR%\qnxsdp-env.bat" >nul || exit /b 1
@echo off
rem mkqnximage runs under bash, which strips backslashes: pass forward slashes.
set "QNX_SSH_PUB=%QNX_SSH_PUB:\=/%"
if not exist "%QNX_VM_DIR%" mkdir "%QNX_VM_DIR%"
cd /d "%QNX_VM_DIR%" || exit /b 1

if /i "%ACTION%"=="build" (
  rem --sshd-pregen=no: host-key pregeneration fails on Windows hosts; let sshd create keys on first boot.
  rem Static IP on VirtualBox's host-only network (its DHCP server is disabled by default).
  call mkqnximage --type=vbox --arch=x86_64 --ssh-ident="%QNX_SSH_PUB%" --sshd-pregen=no ^
    --hostname=%QNX_VM_NAME% --ip=%QNX_VM_IP% --cpu=4 --ram=1G
  if not errorlevel 1 (
    echo.
    echo First boot: sshd creates its host keys but refuses logins until the VM restarts once.
    echo After "scripts\qnx-vm.cmd run" shows the login prompt: VBoxManage controlvm %QNX_VM_NAME% reset
  )
  exit /b
)
if /i "%ACTION%"=="run" (
  call mkqnximage --run=-h
  exit /b
)
if /i "%ACTION%"=="stop" (
  call mkqnximage --stop
  exit /b
)
if /i "%ACTION%"=="ip" (
  call mkqnximage --getip
  exit /b
)
echo Unknown action: %ACTION%
exit /b 2
