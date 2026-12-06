# Deploy to QNX and catch a fault

*Run the pipeline in real time on QNX 8.0, inject a fault and look inside the target.* About 5 minutes. Needs the QNX 8.0 target (docs/ENVIRONMENT.md).

> Generated from `examples/tutorials/05-qnx-realtime.md`. In Studio the same tutorial runs step by step: Help → Tutorials, or the Learn section of the Start page. Each step highlights where to click, and **Do it for me** does the step.

The same pipeline now runs on the QNX 8.0 target: a `SCHED_FIFO` loop in `signallab-runtime`,
and the simulated Raspberry Pi as a resource manager (`signallab-vboard`). You need the target
running (see the **Target** page).

## 1. Open the fan_live example

On the **Start** page, click **fan_live**.

## 2. Deploy to QNX 8.0

Click **Deploy**. Studio copies the pipeline and its learned values to the target, starts the
runtime there and connects to it. If the baseline was not learned yet, Studio learns it first.

## 3. Inject an imbalance

Set **Imbalance** to 0.5 g and click **Apply**. The **Alarm reaction** tile shows the time from
the fault to the alarm pin, measured on the board's clock; **Loop time** and **Jitter** show how
regularly the real-time loop ran.

## 4. Look inside the target

The **QNX** page lists the runtime's threads with their scheduling policy and priority, and
the system log. The priority experiment there loads the CPU with competing threads to show that
the monitoring loop keeps its deadline.

## 5. Stop the run

Click **Stop** on the **Live** page (or in the toolstrip). The runtime on the target ends.

