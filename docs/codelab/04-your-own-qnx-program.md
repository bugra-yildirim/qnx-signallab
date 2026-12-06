# 4. Your own QNX program

`LIVE QNX EXECUTION` · *about 25 minutes*

> The control room wants a second, independent watcher on the controller: a small program that
> reports every change of the bearing monitor's state. It must not be able to slow the monitor
> down, and it must not need the monitor's privileges.

**You will learn** how to build a program for QNX 8.0 on Windows with the SDP's `qcc`, copy it to
the target and run it, and how a QNX program talks to a running resource manager with `open()`
and `devctl()`: QNX message passing, with the kernel carrying the messages.

**What you need:** parts 0 and 1, and SignalLab's source: on the repository page, **Code →
Download ZIP** (unpack it, for example to `C:\src\qnx-signallab`) or
`git clone https://github.com/bugra-yildirim/qnx-signallab`.

## 4.1 The program

`examples/qnx/plant_watch.c` is about 60 lines of plain C. The heart of it:

```c
#include <devctl.h>
#include "signallab/qnx_device.h"   /* the runtime's devctl() interface, plain C */

const int fd = open(SIGNALLAB_DEVICE "/status", O_RDONLY);   /* /dev/signallab/status */
for (;;) {
    struct signallab_status s;
    const int rc = devctl(fd, DCMD_SIGNALLAB_STATUS, &s, sizeof s, NULL);
    if (rc != EOK) break;                       /* the run has ended */
    if (s.state != last) { /* print the time, the state and the pipeline */ }
    usleep(every_ms * 1000);
}
```

> **Why (QNX):** `/dev/signallab` is not a file. The running `signallab-runtime` registered that
> path with QNX's process manager as a *resource manager*. `open()` finds the server that owns
> the path and connects to it; `devctl()` is a message to that server (`MsgSend()` underneath),
> and the program is blocked until the reply fills `s`. The runtime's `dev-signallab` thread
> answers; the real-time loop (`rt-loop`) never waits for it.

## 4.2 Build it with qcc

1. Open **Command Prompt** (not PowerShell) and set up the SDP's environment:

   ```bat
   %USERPROFILE%\qnx800\qnxsdp-env.bat
   cd /d C:\src\qnx-signallab
   ```

2. Build for QNX 8.0 on x86_64:

   ```bat
   qcc -Vgcc_ntox86_64 -Wall -I include -o plant_watch examples\qnx\plant_watch.c
   ```

**What you should see:** no messages, and a new file `plant_watch` next to the `examples` folder:
a QNX 8.0 x86_64 program, built on Windows.

> **Why (QNX):** `qcc` is the SDP's compiler driver; `-Vgcc_ntox86_64` picks GCC for the
> `x86_64` QNX target ("nto" is QNX's Neutrino kernel). The same toolchain builds SignalLab's own
> QNX programs (`cmake/toolchains/qnx.cmake`).

## 4.3 Run it next to the monitor

`LIVE QNX EXECUTION` `RECORDED DATA REPLAY`

1. Copy the program to the target (the `signallab-qnx` name is the SSH entry of part 0.6) and
   make it executable there (`scp` copies a file from Windows without its execute permission):

   ```bat
   scp plant_watch signallab-qnx:/data/
   ssh signallab-qnx chmod +x /data/plant_watch
   ```

2. In Studio, open **plant07_m01_bearing** and **Deploy and run** it on the QNX target, as in
   part 1.
3. Start the watcher on the target:

   ```bat
   ssh signallab-qnx /data/plant_watch
   ```

**What you should see:** a line at the start and a line at each change of state, for example:

```
watching /dev/signallab every 500 ms
    1.5 s  normal      plant07_m01_bearing  value 1.91e-05
   32.2 s  ALARM       plant07_m01_bearing  value 0.000313
```

When you click **Acknowledge** in Studio, or **Stop**, it reports that too; when the run ends
it prints *the run has ended* and exits. `Ctrl+C` stops it at any time.

4. In a second terminal, look at the two programs side by side:

   ```bat
   ssh signallab-qnx "pidin -p plant_watch; pidin -p signallab-runtime"
   ```

**What you should see:** `plant_watch` at priority `10r` (round robin, the default for a program
you start), mostly in `NANOSLEEP`; the runtime's `rt-loop` at `20f` (`SCHED_FIFO` 20).

> **Why (QNX):** the watcher runs at a lower priority than the loop, so it can never take the CPU
> from it, and it reaches the loop only through messages that the loop's own lower-priority
> thread answers. A crash of the watcher cannot touch the monitor: it is another process, in its
> own address space. That is the microkernel's fault isolation, used on purpose.

## 4.4 See the connection and the channels

`LIVE QNX EXECUTION`

The messages of 4.1 leave traces that you can look at. While the watcher runs, open a shell on
the target (`ssh signallab-qnx`) and look at both ends:

```sh
pidin -p plant_watch fds                         # the watcher's files and connections
pidin -p signallab-runtime channels              # where the runtime's threads receive messages
pidin -p signallab-runtime -F "%b %h %p %J %B"   # its threads: id, name, priority, state, blocked on
```

**What you should see** (your process ids differ; shortened):

```
     pid name
  761878 data/plant_watch
           3  745490 r-        0 /dev/signallab/status

  745490   1 nallab/bin/signallab-runtime
                00000001: flags 00001000 PulseQ 0 SendQ 0 ReceiveQ 1 ReplyQ 0 Type -
                00000002: flags 0000004a PulseQ 0 SendQ 0 ReceiveQ 1 ReplyQ 0 Type -

tid thread name          prio STATE          Blocked
  1 rt-loop               20f RECEIVE        1
  2 control               18f SIGWAITINFO
  3 telemetry             18f NANOSLEEP
  4 dev-signallab         10f RECEIVE        2
```

> **Why (QNX):** the watcher's file descriptor 3 is a *connection* to another process: the
> second number is the process id of `signallab-runtime`, the server that `open()` found for
> `/dev/signallab/status`. On the other end, the runtime has two *channels*, the places where its
> threads wait for messages. On channel 1, `rt-loop` waits for the pulse of its timer, one per
> frame (a QNX timer that sends a pulse, received with `MsgReceivePulse()`). On channel 2,
> `dev-signallab` waits for the messages to `/dev/signallab`, your `devctl()` among them. Both
> threads are `RECEIVE` blocked: they use no CPU until a pulse or a message arrives, and each
> arrival makes exactly the thread that waits for it ready to run.

## 4.5 Your turn

- Watch faster: `ssh signallab-qnx "/data/plant_watch 100"`.
- Run the pump of part 2 and inject bad data: the watcher prints *SAFE STATE* with its cause.
- Extend the program: print `s.deadline_misses`, or acknowledge an alarm yourself with
  `devctl(fd, DCMD_SIGNALLAB_ACK, NULL, 0, NULL)` on `/dev/signallab/ctl`.
  `apps/ctl/main.cpp` (`signallab-ctl`) shows every command.

## What you learned

- `qcc -Vgcc_ntox86_64` builds a QNX 8.0 program on Windows; `scp` and `ssh` put it on the target
  and run it.
- A path under `/dev` can be a running program: a resource manager. `open()` and `devctl()` on it
  are QNX messages, answered by that program.
- `pidin` shows both ends: the client's connection (`fds`) and the server's channels
  (`channels`), with the threads that are `RECEIVE` blocked on them.
- Priorities and separate processes let a helper program share the controller with a real-time
  loop without endangering it.

**Congratulations:** you designed two monitors on Windows, ran them in real time on QNX 8.0,
showed that they fail safe, and wrote a QNX program of your own next to them. To stop and remove
everything, see [When you are done](index.md#when-you-are-done); to go further, the
[QNX documentation](index.md#learn-more-in-the-qnx-documentation). Back to the
[overview](index.md).
