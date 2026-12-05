@echo off
rem Run the C++ test suite and the example pipeline on the QNX target.
rem Usage: scripts\qnx-test.cmd   (after scripts\build-qnx.cmd)
rem   QNX_VM_IP, QNX_SSH_KEY, QNX_PRESET as in qnx-run.cmd
setlocal

if "%QNX_VM_IP%"=="" set "QNX_VM_IP=192.168.56.10"
if "%QNX_SSH_KEY%"=="" set "QNX_SSH_KEY=%USERPROFILE%\.ssh\id_ed25519"
if "%QNX_PRESET%"=="" set "QNX_PRESET=qnx-x86_64-release"

set "R=/data/signallab"
set "SSH_OPTS=-o BatchMode=yes -o ConnectTimeout=10 -o LogLevel=ERROR -o MACs=hmac-sha2-256-etm@openssh.com,hmac-sha2-256 -i "%QNX_SSH_KEY%""
set "BUILD=%~dp0..\build\%QNX_PRESET%"
set "SRC=%~dp0.."

ssh %SSH_OPTS% root@%QNX_VM_IP% "rm -rf %R%/fixtures %R%/examples %R%/tmp %R%/example_run && mkdir -p %R%/bin %R%/fixtures %R%/examples %R%/tmp" || exit /b 1
scp -q %SSH_OPTS% "%BUILD%\signallab_tests" "%BUILD%\signallab-runtime" root@%QNX_VM_IP%:%R%/bin/ || exit /b 1
scp -q %SSH_OPTS% "%SRC%\tests\fixtures\dsp_cases.json" "%SRC%\tests\fixtures\filter_cases.json" "%SRC%\tests\fixtures\ml_cases.json" "%SRC%\tests\fixtures\onnx_cases.json" root@%QNX_VM_IP%:%R%/fixtures/ || exit /b 1
scp -q %SSH_OPTS% "%SRC%\examples\fan_basic.slpipe.json" root@%QNX_VM_IP%:%R%/examples/ || exit /b 1

echo === signallab_tests on QNX ===
ssh %SSH_OPTS% root@%QNX_VM_IP% "cd %R%/bin && chmod +x signallab_tests signallab-runtime && SIGNALLAB_FIXTURE_DIR=%R%/fixtures SIGNALLAB_TMP_DIR=%R%/tmp ./signallab_tests" || exit /b 1

echo === example pipeline on QNX ===
ssh %SSH_OPTS% root@%QNX_VM_IP% "%R%/bin/signallab-runtime run %R%/examples/fan_basic.slpipe.json --out %R%/example_run > /dev/null" || exit /b 1
if not exist "%BUILD%\example_run" mkdir "%BUILD%\example_run"
rem No trailing backslash before the closing quote: \" would escape it.
scp -q %SSH_OPTS% root@%QNX_VM_IP%:%R%/example_run/* "%BUILD%\example_run" || exit /b 1
echo Results copied to %BUILD%\example_run

echo === /dev/signallab and least privilege on QNX ===
rem A short live run: the health text, devctl status, live tuning (devctl set) and stop, uid 1000 with setuid(0) refused,
rem the paths gone after the run, the summary written as qnxuser (docs/adr/009).
ssh %SSH_OPTS% root@%QNX_VM_IP% "slay -f signallab-runtime 2>/dev/null; slay -f signallab-vboard 2>/dev/null; rm -f %R%/bin/signallab-vboard %R%/bin/signallab-ctl" >nul 2>&1
scp -q %SSH_OPTS% "%BUILD%\signallab-vboard" "%BUILD%\signallab-ctl" root@%QNX_VM_IP%:%R%/bin/ || exit /b 1
scp -q %SSH_OPTS% "%SRC%\examples\fan_live.slpipe.json" root@%QNX_VM_IP%:%R%/examples/ || exit /b 1
ssh %SSH_OPTS% root@%QNX_VM_IP% "cd %R%/bin && chmod +x signallab-vboard signallab-ctl && mkdir -p %R%/tmp/live && chmod 777 %R%/tmp/live && (./signallab-vboard > %R%/tmp/vboard.log 2>&1 < /dev/null &) && sleep 0.5 && (./signallab-runtime live %R%/examples/fan_live.slpipe.json --fit 10 --duration 30 --port 0 --out %R%/tmp/live > %R%/tmp/live.log 2>&1 < /dev/null &) && sleep 5 && cat /dev/signallab/health && ./signallab-ctl status && ./signallab-ctl set alarm threshold 42 | grep -q 'alarm.threshold = 42' && ! ./signallab-ctl set alarm latch 1 2>/dev/null && pidin -p signallab-runtime users | grep -q ' 1000 ' && grep -q 'setuid(0) refused' /dev/signallab/status && ./signallab-ctl stop && sleep 2 && ! test -e /dev/signallab/health && grep -q 'setuid(0) refused' %R%/tmp/live/live_summary.json && echo '/dev/signallab and least privilege: ok'; rc=$?; slay -f signallab-runtime 2>/dev/null; slay -f signallab-vboard 2>/dev/null; exit $rc" || exit /b 1
echo === UDP stream source on QNX ===
rem live --board none with source.udp, fed by "signallab-runtime stream" on the same target; one NaN chunk is bad data.
scp -q %SSH_OPTS% "%SRC%\examples\udp_stream.slpipe.json" root@%QNX_VM_IP%:%R%/examples/ || exit /b 1
ssh %SSH_OPTS% root@%QNX_VM_IP% "mkdir -p %R%/examples/recordings" || exit /b 1
scp -q %SSH_OPTS% "%SRC%\examples\recordings\fan_bearing_wear.csv" root@%QNX_VM_IP%:%R%/examples/recordings/ || exit /b 1
ssh %SSH_OPTS% root@%QNX_VM_IP% "cd %R%/bin && mkdir -p %R%/tmp/udp && chmod 777 %R%/tmp/udp && (./signallab-runtime live %R%/examples/udp_stream.slpipe.json --board none --duration 7 --port 0 --out %R%/tmp/udp > %R%/tmp/udp.log 2>&1 < /dev/null &) && sleep 1 && ./signallab-runtime stream %R%/examples/recordings/fan_bearing_wear.csv --seconds 4 --nan-at 2 && sleep 7 && grep -q 'bad_data_steps.: 1' %R%/tmp/udp/live_summary.json && grep -q 'paced by source' %R%/tmp/udp.log && echo 'UDP stream source: ok'; rc=$?; slay -f signallab-runtime 2>/dev/null; exit $rc" || exit /b 1
endlocal
