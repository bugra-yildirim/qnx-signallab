# Your first pipeline

*Open an example, learn the healthy fan, catch an injected fault and run it live.* About 6 minutes.

> Generated from `examples/tutorials/01-first-pipeline.md`. In Studio the same tutorial runs step by step: Help → Tutorials, or the Learn section of the Start page. Each step highlights where to click, and **Do it for me** does the step.

You will run a complete condition-monitoring pipeline on the simulated fan: first offline on
Windows, then live as it would run on the device. No hardware and no QNX target are needed.

## 1. Open the fan_live example

On the **Start** page (Ctrl+1), click **fan_live** under *Start from an example*.

The example is a small live monitor for a cooling fan. It reads the accelerometer and the
tachometer of the simulated Raspberry Pi, computes features, and drives an alarm LED, a buzzer
and the fan's PWM.

## 2. The blocks, in run order

The **Pipeline** page lists the blocks in the order the engine runs them every frame:

- `accel`, `tach`: the sensors (512 samples per frame)
- `hp`: a 10 Hz high-pass filter removes the offset
- `spec`, `bands`, `stats`: spectrum, band energies and time-domain statistics
- `z`: a z-score detector, learned from healthy data
- `alarm`: a threshold with hysteresis that latches
- `led`, `buzzer`, `protect`: the outputs on the virtual board

Click a block to see its settings. The **Block catalogue** on the left adds new ones.

## 3. See the data flow

The **Data flow** tab draws the same pipeline as a diagram, from the sensors on the left to the
outputs on the right. Every wire is one input of a block. The diagram follows every change you
make to the blocks.

## 4. Learn the healthy baseline

Detectors such as the z-score block need to know what *healthy* looks like. Click **Learn
baseline**: Studio runs the pipeline on the simulated healthy fan and stores the mean and
spread of every feature in the project.

The learned values travel with the pipeline when you deploy it.

## 5. Run with an injected fault

Below the blocks, **Inject imbalance** is on: after 15 s the simulated rotor gets an
imbalance. Click **Run on Windows (simulated board)**.

The run uses the same C++ engine that runs on QNX, with the simulated board instead of the
real one. Wait until the run finishes; the step completes when the alarm went off.

## 6. Read the result

The **Last run** tab plots any signal of the run. The shaded region marks the alarm; it starts
shortly after the fault at 15 s. Pick `z.value` in the list to see the anomaly score cross the
threshold of the `alarm` block.

## 7. Run it live

Now run the pipeline in real time. **Simulate** (HOME tab of the toolstrip) starts the runtime
on Windows with the simulated board, just as **Deploy** starts it on the QNX 8.0 target.

The **Live** page shows the vibration, the spectrum, the KPI tiles and the pins of the virtual
Raspberry Pi as frames arrive.

## 8. Inject a fault while it runs

Under **Fault scenarios**, set **Imbalance** to 0.5 g and click **Apply**. Watch the score
rise, the alarm LED (pin 17) turn on and the fan slow down to its protective duty.

The event timeline records when the fault came and when the alarm reacted.

## 9. Stop the run

Click **Stop**. The alarm stays latched until it is acknowledged: a fault that disappears by
itself still needs a person to look at it.

You have designed, tested and run a monitoring pipeline. Next: *Design a filter*, or deploy the
same pipeline to QNX with **Deploy**.

