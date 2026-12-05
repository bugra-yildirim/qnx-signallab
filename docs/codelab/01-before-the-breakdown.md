# 1. Before the Breakdown

`REAL RECORDED DATA` `RECORDED DATA REPLAY` `VIRTUAL INDUSTRIAL I/O` `LIVE QNX EXECUTION` · *about 30 minutes*

> The bearing of motor M-01 sometimes stops the line without warning. The maintenance lead asks:
> *"Could we have seen it coming days before, and protect the machine in time when we do?"*
> You have vibration data of the same type of bearing, recorded until it failed.

**You will learn** how to build a monitoring pipeline from signal-processing blocks, learn its
limits from healthy data, run it in real time on QNX 8.0, and how a `SCHED_FIFO` priority and a
hardware-style watchdog keep the protection alive.

**The data.** NASA's IMS bearing data set, test 2, bearing 1: a real bearing run at 2000 rpm for
about 164 hours until its outer race failed, one second of vibration at 20 kHz every ten minutes.
The codelab replays three parts of it back to back (`ims_m01_scenario.csv`):

| Replay | Part | Hours of the test |
|---|---|---|
| 0 – 30.7 s | healthy start (30 snapshots) | 5 – 10 |
| 30.7 – 51.2 s | early damage (20 snapshots) | 96 – 99 |
| 51.2 – 71.7 s | advanced damage (20 snapshots) | 157 – 160 |

**The method** uses no machine learning: the envelope of the vibration (2–8 kHz band) and the
energy around the outer-race defect frequency BPFO (about 236 Hz). Twice a limit learned from the
healthy start is an early warning, six times is critical.

## 1.1 Open the starter project

1. In the **Browser**, double-click **plant07_m01_start**. The **Pipeline** page opens.

![The starter: recording, envelope spectrum, BPFO band energy](images/01_01_starter.png)

**What you should see:** three blocks under **Blocks (run order)**: `rec` reads the recording in
frames of 2048 samples (102.4 ms), `env` computes the envelope spectrum, `bpfo` the energy of the
225–245 Hz band.

## 1.2 Add the early warning

> Nobody at the plant knows what "normal" is. You will learn it from the healthy start.

1. Select **bpfo** in the block list. In the catalogue, double-click **Detect → Learned alarm
   limit**: a new block is added after the selected one, its input wired to `bpfo.out`.
2. In its settings: **Block id** `warning` (Enter), **Feature** `band_225_245`, **Factor** `2`,
   **Frames to raise** `3`, **Frames to clear** `6`. Click **Save**.

![warning: twice the learned limit, raised after 3 frames](images/01_02_warning.png)

> **Why:** a *Learned alarm limit* learns the 99.9 % quantile of the value on healthy data; the
> limit is the factor times that value. Three frames in a row keep a single spike from raising it.
> Settings are applied with **Save** (or when you select another block), so the pipeline is
> checked once, not at every keystroke.

## 1.3 Add the critical level

1. Select **warning** and double-click **Learned alarm limit** again.
2. **Block id** `critical`, input **in** = `bpfo.out`, **Feature** `band_225_245`, **Factor** `6`,
   **Frames to raise** `3`, **Frames to clear** `6`. **Save**.

![critical: the same energy, six times the limit](images/01_03_critical.png)

## 1.4 Connect the outputs

`VIRTUAL INDUSTRIAL I/O`

The outputs go to the virtual I/O board on the QNX target. In the catalogue, open **Output**.

1. **GPIO output** → `crit_led`, input `critical.alarm`, **GPIO** `17`, **Function**
   `critical LED (red)`, **On loss of control** `on`.
2. **GPIO output** → `buzzer`, input `critical.alarm`, GPIO `27`, Function `buzzer`, On loss of control `off`.
3. **GPIO output** → `warn_led`, input `warning.alarm`, GPIO `22`, Function
   `early warning LED (yellow)`, On loss of control `on`.
4. **Fan PWM** → `drive`, input `critical.alarm`; keep the defaults (83.3 % normal, 40 % when
   protecting and when control is lost).

> **Tip:** an input can take the output of any block, also of one further down the list: the
> block then moves below it by itself. On the **Data flow** tab you can drag from one block onto
> another to connect them.

![crit_led: red on the critical alarm, and on when control is lost](images/01_04_crit_led.png)

![The data flow of the finished pipeline](images/01_05_outputs.png)

> **Why:** *On loss of control* is the output's **safe state**: what the board writes when the
> loop can no longer run (the sensor stops, the data turns bad, deadlines are missed, the process
> dies). Here the LEDs light and the drive slows down to 40 %: the machine is protected, the
> operator is warned.

## 1.5 Learn the healthy baseline and replay the history on Windows

`REAL RECORDED DATA`

1. Next to **Learn baseline** at the bottom of the Pipeline page, set **290 frames** and click
   **Learn baseline**: the first 290 frames (29.7 s, the healthy part) are learned.
2. Click **Run on Windows**: the whole recording runs through the same C++ engine as on QNX, in
   about a second. The **Last run** tab plots the BPFO energy and shades the alarm intervals.

![History on Windows: the alarm intervals](images/01_06_run_windows.png)

The warning rises in the early damage (about 31 s into the replay), goes out for a moment and
comes back: the energy hovers just above the limit. A maintenance warning should not go away on
its own.

3. Select **warning**, tick **Latch**, **Save**; the same for **critical**. Run on Windows again.

![Latch: the alarm stays until acknowledged](images/01_07_latch.png)

![One alarm interval from the early damage on](images/01_08_run_latched.png)

Save the project with **File → Save** as `M01_bearing`.

## 1.6 Run it live on QNX

`RECORDED DATA REPLAY` `LIVE QNX EXECUTION` `VIRTUAL INDUSTRIAL I/O`

> Now the same pipeline runs on a real-time operating system while the recording streams in at
> its real rate.

1. Open **Live**. **Run on**: `QNX 8.0 target (VirtualBox)`. The project shown next to it is the
   one that will run.
2. Click **Deploy and run**. Studio copies the pipeline and the recording to the target and starts
   `signallab-runtime` at `SCHED_FIFO` priority 20; the virtual board starts with it.

![Live on QNX 8.0, the healthy part](images/01_09_live_healthy.png)

The middle plot shows the monitored value (the BPFO energy) with both limits; the **Health** tile
shows it as a multiple of the early-warning limit (1.00× = at the limit).

![Early damage: the early warning, yellow LED on](images/01_10_live_warning.png)

![Advanced damage: critical, red LED, buzzer, the drive slowed down](images/01_11_live_critical.png)

**What you should see:** in the event strip *Running on QNX*, *ALARM raised: warning* about 31 s
in and *ALARM raised: critical* about 51 s in; on the virtual board GPIO22, then GPIO17 and GPIO27
light up. When the recording ends, the run ends; **Export events…** saves every event as CSV.

![The run ends with the recording](images/01_12_live_ended.png)

> **Why:** between second 30 and 31 of the replay lie 89 hours of the real test. Run over the
> whole test with limits learned from its first 3 hours, the same pipeline warns 68 hours and
> goes critical 58 hours before the failure, with no false alarm before hour 85
> ([PROJECTS.md](../PROJECTS.md#plant-07-the-live-demos)).

## 1.7 The watchdog: what if the program itself dies?

`INJECTED FAULT` `VIRTUAL INDUSTRIAL I/O`

> The maintenance lead asks: *"And if the monitoring program crashes?"*

1. Click **Deploy and run** again; after a few seconds, click **Kill runtime (watchdog test)** in
   the **Safety test** box. Studio kills `signallab-runtime` on QNX with `SIGKILL`.

![Killed: the board's watchdog applies the safe outputs](images/01_13_kill.png)

**What you should see:** *RUNTIME KILLED · WATCHDOG → SAFE STATE* on top, *Board watchdog
tripped* in the events, the LEDs on and the drive at 40 %.

> **Why:** the loop *kicks* the board's watchdog at every step (default timeout: three frame
> periods plus 100 ms). When the kicks stop, the board, a separate QNX process, puts the outputs
> into their safe state on its own: the protection does not depend on the software being healthy.

## 1.8 Look inside the target, and why priority matters

`LIVE QNX EXECUTION` `INJECTED FAULT`

1. Deploy again and open the **QNX** page while the run is live. It shows the target's threads as
   `pidin` sees them, the runtime as a QNX service and the QNX system log.

![The loop thread at SCHED_FIFO 20, the system log, /dev/signallab](images/01_14_qnx_page.png)

The same from a terminal on the target:

```sh
pidin -p signallab-runtime              # rt-loop at priority 20, policy FIFO; telemetry and control lower
pidin -p signallab-vboard               # the virtual board's resource-manager threads
slog2info | grep signallab              # alarms and safe states in QNX's system log
cat /dev/signallab/health               # the running loop's one-line health
/data/signallab/bin/signallab-ctl status
```

2. Stop the run. Under **Priority under load** keep the values (4 busy threads at `SCHED_FIFO`
   15 for 9 s; the runtime at 20 and at 10) and click **Run experiment**. The pipeline runs twice
   on the target, above and below the load; it takes about a minute.

![Priority under load](images/01_15_priority.png)

**What you should see:** at priority 20 (above the load) the loop keeps every deadline and the
alarm comes as without load. At priority 10 (below the load) the loop gets no CPU while the load
runs, and the board's watchdog puts the outputs into their safe state.

> **Why:** with `SCHED_FIFO`, QNX always runs the ready thread of the highest priority. Above the
> load, the load cannot delay the loop at all; below it, the loop waits until the load is gone.
> The priority of a protection function matters as much as its algorithm. The numbers are on your
> screen; they are not printed here (QNX licence).

## What you learned

- You built a monitoring pipeline from signal-processing blocks, with no machine learning.
- You learned its limits from healthy data, made a warning and a critical level and latched them.
- The same pipeline ran on Windows on history and on QNX 8.0 in real time.
- `pidin`, `slog2info` and `/dev/signallab` show the loop on the target; a `SCHED_FIFO` priority
  and the board's watchdog keep the protection alive.

Next: [2. The Silent Sensor](02-the-silent-sensor.md)
