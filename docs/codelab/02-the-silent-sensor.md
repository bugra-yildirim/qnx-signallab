# 2. The Silent Sensor

`REAL RECORDED DATA` `ACCELERATED REPLAY` `VIRTUAL INDUSTRIAL I/O` `LIVE QNX EXECUTION` · *about 25 minutes*

> Pump P-01 sends eight sensor values over the network from a field device. The maintenance team
> wants an AI model to notice anomalies early. You ask something else as well: *what happens when
> the sensor sends bad data, or nothing at all?*

**You will learn** how a real-time loop reads rows from the network with sequence numbers, how a
read that waits only for a bounded time turns a silent sensor into a safe state, and why the safe
state comes from rules, not from the model.

**The data.** The Skoltech Anomaly Benchmark (SKAB), experiment `valve1/1`: a water-circulation
rig with vibration, current, pressure, temperature, voltage and flow, one row per second, with a
labelled valve fault (rows 572–973). Studio's **Data feed** plays the field device: it sends each
row as a UDP datagram with a sequence number, 10 rows per second, **10 times faster than
recorded**.

**The model.** A 1-D convolutional autoencoder trained in PyTorch and exported to ONNX. It tries
to reproduce the last 60 rows; the worse it does, the higher its score. When the score stays over
a limit learned from the first 400 rows for 5 rows, it raises an **experimental maintenance
advisory**. It does not stop the pump.

| Over the 34 SKAB experiments | |
|---|---|
| F1 | 0.77 |
| Anomalies found | 33 of 34 |
| False alarm rate | high: the model calls anything it has not seen before anomalous, so it only advises |

## 2.1 Open the pump project

1. In the **Browser**, double-click **plant07_p01_pump**.
2. Select **pump**: a **UDP rows** source on port 5181 that expects eight named channels;
   **Timeout** 1 s (no new row for that long is a silent sensor), **Start-up wait** 120 s (the
   wait for the first row).

![pump: UDP rows](images/02_01_pump.png)

3. Select **ae**: the ONNX model is stored inside the project. SignalLab's own C++ interpreter
   runs it, the same on Windows and on QNX; no ONNX Runtime on the target.

![ae: the ONNX model](images/02_02_model.png)

4. Select **advisory**: a learned limit on the model's score, factor 4/3, 5 rows to confirm.

![advisory: the learned limit on the score](images/02_03_advisory.png)

The other blocks: `link` raises a latched fault when more than 50 rows are lost; `advisory_led`
is GPIO22 (yellow), `fault_led` GPIO17 (red); `drive` is the pump's PWM (unchanged by the
advisory, 40 % only in the safe state). The project's runtime settings make one bad row enough
for the safe state.

## 2.2 Run it on QNX and start the data feed

`ACCELERATED REPLAY` `LIVE QNX EXECUTION`

1. **Live**, **Run on** the QNX 8.0 target, **Deploy and run**. The runtime starts and waits for
   the first row; the **Data feed** panel tells you how long it will wait.

![The runtime waits; the data feed is ready](images/02_04_waiting.png)

2. Click **Start feed**: the rows of `skab\valve1\1.csv`, which the installer brought, go out one
   by one, always from the first row.

![A short false advisory first](images/02_05b_false.png)

![The valve fault: maintenance advisory, yellow LED](images/02_05_advisory.png)

**What you should see:** about 48 s in, a short advisory that goes out again: the model's false
alarm. The real one comes about 58 s in, half a second after the fault starts (5 rows to confirm).

> **Why:** the model calls anything it has not seen before anomalous, and its first warning comes
> before the fault. That is why it only advises and does not stop the machine. Stopping is for rules.

## 2.3 Bad data

`INJECTED FAULT`

1. While the advisory is on, click **Inject NaN**: the next row carries "not a number" in its
   first channel.

![One bad row: SAFE STATE · BAD DATA](images/02_06_baddata.png)

**What you should see:** *SAFE STATE · BAD DATA*; *INJECTED FAULT: NaN in Accelerometer1RMS*
and *SAFE STATE: bad data* in the events; the red LED on and the drive at 40 %.

2. Click **Acknowledge**: the safe state ends and the advisory comes back as the rows go on. On
   the target the same is `signallab-ctl ack`, a `devctl()` on `/dev/signallab/ctl`.

## 2.4 The silent sensor

`INJECTED FAULT`

1. Click **Stop sending**: the sender goes silent.

![The sensor stopped: SAFE STATE · SENSOR DATA STOPPED](images/02_07_timeout.png)

**What you should see:** after about a second *SAFE STATE · SENSOR DATA STOPPED*, and *sensor
data stopped* in the **Safety** tile. The board's watchdog does not trip: the loop goes on and
its own rule brings the safe state.

> **Why (QNX):** the dangerous failure of a monitoring system is data that stops quietly: the last
> value keeps looking normal. SignalLab's loop never waits forever. Here the **UDP rows** source
> waits for the next row only as long as its **Timeout** (1 s, a `select()` with a time limit):
> when nothing arrives, the read returns, the loop knows the sensor is silent and its rule brings
> the safe state, while the loop itself keeps running (so the board's watchdog stays quiet). The
> sequence numbers count lost, repeated and late rows as well. The virtual I/O board's own sensor
> (the fan pipelines' **Sensor stall** fault) gets the same guard from QNX itself: its blocking
> read, a message to the board's resource manager, carries a **kernel timeout** (`TimerTimeout()`
> on the send and reply states), and the board's `io_unblock` handler releases it.

2. **Export events…** saves the run's events as CSV; **Stop** ends the run.

![The run's events](images/02_08_ended.png)

## 2.5 The time budget

Each row has 100 ms (10 rows per second). While the run is live, the **Loop time** tile shows
how long one step takes, the model included, and the **Jitter** tile how regular the steps are.
Compare them with the 100 ms budget on your own target.

## 2.6 Do Windows and QNX decide the same?

1. **Run on**: **Windows simulator (no QNX)**, **Deploy and run**, **Start feed**.

![The same pipeline on the Windows simulator](images/02_09_windows.png)

**What you should see:** the false advisory, the advisory and the safe states at the same rows as
on QNX. Export the events and compare: the decisions are identical, row for row; the values agree
to floating-point rounding.

## What you learned

- Rows from the network, with sequence numbers, feed a real-time loop on QNX.
- A PyTorch model in ONNX runs on QNX in SignalLab's own interpreter, and its false alarms show
  why it only advises.
- Bad data and a silent sensor bring the safe state through the runtime's rules; a read that waits
  only for a bounded time makes the silent sensor detectable (on the board's sensor, a QNX kernel
  timeout).
- `signallab-ctl ack` acknowledges through `devctl()`; Windows and QNX make the same decisions.

Next: [3. Your own rule](03-your-own-rule.md)
