# Devpost submission

Paste-ready text for the submission form.

---

**Project name:** QNX SignalLab

**Elevator pitch (tagline):** Design machine-monitoring algorithms on Windows, run them as a
real-time loop on QNX 8.0 in one click, and prove that they fail safe.

**Category:** Developer Tooling & Host Tools

**Built with:** c++, qnx, qnx-sdp-8.0, qt, cmake, ninja, virtualbox, onnx, pytorch, python, numpy, scipy

---

## Inspiration

Machines in a plant are watched by algorithms, and those algorithms live in two worlds. Engineers
design them on a desktop, with plots, recordings and trial and error, and then someone rewrites
them for the real-time target, where timing, priorities and failure behaviour decide whether the
machine is protected. The rewrite is where the algorithm and its safety get lost.

We wanted one tool in which an engineer designs on Windows and the *same code* runs on QNX 8.0, and
in which the QNX side is more than a POSIX port: real-time scheduling, resource managers, message
passing, kernel timeouts and a watchdog doing real work.

## What it does

**SignalLab Studio** (Windows) is a small, MATLAB-like workbench for condition monitoring. You
build a pipeline from blocks (filters, spectra, envelope analysis, learned limits, anomaly
detectors, AI models, a **Formula** block for your own rules, GPIO and PWM outputs), try it on
recordings, and deploy it with one click to a **QNX 8.0 target**, where `signallab-runtime` runs it
as a `SCHED_FIFO` loop and a **virtual industrial I/O board** (a QNX resource manager) drives LEDs,
a buzzer and a motor drive.

Two live demos on real data, both in the codelab:

- **Before the Breakdown (motor bearing M-01).** NASA's IMS run-to-failure bearing data, replayed
  at its recorded 20 kHz. No machine learning: envelope analysis and the energy at the bearing's
  defect frequency, limits learned from the healthy start. An early warning and a critical alarm
  light the LEDs and slow the drive. Run over the whole test, the same pipeline warns 68 hours and
  goes critical 58 hours before the failure, without a false alarm.
- **The Silent Sensor (water pump P-01).** SKAB pump data streamed over UDP with sequence numbers.
  A 1-D convolutional autoencoder from PyTorch (ONNX, run by SignalLab's own C++ interpreter on
  QNX) gives a maintenance advisory; the safe state comes only from rules: bad data and a silent
  sensor. A one-line Formula rule (`[Volume Flow RateRMS] < 31`) catches the valve fault without
  the model's false alarm.

And it **fails safe**: kill the runtime and the board's own watchdog puts the outputs into their
safe state; let the loop fall below a CPU load and the same happens; stop the sensor and a bounded
wait hands control back to the loop (on the virtual board's sensor, a QNX kernel timeout,
`TimerTimeout`; on network rows, a read timeout).

**Create QNX target** builds the target too: it checks the PC (VirtualBox, the Windows hypervisor,
the QNX SDP, SSH), builds a QNX 8.0 x86_64 image with the SDP's `mkqnximage`, boots it and installs
the programs. **Compare** runs a pipeline on Windows and QNX and shows they agree, output by output.

## Why QNX for this

A machine protection has to act on time, and keep acting when part of the system fails. That is
what QNX is built for, and what SignalLab uses:

- **Determinism.** The monitoring loop runs at a fixed `SCHED_FIFO` priority above best-effort
  work, paced by a kernel timer pulse. The priority experiment shows in a minute what happens when
  it is not.
- **Fault isolation.** On the microkernel, drivers and applications are separate processes. The
  I/O board is its own resource manager: when the monitoring process is killed, the board's
  watchdog still puts the outputs into their safe state.
- **Bounded waits.** A read from the board's sensor carries a kernel timeout, so a silent sensor
  cannot stall the loop.
- **A path to production.** Plants, rail and vehicles already run QNX, and QNX offers
  safety-certified variants of its OS for industrial and automotive safety standards (IEC 61508,
  ISO 26262), so a monitor designed and proven this way has somewhere to go.

## How we built it

- One Qt-free **C++17 core** (DSP, block SDK, pipeline engine, ONNX interpreter, a physical fan
  model), compiled with MSVC for Studio and with **QCC from QNX SDP 8.0** for the target. Studio is
  Qt 6 Widgets.
- The blocks of the real-time loop are real-time safe: `prepare()` allocates, `process()` never
  does. A test replaces `operator new` and fails any block it runs that allocates in the loop. It
  runs every built-in block except three: the CSV recorder (`output.recorder`), which writes files
  and is marked as not real-time safe, and the two file sources (`source.recording`,
  `source.rows`), which load their whole file in `prepare()`.

**Where QNX does the work:**

| File | QNX |
|---|---|
| `apps/vboard/main.cpp`, `src/plant/virtual_board.cpp` | The virtual I/O board is a **resource manager** (`iofunc`/`dispatch`) serving `/dev/gpio/0..27` and `/dev/vboard/*`; a sensor read is held with `_RESMGR_NOREPLY` and answered by `MsgReply` from a 1 ms **timer pulse**; `io_unblock` releases readers whose timeout expired; a **watchdog** applies the safe outputs when the runtime stops kicking it. |
| `apps/runtime/live.cpp` | The loop at **`SCHED_FIFO`** priority, paced by the blocking sensor read or by `timer_create` + `SIGEV_PULSE` + `MsgReceivePulse`; a lock-free queue hands telemetry to a lower-priority thread. |
| `src/io/vboard_backend.cpp` | Board access is POSIX file I/O, i.e. QNX messages to the resource manager; the sensor read carries a **`TimerTimeout`**, so a silent sensor ends in a safe state. |
| `apps/runtime/device.cpp`, `include/signallab/qnx_device.h`, `apps/ctl/main.cpp` | The running loop is itself a **resource manager**: `/dev/signallab/health`, `/status`, and **`devctl()`** commands (status, acknowledge, stop, live tuning) used by `signallab-ctl`. |
| `apps/runtime/device.cpp` | **Least privilege**: `procmgr_ability()` keeps only the priority ability and locks the rest, the runtime drops to `qnxuser`, `setuid(0)` is refused. |
| `src/core/log.cpp` | Events in QNX's **system log** (`slog2`); named threads (`rt-loop`, `telemetry`, `control`, `dev-signallab` in the runtime, `resmgr` in the board) for `pidin`. |
| `apps/studio/targetwizard.cpp` | Builds the target with the SDP's **`mkqnximage`** (x86_64, VirtualBox). |
| `cmake/toolchains/qnx.cmake`, `scripts/build-qnx.cmd`, `scripts/qnx-test.cmd` | The QNX 8.0 cross build (x86_64 and aarch64le) and the test suite that runs on the target. |

- **Testing**: the C++ unit and parity tests run on Windows and on the QNX target; an automated UI
  self-test drives every Studio page, including live runs on QNX and the Windows = QNX comparison.

## How we know it works

- **The same results on Windows and QNX.** Compare runs one pipeline and one fault scenario on
  both and checks every output step by step; they agree to floating-point rounding. The DSP and
  filter blocks match NumPy/SciPy references, and the ONNX autoencoder's scores in C++ match
  PyTorch's to 3.5e-7 (relative), over every SKAB experiment.
- **Every injected fault ends in the safe state.** The UI self-test drives the live runs on the
  QNX target and checks each case: an injected NaN, a silent UDP sender, a stalled sensor (the
  kernel timeout), a killed runtime (the board watchdog), and the loop placed below a CPU load
  (the watchdog again). Acknowledge only leaves the safe state once good data flows.
- **No allocation in the real-time loop.** A unit test replaces `operator new` and runs 34 of
  the 37 built-in blocks for 200 steps after warm-up; any allocation in `Engine::step()` fails
  it. The three it leaves out are the CSV recorder (marked not real-time safe) and the two file
  sources, which load their file in `prepare()`.
- **Scored on real data, causally.** On the whole NASA IMS bearing test, the M-01 pipeline warns
  68.3 h and goes critical 57.8 h before the end, with no false alarm before hour 85, for every
  limit factor from 1.5 to 12. On public benchmarks: C-MAPSS FD001 RMSE 14.7 cycles on the 100
  test engines; the UCI hydraulic rig's cooler, valve and pump 100 % and accumulator 80.8 % on
  held-out blocks; SKAB 33 of 34 anomalies found.
- **Tests that anyone can run.** `ctest`: 79 C++ test cases (unit and parity, also run on the QNX
  target with `scripts\qnx-test.cmd`), the runtime, and Studio's self-test (151 checks on
  Windows; `--selftest --qnx` adds the live checks on the target). A fresh clone of this
  repository builds without a warning for Windows and for QNX 8.0 x86_64 and aarch64le.

## Challenges we ran into

- **The Windows hypervisor and VirtualBox**: with Hyper-V or WSL 2 on, QNX hung at boot; Studio
  now checks for it and says so.
- **Windows' own OpenSSH** fails against QNX's sshd with "Corrupted MAC on input"; every call pins
  the MAC.
- **A monitor that warns too often is ignored**: the SKAB autoencoder raises false alarms, so it
  became an advisory and the safe state stayed with rules.
- **Honest timing in a VM**: a virtual machine's timing depends on the host, so Studio measures on
  the user's own target instead of quoting numbers.

## Accomplishments that we're proud of

- *What you designed is what runs*: the Compare page and the test suite show Windows and QNX
  agreeing to floating-point rounding, on every output.
- Three independent layers of safety: the engine's safe state, a bounded wait on every sensor read
  (a kernel timeout on the board's sensor), and a board watchdog that does not depend on the
  runtime.
- Real data, scored honestly: two live demos and four projects on public data sets.
- A codelab that teaches QNX 8.0 along the way: `mkqnximage`, `pidin`, `slog2info`,
  `SCHED_FIFO`, resource managers and `devctl()`, and in its last part the reader builds a QNX
  program of their own with `qcc` that talks to the running monitor.

## What we learned

QNX message passing makes a device simulator behave like a real driver: blocking reads, unblock
requests and kernel timeouts work exactly as with hardware. And priorities are a design decision:
the priority experiment shows in one minute what a protection loop below a CPU load means.

## What's next

A real Raspberry Pi 4/5 I/O backend (the aarch64le build exists), block packages and C++ block
plug-ins, generating C++ from a pipeline, OPC UA / MQTT outputs, multi-channel monitoring.

## More videos

- [From Desktop to Edge, part by part](https://youtu.be/qPSZNbdOwTA) (5:53): the codelab on
  camera, from building the QNX 8.0 target to a QNX program of your own.

## Project timeline

SignalLab was created for this hackathon: its first commit is from 20 November 2026, inside the
submission period. The public repository starts from one squashed commit of 5 December 2026; the
full development history (about 70 commits from 20 November on) is kept in a private repository
and can be shown to the judges on request.

## Data and licences

SignalLab is MIT-licensed. Data: NASA IMS bearing data (U.S. Government work) and SKAB (GPL-3.0),
with notices in the repository. Built with QNX SDP 8.0 under its non-commercial licence; the QNX
programs in the release are distributed under BlackBerry's Exhibit B EULA; QNX timing results are
not published. QNX is a trademark of BlackBerry Limited; this project is not affiliated
with or endorsed by BlackBerry or QNX.

---

**Links for the form**

- Repository: `https://github.com/bugra-yildirim/qnx-signallab`
- Video (YouTube, public): `https://youtu.be/dMKd7sEI8KY`
  (QNX parts for reviewers: 0:39–0:56 and 1:17–2:06)
- Codelab / tutorial (Best Codelab bonus): `https://github.com/bugra-yildirim/qnx-signallab/blob/main/docs/codelab/index.md`
  (walkthrough video: `https://youtu.be/qPSZNbdOwTA`)
- Build and run instructions: README, section *Try it* (QNX 8.0, VirtualBox x86_64 target, QNX SDP 8.0 QCC)

**Build and run instructions** (the form field "QNX version, target and toolchain used"):

```text
QNX version: QNX 8.0 (QNX Software Development Platform 8.0, GA 8.0.6; the free non-commercial licence works).

Target: a QNX 8.0 x86_64 virtual machine in VirtualBox 7, built from the SDP with mkqnximage --type=vbox. SignalLab Studio builds it for you (Target > Create QNX target...), or scripts\qnx-vm.cmd build. VirtualBox rather than QEMU because mkqnximage's QEMU backend has no networking on Windows hosts. An aarch64le (Raspberry Pi 4/5) build also compiles.

Toolchain: QNX SDP 8.0 qcc (GCC 12.2, libc++) through CMake and Ninja with cmake/toolchains/qnx.cmake (scripts\build-qnx.cmd). Windows side: MSVC (Visual Studio 2022 or later) and Qt 6.8.

Run it without building:
1. Install SignalLab-2.0.0-setup.exe from https://github.com/bugra-yildirim/qnx-signallab/releases (no administrator rights needed; it contains the QNX x86_64 programs and the demo data).
2. Install VirtualBox 7 and QNX SDP 8.0 (to %USERPROFILE%\qnx800); turn the Windows hypervisor off (bcdedit /set hypervisorlaunchtype off, then Restart).
3. In Studio: Target > Create QNX target... (checks the PC, runs mkqnximage, boots the VM, installs the programs).
4. Open plant07_m01_bearing, Live > Run on: QNX 8.0 target > Deploy and run.

Build from source (Windows):
scripts\build-windows.cmd windows-release   (Studio, runtime, tests)
scripts\build-qnx.cmd                       (QNX 8.0 x86_64 programs with qcc)
scripts\qnx-test.cmd                        (unit and parity tests on the QNX target)

Step by step: README, section "Try it", and the codelab https://github.com/bugra-yildirim/qnx-signallab/blob/main/docs/codelab/index.md
```

**How the project meets the main technology requirement** (the form field):

```text
SignalLab is both a host tool for QNX 8.0 development and software that runs on QNX 8.0.

QNX products used:
- QNX SDP 8.0 (QNX Everywhere, non-commercial licence): qcc builds the runtime, the virtual I/O board and the command-line tool for x86_64 and aarch64le (cmake/toolchains/qnx.cmake, scripts/build-qnx.cmd).
- mkqnximage from the SDP builds the QNX 8.0 target image; Studio's "Create QNX target" runs it (apps/studio/targetwizard.cpp).
- QNX 8.0 on the target (VirtualBox x86_64): every live run in the video and the codelab runs there.

QNX technologies and where to find them:
- Resource managers (iofunc/dispatch): the virtual I/O board serves /dev/gpio/0..27 and /dev/vboard/* (apps/vboard/main.cpp, src/plant/virtual_board.cpp); the running loop serves /dev/signallab with devctl() commands (apps/runtime/device.cpp, include/signallab/qnx_device.h, apps/ctl/main.cpp).
- Message passing: board access is file I/O, i.e. messages to the board's resource manager; a sensor read is held with _RESMGR_NOREPLY and answered with MsgReply from a 1 ms timer pulse; io_unblock releases readers whose timeout expired (src/plant/virtual_board.cpp, src/io/vboard_backend.cpp).
- Kernel timeouts: the sensor read carries TimerTimeout, so a silent sensor ends in a safe state (src/io/vboard_backend.cpp).
- Real-time scheduling: the loop runs at SCHED_FIFO priority, paced by timer_create + SIGEV_PULSE + MsgReceivePulse or by the blocking sensor read; telemetry goes to a lower-priority thread through a lock-free queue (apps/runtime/live.cpp).
- Fault isolation: the board is a separate process with its own watchdog; killing the runtime puts every output into its safe state.
- Least privilege: procmgr_ability() keeps only the priority ability, the runtime drops to qnxuser (apps/runtime/device.cpp).
- slog2 system log and named threads for pidin (src/core/log.cpp).

In the demo video (https://youtu.be/dMKd7sEI8KY): 0:39-0:56 the QNX runtime and I/O board in the architecture, then the QNX page (threads, the runtime's resource manager, the system log); 1:17-2:06 deploy to QNX, live runs on the target, the watchdog, priorities and the pump.

In the codelab: part 0 (mkqnximage, pidin), part 1 (SCHED_FIFO, slog2info, watchdog), part 2 (devctl on /dev/signallab), part 4 (a QNX program built with qcc that talks to the running loop by message passing; connections and channels in pidin). The codelab on camera: https://youtu.be/qPSZNbdOwTA (0:32 part 0, 4:46 part 4).
```
