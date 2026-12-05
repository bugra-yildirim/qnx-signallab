@echo off
rem Copy the QNX build of signallab-runtime to the target and run it there.
rem Usage: scripts\qnx-run.cmd [signallab-runtime arguments...]
rem   e.g. scripts\qnx-run.cmd info
rem   QNX_VM_IP     target address (default 192.168.56.10)
rem   QNX_SSH_KEY   private key (default %USERPROFILE%\.ssh\id_ed25519)
rem   QNX_PRESET    build preset to deploy (default qnx-x86_64-release)
setlocal

if "%QNX_VM_IP%"=="" set "QNX_VM_IP=192.168.56.10"
if "%QNX_SSH_KEY%"=="" set "QNX_SSH_KEY=%USERPROFILE%\.ssh\id_ed25519"
if "%QNX_PRESET%"=="" set "QNX_PRESET=qnx-x86_64-release"

set "REMOTE_DIR=/data/signallab/bin"
set "SSH_OPTS=-o BatchMode=yes -o ConnectTimeout=10 -o LogLevel=ERROR -o MACs=hmac-sha2-256-etm@openssh.com,hmac-sha2-256 -i "%QNX_SSH_KEY%""
set "BIN=%~dp0..\build\%QNX_PRESET%\signallab-runtime"

if not exist "%BIN%" (
  echo %BIN% not found. Run scripts\build-qnx.cmd %QNX_PRESET% first.
  exit /b 1
)

ssh %SSH_OPTS% root@%QNX_VM_IP% "mkdir -p %REMOTE_DIR%" || exit /b 1
scp -q %SSH_OPTS% "%BIN%" root@%QNX_VM_IP%:%REMOTE_DIR%/signallab-runtime || exit /b 1
ssh %SSH_OPTS% root@%QNX_VM_IP% "chmod +x %REMOTE_DIR%/signallab-runtime && %REMOTE_DIR%/signallab-runtime %*"
exit /b %ERRORLEVEL%
