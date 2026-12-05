---
format: signallab.tutorial/1
id: qnx-realtime
title: Deploy to QNX and catch a fault
summary: Run the pipeline in real time on QNX 8.0, inject a fault and look inside the target
minutes: 5
requires: qnx
---

The same pipeline now runs on the QNX 8.0 target: a `SCHED_FIFO` loop in `signallab-runtime`,
and the simulated Raspberry Pi as a resource manager (`signallab-vboard`). You need the target
running (see the **Target** page).

## Open the fan_live example
target: button:fan_live | nav:Start
when: example fan_live
do: example fan_live.slpipe.json

On the **Start** page, click **fan_live**.

## Deploy to QNX 8.0
target: strip:Deploy | button:Deploy and run
when: live
do: deploy qnx

Click **Deploy**. Studio copies the pipeline and its learned values to the target, starts the
runtime there and connects to it. If the baseline was not learned yet, Studio learns it first.

## Inject an imbalance
target: box:Fault scenarios (simulated plant)
when: livealarm
do: fault imbalance 0.5

Set **Imbalance** to 0.5 g and click **Apply**. The **Alarm reaction** tile shows the time from
the fault to the alarm pin, measured on the board's clock; **Loop time** and **Jitter** show how
regularly the real-time loop ran.

## Look inside the target
target: nav:QNX
when: manual
do: qnx refresh

The **QNX** page lists the runtime's threads with their scheduling policy and priority, and
the system log. The priority experiment there loads the CPU with competing threads to show that
the monitoring loop keeps its deadline.

## Stop the run
target: button:Stop | strip:Stop
when: stopped
do: stop

Click **Stop** on the **Live** page (or in the toolstrip). The runtime on the target ends.
