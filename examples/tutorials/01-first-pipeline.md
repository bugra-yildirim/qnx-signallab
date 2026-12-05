---
format: signallab.tutorial/1
id: first-pipeline
title: Your first pipeline
summary: Open an example, learn the healthy fan, catch an injected fault and run it live
minutes: 6
---

You will run a complete condition-monitoring pipeline on the simulated fan: first offline on
Windows, then live as it would run on the device. No hardware and no QNX target are needed.

## Open the fan_live example
target: button:fan_live | nav:Start
when: example fan_live
do: example fan_live.slpipe.json

On the **Start** page (Ctrl+1), click **fan_live** under *Start from an example*.

The example is a small live monitor for a cooling fan. It reads the accelerometer and the
tachometer of the simulated Raspberry Pi, computes features, and drives an alarm LED, a buzzer
and the fan's PWM.

## The blocks, in run order
target: object:blockList
when: manual
do: page Pipeline

The **Pipeline** page lists the blocks in the order the engine runs them every frame:

- `accel`, `tach`: the sensors (512 samples per frame)
- `hp`: a 10 Hz high-pass filter removes the offset
- `spec`, `bands`, `stats`: spectrum, band energies and time-domain statistics
- `z`: a z-score detector, learned from healthy data
- `alarm`: a threshold with hysteresis that latches
- `led`, `buzzer`, `protect`: the outputs on the virtual board

Click a block to see its settings. The **Block catalogue** on the left adds new ones.

## See the data flow
target: tab:Data flow
when: manual
do: flow

The **Data flow** tab draws the same pipeline as a diagram, from the sensors on the left to the
outputs on the right. Every wire is one input of a block. The diagram follows every change you
make to the blocks.

## Learn the healthy baseline
target: button:Learn baseline | strip:Learn
when: learned
do: learn

Detectors such as the z-score block need to know what *healthy* looks like. Click **Learn
baseline**: Studio runs the pipeline on the simulated healthy fan and stores the mean and
spread of every feature in the project.

The learned values travel with the pipeline when you deploy it.

## Run with an injected fault
target: button:Run on Windows (simulated board)
when: alarm
do: run

Below the blocks, **Inject imbalance** is on: after 15 s the simulated rotor gets an
imbalance. Click **Run on Windows (simulated board)**.

The run uses the same C++ engine that runs on QNX, with the simulated board instead of the
real one. Wait until the run finishes; the step completes when the alarm went off.

## Read the result
target: tab:Last run
when: manual
do: lastrun

The **Last run** tab plots any signal of the run. The shaded region marks the alarm; it starts
shortly after the fault at 15 s. Pick `z.value` in the list to see the anomaly score cross the
threshold of the `alarm` block.

## Run it live
target: strip:Simulate | nav:Live
when: live
do: deploy sim

Now run the pipeline in real time. **Simulate** (HOME tab of the toolstrip) starts the runtime
on Windows with the simulated board, just as **Deploy** starts it on the QNX 8.0 target.

The **Live** page shows the vibration, the spectrum, the KPI tiles and the pins of the virtual
Raspberry Pi as frames arrive.

## Inject a fault while it runs
target: box:Fault scenarios (simulated plant)
when: livealarm
do: fault imbalance 0.5

Under **Fault scenarios**, set **Imbalance** to 0.5 g and click **Apply**. Watch the score
rise, the alarm LED (pin 17) turn on and the fan slow down to its protective duty.

The event timeline records when the fault came and when the alarm reacted.

## Stop the run
target: button:Stop | strip:Stop
when: stopped
do: stop

Click **Stop**. The alarm stays latched until it is acknowledged: a fault that disappears by
itself still needs a person to look at it.

You have designed, tested and run a monitoring pipeline. Next: *Design a filter*, or deploy the
same pipeline to QNX with **Deploy**.
