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
- Every block is real-time safe: `prepare()` allocates, `process()` never does. A test replaces
  `operator new` and fails any block that allocates in the loop.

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

## Project timeline

SignalLab was created for this hackathon: its first commit is from 20 November 2026, inside the
submission period. The public repository starts from one squashed commit of 5 December 2026; the
full development history (about 60 commits from 20 November on) is kept in a private repository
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
- Video (YouTube, public): `https://youtu.be/Wiy595N5u6M`
  (QNX parts for reviewers: 0:39–0:56 and 1:17–2:06)
- Codelab / tutorial (Best Codelab bonus): `https://github.com/bugra-yildirim/qnx-signallab/blob/main/docs/codelab/index.md`
- Build and run instructions: README, section *Try it* (QNX 8.0, VirtualBox x86_64 target, QNX SDP 8.0 QCC)
