# From Desktop to Edge: a real-time monitoring loop on QNX 8.0

*A codelab in five parts. About 2.5 hours, most of it waiting for downloads in part 0.*

You are the reliability and embedded-systems engineer of a small plant ("Plant 07"). Two machines
need watching: a motor bearing that sometimes fails without warning, and a water pump whose sensors
talk over the network. In this codelab you design their monitoring on a Windows PC with
**SignalLab Studio**, run it as a real-time loop on **QNX 8.0**, and prove that it fails safe.

**Design. Deploy. Observe. Verify.**

![Plant 07 on QNX 8.0](images/cover.png)

## What you will build

| Part | You build | You learn about QNX |
|---|---|---|
| [0. A QNX 8.0 target](00-qnx-target.md) | QNX SDP 8.0, a QNX 8.0 x86_64 virtual machine made with `mkqnximage`, SSH, SignalLab's programs on it | `mkqnximage`, the target over SSH, `uname`, `pidin`, resource managers under `/dev` |
| [1. Before the Breakdown](01-before-the-breakdown.md) | A bearing monitor on real NASA run-to-failure data: early warning, critical alarm, LEDs, buzzer, drive | `SCHED_FIFO` priorities, threads in `pidin`, the system log (`slog2info`), a hardware-style watchdog |
| [2. The Silent Sensor](02-the-silent-sensor.md) | A pump monitor fed over UDP, with an AI model as a maintenance advisory and a safe state for bad or missing data | network rows with sequence numbers and a bounded wait, the runtime as a resource manager (`/dev/signallab`, `devctl()`) |
| [3. Your own rule](03-your-own-rule.md) | A rule of your own with the **Formula** block, its own LED, tuned while it runs | live tuning through `devctl()` with `signallab-ctl` |
| [4. Your own QNX program](04-your-own-qnx-program.md) | A small C program, built with `qcc` on Windows, that watches the running monitor from the target | `qcc`, message passing with `open()` and `devctl()` on a resource manager, priorities and process isolation |

## What you need

- A Windows 10 or 11 PC (x64) with 8 GB RAM and virtualisation (VT-x / AMD-V) enabled in the BIOS
- About 10 GB of free disk space and an internet connection
- [VirtualBox 7](https://www.virtualbox.org/)
- A free myQNX account and the free non-commercial licence for QNX SDP 8.0
  ([QNX Everywhere](https://www.qnx.com/products/everywhere/))
- `SignalLab-2.0.0-setup.exe` from this repository's [releases](https://github.com/bugra-yildirim/qnx-signallab/releases)
- For part 4: this repository's source (Code → Download ZIP, or `git clone`)

No hardware: the QNX target is a virtual machine, and its I/O board is a QNX resource manager
that plays a Raspberry Pi-style board with LEDs, a buzzer and a PWM drive.

## What is real and what is simulated

Every page of the codelab marks it with a tag:

| Tag | Meaning |
|---|---|
| `REAL RECORDED DATA` | Measurements from a real machine: the NASA IMS bearing test, the SKAB water-pump rig |
| `RECORDED DATA REPLAY` | That data played back at its recorded rate, as a sensor would deliver it |
| `ACCELERATED REPLAY` | Played back faster than recorded (the pump: 10 times) |
| `VIRTUAL INDUSTRIAL I/O` | The LEDs, buzzer, drive and watchdog of the virtual I/O board on the QNX target |
| `LIVE QNX EXECUTION` | Running now, in real time, on QNX 8.0 |
| `INJECTED FAULT` | A fault you cause on purpose (a killed process, bad data, a silent sensor) |

## Before you start

- The screenshots show SignalLab Studio 2.0.0 in its dark theme. Your window may be larger or
  smaller; the controls are the same.
- QNX timing results are not part of this codelab: the QNX non-commercial licence does not allow
  publishing performance evaluations of QNX. Studio shows them on your own target; look at them
  there.
- The data sets: NASA IMS bearing data (a work of the U.S. Government) and SKAB (GPL-3.0); the
  installer brings the two excerpts the codelab uses, with their notices
  ([THIRD_PARTY_NOTICES.md](../../THIRD_PARTY_NOTICES.md)).

Start with [part 0](00-qnx-target.md).
