# ADR-009: /dev/signallab and a runtime with least privilege

**Status:** accepted (v1.8, 2026-11-22)

## Context

On QNX the live runtime talked only to Studio, over TCP. Other programs on the target (a shell
script, a supervisor, an HMI) had no way to read its state or to acknowledge an alarm. And it
ran as root, although after starting it needs very little.

## Decision

**A resource manager in the runtime.** During `signallab-runtime live` on QNX, a thread of the
runtime attaches:

| Path | Read | Write |
|---|---|---|
| `/dev/signallab/health` | one line: `state=normal\|alarm\|safe score=… rul_s=… steps=…` | |
| `/dev/signallab/status` | JSON: pipeline, steps, deadline misses, loop time, score, RUL, alarm, safe state, uid, abilities | |
| `/dev/signallab/ctl` | | `ack`, `stop` |

`devctl()` on any of them (`include/signallab/qnx_device.h`, plain C):
`DCMD_SIGNALLAB_STATUS` returns `struct signallab_status`; `DCMD_SIGNALLAB_ACK` and
`DCMD_SIGNALLAB_STOP` act like the Studio commands. `signallab-ctl status|health|ack|stop|watch`
is a small client on the target.

The real-time loop publishes its state through atomic variables after every step; the resource
manager reads them. The loop never blocks on, locks for or waits for the resource manager. The
resource manager thread runs at the telemetry priority (below the loop).

**Least privilege.** The runtime starts as root (to attach `/dev/signallab` and to take
`SCHED_FIFO` priorities), sets everything up (board, pipeline, threads, timer, resource manager),
then before the first step:

1. keeps for non-root only `PROCMGR_AID_PRIORITY` (`procmgr_ability()`),
2. becomes `qnxuser` (uid 1000; `--user NAME|UID`, `--user root` to keep root),
3. denies and locks every other ability, for root and non-root.

A fault in the pipeline code then runs as an ordinary user that cannot attach paths, change
other processes or regain root. `pidin -p signallab-runtime users` and `… abilities` show it;
`/dev/signallab/status` reports it.

## Consequences

- Shell tools and other processes on the target can use SignalLab without Studio and without
  a TCP connection: `cat /dev/signallab/health`, `echo ack > /dev/signallab/ctl`.
- Files the runtime writes (the run summary) must be writable for `qnxuser`; Studio creates the
  run folder accordingly.
- On Windows nothing changes.
