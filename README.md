# QNX SignalLab

**Design machine-monitoring algorithms on your PC. Run them in real time on QNX 8.0. Prove that
they fail safe.**

SignalLab is a small, MATLAB-like workbench for engineers who keep machines running. You build a
monitoring pipeline from blocks (filters, spectra, envelope analysis, learned limits, AI models,
rules of your own, GPIO and PWM outputs), test it on recordings, and deploy the same C++ code in
one click to a QNX 8.0 target. There it runs as a `SCHED_FIFO` loop that drives the machine
through an industrial I/O board, itself a QNX resource manager, and puts every output into its
safe state when the data turn bad, the sensor goes silent or the monitoring process dies.

Two live demos run on real data: a motor bearing from NASA's IMS run-to-failure test (early
warning 68 hours before the failure, no machine learning) and a water pump from SKAB streamed
over UDP (an AI model advises, rules decide).

![SignalLab Studio, live on QNX 8.0: the M-01 bearing from the NASA IMS test reaches its critical limit; the alarm, the buzzer and both LEDs on the virtual I/O board are on](docs/images/studio_plant07_qnx.png)

## For the judges

<a href="https://youtu.be/dMKd7sEI8KY"><img src="docs/devpost/cover.png" width="420" align="right" alt="Watch the video (2:42)"></a>

- **Video (2:42):** [youtu.be/dMKd7sEI8KY](https://youtu.be/dMKd7sEI8KY). The QNX parts:
  0:39–0:56 (the runtime, the I/O board and the QNX page) and 1:17–2:06 (deploy, live runs on
  the target, watchdog, priorities, the pump).
- **Codelab:** [From Desktop to Edge](docs/codelab/index.md): build a QNX 8.0 target with
  `mkqnximage`, deploy a real-time monitoring loop on real data, prove that it fails safe, and
  write a QNX program of your own with `qcc` that talks to it by message passing.
  Walkthrough video (5:53): [youtu.be/qPSZNbdOwTA](https://youtu.be/qPSZNbdOwTA), the codelab
  part by part on the target.
- **QNX code:** [Why QNX](#why-qnx): resource managers, message passing, `TimerTimeout`,
  `SCHED_FIFO`, a board watchdog and least privilege, file by file.
- **Try it:** install from the [release](https://github.com/bugra-yildirim/qnx-signallab/releases),
  **Target → Create QNX target…**, open `plant07_m01_bearing`, **Live → Deploy and run**
  ([details](#try-it)).

<br clear="right">

> **Simulation, not hardware.** The target is QNX 8.0 x86_64 in VirtualBox. A QNX resource
> manager (`signallab-vboard`) plays the part of a Raspberry Pi with an accelerometer on I²C and
> a fan on PWM/tach pins, using a physical fan-and-bearing model. Nothing here was run on a real
> Pi; the device layout follows the Pi so that a hardware backend can replace the simulation.

## What it does

| | |
|---|---|
| **Pipeline editor** | Blocks with typed ports and described parameters; settings panels are generated from the block descriptions and applied with **Save**; the pipeline is validated by the same engine that runs on QNX. A **Formula** block turns your own rule into a value and an alarm (`[Volume Flow RateRMS] < 30 and Current > 1`), parsed once and evaluated without allocating, the same on Windows and QNX. A data-flow diagram shows the wiring and edits it (drag to connect, disconnect, duplicate, remove); alarm thresholds are suggested from the healthy part of a run. Dark or light theme; every control named for screen readers. |
| **Workspace** | Import CSV / text, WAV and MATLAB `.mat` recordings (or drop them on the window), several channels with units; a zoomable signal plot, a spectrogram and the spectrum and statistics of the visible range. Every plot has two measurement cursors with the statistics between them, peak and harmonic markers, and exports as PNG, SVG or CSV. A **bearing band** suggestion (spectral kurtosis over the whole recording) sets the envelope block's band. |
| **Workbench** | Toolstrip, grouped navigation, a browser of the project's objects (pipelines, recordings, blocks, learned models, targets) and a console for every page's messages. Undo / redo, copy / paste / duplicate of blocks, Preferences, a log file and crash dumps. |
| **AI blocks in Python** | Write a block in Python with any library (scikit-learn, SciPy, NumPy); Studio trains it on frames from the simulated board and turns the result into a model that a C++ engine runs in the real-time loop on QNX. No Python on the device. Ready-made: Isolation Forest, PCA monitor, k-NN distance, fault classifier. Every model is checked: Python = C++ on the training frames, and Windows = QNX. |
| **ONNX models** | A model trained anywhere (PyTorch, Keras, scikit-learn, MATLAB) runs as a block: SignalLab's own C++ interpreter, the same on Windows and QNX, no ONNX Runtime on the target. Dense, convolutional and recurrent networks (Conv, LSTM, GRU, …) and classic ML (trees, SVM, linear). Every model is checked against ONNX Runtime and timed against the loop ([docs/ONNX.md](docs/ONNX.md)). |
| **Learner** | Labelled data from simulator scenarios or recording ranges; several AI blocks trained and compared (accuracy, F1, AUC, time per frame, size, Python = C++), confusion matrix, feature ranking; a **model search** over the blocks' settings within time and size limits; the best one goes into the pipeline in one click. |
| **Real data** | Four projects on public data, each scored with its published protocol, reproduced in C++ inside Studio and compared between Windows and QNX ([docs/PROJECTS.md](docs/PROJECTS.md)): NASA IMS bearing (`ims_bearing`, Mahalanobis on envelope and time features: alarm 67 h before the failure; the live demo M-01, envelope and BPFO energy: early warning 68 h and critical 58 h before it), NASA C-MAPSS turbofan (LSTM, RUL RMSE 14.7 cycles), UCI hydraulic rig (cooler, valve, pump 100 %, accumulator 80.8 % on held-out blocks of cycles), SKAB pump rig (33 of 34 anomalies, with honest caveats; a 1-D conv autoencoder from PyTorch reaches F1 0.77 on 60 s windows). |
| **Live demos on real data** | Two assets of a fictional plant ("Plant 07"), each with a completed and a starter pipeline and a tutorial: **M-01**, a motor bearing from the NASA IMS run-to-failure test replayed live at its recorded 20 kHz, with an early-warning and a critical limit learned from healthy data, LEDs, buzzer and a slowed-down drive, no machine learning; **P-01**, a water pump from SKAB streamed row by row over UDP with sequence numbers, a 1-D conv autoencoder (ONNX) as a maintenance advisory, and a safe state that only the runtime's rules bring (bad data, a silent sensor). The demo data comes with the installer ([PROJECTS.md](docs/PROJECTS.md#plant-07-the-live-demos)). |
| **Predictive maintenance** | Envelope spectrum (bearing defects), order amplitudes following the measured speed (imbalance, with speed² normalisation), computed order tracking with order maps, synchronous averaging and gear metrics (FM0, FM4, NA4), the shaft speed from the vibration alone when there is no tachometer, ISO 20816 velocity RMS with zones, extended time and spectral-shape features, Mahalanobis anomaly score learned from healthy data (optionally robust: Minimum Covariance Determinant), remaining useful life from an exponential degradation trend with a confidence band, or Bayesian with a prior learned from a fleet of run-to-failure recordings. Health-indicator ranking of features (monotonicity, trendability, prognosability). **Batch run** over a folder of recordings and a **run report** (HTML or PDF). |
| **Filter design** | Butterworth (IIR) and window-method FIR: magnitude/phase response, -3 dB points, pass-band delay, before/after on a recording, one click into the pipeline. |
| **Pins and safety** | Every Raspberry Pi pin the pipeline uses, chosen per output, with conflict checks. Each output has a safe state, applied when sensor data stops, the data turn non-finite, deadlines are missed or the run stops, and by a board watchdog if the runtime dies. |
| **Live on QNX** | Deploy, learn a healthy baseline on the target, watch vibration, spectrum, anomaly score, speed and RUL; inject faults (imbalance, bearing defect, wear, sensor stall); measure the alarm reaction time on the board's clock. **Tune thresholds while running**, without a redeploy (also `signallab-ctl set` and `devctl`). Feed a pipeline from a **UDP stream** (a data logger, or `signallab-runtime stream` replaying a recording) or play a recording back in real time. |
| **QNX target in one click** | **Target → Create QNX target…** checks the PC (VirtualBox and its host-only network, the Windows hypervisor, the QNX SDP with `mkqnximage`, OpenSSH and the SSH key), builds a QNX 8.0 x86_64 VM with the SDP, boots it and installs the programs. **Start VM** says when the Windows hypervisor is on and offers to discard a saved state VirtualBox refuses. |
| **Windows ↔ QNX comparison** | The same pipeline and fault scenario on both platforms, every output compared step by step: *what you designed is what runs*. |
| **Tutorials** | Eight step-by-step tutorials inside Studio: the part of the window to use is highlighted, each step completes when you did it, **Do it for me** does it for you. The automated UI test runs every tutorial, so they stay correct. The same text as [pages](docs/tutorials/index.md). |
| **QNX view** | The target's SignalLab threads with scheduling policy and priority (`pidin`), the runtime as a QNX service (`/dev/signallab`, its user and abilities), the QNX system log (`slog2`), a one-click priority-under-load experiment, and a **timing trace** from QNX's system profiler: one step of the loop on the CPUs, its wake-up latency and preemptions. |

## Why QNX

A machine protection has to act on time and keep acting when part of the system fails: a fixed
`SCHED_FIFO` priority above best-effort work, drivers isolated in their own processes (the board's
watchdog outlives a killed runtime), and kernel timeouts on blocking reads. QNX also offers
safety-certified variants of its OS (IEC 61508, ISO 26262), so a monitor proven here has a path to
production.

These are the parts that use QNX itself, not just a POSIX build:

| Where | What |
|---|---|
| [`apps/vboard/main.cpp`](apps/vboard/main.cpp) | The virtual board is a **resource manager** (`iofunc`/`dispatch`) serving `/dev/gpio/0..27` and `/dev/vboard/*`. A sensor read is held with `_RESMGR_NOREPLY` and answered by `MsgReply` from a **1 ms timer pulse** handler; `io_unblock` releases readers whose kernel timeout expired. |
| [`apps/runtime/live.cpp`](apps/runtime/live.cpp) | The real-time loop at **`SCHED_FIFO`** priority, paced by the blocking sensor read or a **`timer_create` + `SIGEV_PULSE` + `MsgReceivePulse`** timer; a lock-free single-producer/single-consumer queue hands telemetry to a normal-priority thread, so the loop never allocates or blocks on the network. |
| [`src/io/vboard_backend.cpp`](src/io/vboard_backend.cpp) | Every board access is a plain POSIX file operation, i.e. a QNX message to the resource manager. The sensor read carries a **`TimerTimeout`** on the send and reply states: if the sensor stops, the loop regains control after a bounded time and puts the outputs into their safe state. |
| [`apps/runtime/device.cpp`](apps/runtime/device.cpp) | The live runtime is itself a **resource manager**: `/dev/signallab/health` and `/status` for any program on the target (`cat`), commands by `write` or **`devctl()`** (`DCMD_SIGNALLAB_STATUS/ACK/STOP/SET`, the last one live tuning, [`include/signallab/qnx_device.h`](include/signallab/qnx_device.h), client [`signallab-ctl`](apps/ctl/main.cpp)). The loop publishes its state through atomics and never waits for it. |
| [`apps/runtime/device.cpp`](apps/runtime/device.cpp) | **Least privilege**: once set up, the runtime locks its abilities with **`procmgr_ability()`** (only `PROCMGR_AID_PRIORITY` stays; spawn, fork, setuid, pathspace, signal, … denied and locked), drops its supplementary groups and becomes `qnxuser`; `setuid(0)` is refused. `pidin -p signallab-runtime users` / `abilities` show it ([ADR-009](docs/adr/009-qnx-device-and-privileges.md)). |
| [`src/plant/virtual_board.cpp`](src/plant/virtual_board.cpp) | Board **watchdog**: kicked every step; if the runtime crashes or hangs, the board applies the safe outputs on its own. |
| [`src/core/log.cpp`](src/core/log.cpp) | Events go to the QNX **system log** (`slog2`, read with `slog2info`), and the threads are named (`rt-loop`, `telemetry`, `control` and `dev-signallab` in the runtime, `resmgr` in the virtual board) so `pidin` shows each with its policy and priority. Studio's **QNX page** shows both and runs the priority-under-load experiment with one click. |

### What you can check on your own target

| Check | How |
|---|---|
| Windows and QNX compute the same outputs | **Compare** runs the same pipeline and fault scenario on both and compares every output step by step: they agree to floating-point rounding. `signallab-studio --selftest --qnx` checks it for a whole predictive pipeline. |
| The DSP and the filter design are right | The parity tests compare them with NumPy/SciPy, on Windows and on the QNX target (`ctest`, `scripts\qnx-test.cmd`). |
| The loop keeps its period | The **Live** page shows the loop time, the timing deviation and deadline misses while it runs; the **QNX** page's timing trace (`tracelogger`) shows one step of the loop on the CPUs. |
| Priority matters | **QNX → Priority under load**: busy `SCHED_FIFO` threads load the CPUs; above them the loop keeps its deadlines, below them it gets no CPU and the board watchdog puts the outputs into their safe state. |
| Failures end in a safe state | **Sensor stall** (the sensor timeout), **Kill runtime** (the board watchdog), a NaN in the data (bad data): each puts the outputs into their configured safe state. |

> QNX timing results are not published in this repository: the QNX non-commercial licence does not allow publishing performance evaluations of QNX without BlackBerry's approval. Every check above can be run on your own QNX 8.0 target.

## Architecture

```mermaid
flowchart LR
  subgraph WIN["Windows PC"]
    S["SignalLab Studio (Qt 6)<br/>workspace · pipeline · filter design<br/>pins · live · compare"]
    E1["engine + blocks (C++17)"]
    SIM["simulated board<br/>(same model)"]
    S --- E1 --- SIM
  end
  subgraph QNX["QNX 8.0 target (VirtualBox)"]
    R["signallab-runtime live<br/>SCHED_FIFO loop · engine + blocks"]
    V["signallab-vboard<br/>resource manager<br/>/dev/gpio · /dev/vboard"]
    R -- "read/write = QNX messages" --> V
  end
  S -- "ssh/scp: install, deploy" --> R
  R -- "TCP 5170: JSON telemetry" --> S
  S -- "commands: faults, ack, stop" --> R
```

One Qt-free C++17 core (`src/`, `include/`) is compiled with MSVC for Studio and with QCC
(GCC 12, libc++) for QNX. Blocks, the pipeline format and the engine are described in
[docs/BLOCK_SDK.md](docs/BLOCK_SDK.md); the board and telemetry interfaces in
[docs/PROTOCOL.md](docs/PROTOCOL.md); the Studio pages in [docs/STUDIO.md](docs/STUDIO.md).
Write your own block: [docs/WRITE_A_BLOCK.md](docs/WRITE_A_BLOCK.md). The [submission video](https://youtu.be/dMKd7sEI8KY) shows the
project working on the QNX target ([docs/VIDEO_SCRIPT.md](docs/VIDEO_SCRIPT.md)).

## Try it

| | |
|---|---|
| **QNX version** | QNX 8.0 (QNX Software Development Platform 8.0, GA 8.0.6; the free non-commercial licence works) |
| **Target** | QNX 8.0 x86_64 virtual machine in VirtualBox 7, built from the SDP with `mkqnximage --type=vbox` (Studio's **Create QNX target…** or `scripts\qnx-vm.cmd build`). VirtualBox, not QEMU: `mkqnximage`'s QEMU backend has no networking on Windows hosts. An aarch64le build (Raspberry Pi 4/5) compiles too; its board I/O backend is future work. |
| **Toolchain** | QNX SDP 8.0 `qcc` (GCC 12.2, libc++) through CMake and Ninja with `cmake/toolchains/qnx.cmake` (`scripts\build-qnx.cmd`); the Windows side with MSVC (Visual Studio 2022 or later) and Qt 6.8 |
| **Host** | Windows 10/11 x64 with VT-x; the portable core also builds on Linux with GCC (`scripts/ci-linux.sh`) |

### A. Windows only (no QNX needed)

Download `SignalLab-<version>-setup.exe` from the [releases](https://github.com/bugra-yildirim/qnx-signallab/releases) and run it (it installs for your
user, without administrator rights, and adds SignalLab Studio to the Start menu), or unzip
`SignalLab-<version>-win64.zip` and run `signallab-studio.exe`. The installer brings the demo
data of the Plant 07 tutorials (excerpts of NASA IMS and SKAB, `examples\data\README.txt`).
The quickest way in is a tutorial: **Help → Tutorials** (F1) or *Learn* on the Start page. Each
step highlights where to click, and **Do it for me** does it
([the same tutorials as pages](docs/tutorials/index.md), to read them without Studio). Or by hand:
Choose **Live → Run on: Windows simulator → Deploy and run**, then apply **Wear rate** and
**Wear growth** under *Fault scenarios*: the anomaly alarm rises, the remaining useful life
counts down and the maintenance LED lights. Every page except the QNX parts works this way.
The first time a pipeline receives a UDP stream (`udp_stream`), Windows Firewall asks whether
Studio may use the network; *Cancel* keeps it to this PC, which is all the example needs.

### B. With the QNX 8.0 target

Requirements (versions used in development in parentheses):

- Windows 10/11 x64 with VT-x, 8 GB RAM
- [QNX Software Development Platform 8.0](https://www.qnx.com/products/everywhere/) with a
  license (the free non-commercial license works), installed to `%USERPROFILE%\qnx800` (GA 8.0.6)
- VirtualBox 7 (7.2.8)
- An SSH key: `ssh-keygen -t ed25519` (uses `%USERPROFILE%\.ssh\id_ed25519`)

> **Turn the Windows hypervisor off for VirtualBox.** With Hyper-V, WSL 2 or memory integrity
> active, VirtualBox falls back to a mode in which QNX hangs at the boot loader. Run
> `bcdedit /set hypervisorlaunchtype off` as administrator and **restart** (use *Restart*, not
> *Shut down*: with Fast Startup a shutdown keeps the old kernel). Undo with `... auto`.

In Studio: **Target → Create QNX target…** checks what is needed (VirtualBox and its
host-only network, the QNX SDP with `mkqnximage`, OpenSSH, the SSH key, which it can create),
builds the QNX 8.0 x86_64 VirtualBox VM with the SDP (2 CPUs, 1 GB, 512 MB for `/data`,
192.168.56.10 by default), boots it, restarts it once if sshd needs it, installs the programs
and makes it the target. The same from a script: `scripts\qnx-vm.cmd build` and
`scripts\qnx-vm.cmd run`; on its very first boot such a VM creates its SSH host keys but does
not accept logins yet, so restart it once (`VBoxManage controlvm signallab-qnx reset`).

Then in Studio: **Target → Check** (VM, SSH, QNX version), **Live → Run on: QNX 8.0 target →
Deploy and run**. Studio installs the QNX programs from its `qnx-x86_64` folder, starts the
virtual board, learns a healthy baseline on the target and starts the real-time loop. Try
*Kill runtime (watchdog test)* and *Sensor stall* to see the safety mechanisms, and
**Compare → Run on Windows and QNX**.

### C. Build from source

Requirements: Visual Studio 2022 or later with the C++ workload (developed with Visual Studio 2026; CMake and Ninja come with it),
Qt 6.8 for MSVC 2022 x64 (`C:\Qt\6.8.3\msvc2022_64`, or set `SIGNALLAB_QT_DIR`), and for the
QNX programs the QNX SDP 8.0 as above.

```bat
scripts\build-windows.cmd windows-release   :: Studio, runtime, tests; runs CTest
scripts\build-qnx.cmd                       :: QNX 8.0 x86_64 programs (needs the SDP)
scripts\qnx-test.cmd                        :: unit and parity tests on the QNX target
scripts\package.cmd                         :: dist\SignalLab-<version>-win64.zip
scripts\installer.cmd                       :: dist\SignalLab-<version>-setup.exe (Inno Setup 6, demo data)
scripts\ci-local.cmd                        :: the CI checks (core without Qt, Python tests) on this PC
build\windows-release\signallab-studio.exe
```

The same CI checks on Linux (GCC): `sh scripts/ci-linux.sh`. On GitHub the `ci` workflow runs
only when started by hand.

Tests: `ctest` runs the C++ unit and parity tests, the runtime, and Studio's automated UI test
(`signallab-studio --selftest`, every page used as a user would; `--selftest --qnx` includes
the live runs on QNX). The Python reference (`python/`, optional) regenerates the parity
fixtures with NumPy/SciPy: `python -m venv .venv`, `.venv\Scripts\pip install -r
python\requirements.lock.txt`, `.venv\Scripts\python -m pytest python\tests`. Training the
C-MAPSS and SKAB Conv-AE projects also needs PyTorch (CPU):
`.venv\Scripts\pip install -r python\requirements-examples.txt --index-url https://download.pytorch.org/whl/cpu`.

## Repository

```
apps/studio      SignalLab Studio (Qt Widgets)
apps/runtime     signallab-runtime: offline runs, live real-time loop, telemetry
apps/vboard      signallab-vboard: the virtual Raspberry Pi (QNX resource manager)
apps/load        signallab-load: CPU load generator for priority experiments
include/, src/   Qt-free core: DSP, block SDK, engine, blocks, fan model, I/O backends
examples/        14 pipelines (below), Python AI blocks, ONNX models, recordings, tutorials
tests/           C++ unit and parity tests; fixtures from the Python reference
python/          independent NumPy/SciPy reference and developer tools
scripts/         build, test, VM and packaging scripts
docs/            documentation; docs/process: verification and planning records
CHANGELOG.md     what changed in each version
```

Example pipelines (`examples/*.slpipe.json`; each file carries a longer description, shown in Studio):

| Pipeline | What it shows |
|---|---|
| `fan_basic` | The simulated fan with an outer-race defect: high-pass filter, spectrum, envelope, features (the offline example of CTest) |
| `fan_live` | Live monitoring on the board: band powers, a learned z-score, alarm LED and buzzer, protective fan duty |
| `fan_monitor` | Predictive maintenance: order tracking with the measured speed, envelope analysis, Mahalanobis, remaining useful life |
| `fan_orders` | Computed order tracking with the tachometer (32 samples per revolution), order spectrum, gear features |
| `udp_stream` | A vibration channel received over UDP (float32, 3200 Hz) from a data logger or `signallab-runtime stream` ([PROTOCOL.md](docs/PROTOCOL.md)) |
| `ims_bearing` | NASA IMS bearing run to failure: envelope band, Mahalanobis, alarm 67 h ahead ([REAL_DATA.md](docs/REAL_DATA.md)) |
| `cmapss_rul` | NASA C-MAPSS turbofan: an LSTM (ONNX) predicts the remaining cycles ([PROJECTS.md](docs/PROJECTS.md)) |
| `hydraulic` | UCI hydraulic rig: one classifier per component (ONNX), LDA or gradient boosting, chosen by cross-validation on the training blocks (LDA for cooler, valve and pump, gradient boosting for the accumulator) |
| `skab_pump` | SKAB water pump: Hotelling's T² with a learned limit |
| `skab_convae` | SKAB water pump in time: a 1-D convolutional autoencoder (ONNX) on 60 s windows |
| `plant07_m01_bearing` | Live demo M-01: the NASA IMS bearing replayed live, early-warning and critical limits (over the whole test: 68 h and 58 h before the failure), LEDs, buzzer, drive ([PROJECTS.md](docs/PROJECTS.md#plant-07-the-live-demos)) |
| `plant07_m01_start` | Its starter: only the signal path, for the tutorial |
| `plant07_p01_pump` | Live demo P-01: the SKAB pump over UDP, Conv-AE advisory, safe state on bad data or a silent sensor |
| `plant07_p01_start` | Its starter: only the signal path, for the tutorial |

## Roadmap

Real Raspberry Pi 4/5 backend (the aarch64le build exists; only the I/O backend changes),
block packages and C++ block plug-ins with a versioned C ABI, generating C++ from a pipeline,
OPC UA / MQTT outputs, multi-channel and multi-device monitoring.

## License

MIT, see [LICENSE](LICENSE). Third-party components and the Qt LGPL notice:
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md). The QNX programs in the release (`qnx-x86_64`)
are built with the QNX SDP 8.0 under its non-commercial licence and distributed under
BlackBerry's Exhibit B EULA ([installer/QNX_EULA.txt](installer/QNX_EULA.txt)): demonstration and
evaluation only, no production use. QNX is a trademark of BlackBerry Limited;
this project is not affiliated with or endorsed by BlackBerry or QNX.
