---
format: signallab.tutorial/1
id: conv-autoencoder
title: Anomalies in time with a Conv autoencoder
summary: Detect pump faults from 60-second windows with a 1-D convolutional autoencoder trained in PyTorch
minutes: 6
requires: python, data:skab/valve1/1.csv
---

A single reading can look normal while the way the readings change over time does not: a
valve that closes too slowly, or a pressure that oscillates. An autoencoder learns to
reconstruct short windows of healthy operation. When the machine behaves in a new way, the
reconstruction error rises.

The data is SKAB, a water-pump test rig with 8 sensors and labelled faults. The model is a 1-D
convolutional autoencoder trained in PyTorch on the first 400 seconds of the experiment and
exported to ONNX. SignalLab runs it in its C++ engine, on Windows and on QNX.

Prepare the data once: `.venv\Scripts\python python\tools\get_project_data.py skab`.

## Open the project
target: button:Pump anomalies in time · SKAB Conv-AE | nav:Start
when: example skab_convae
do: example skab_convae.slpipe.json

On the **Start** page, under *Projects on real data*, click **Pump anomalies in time**.

## One step, one second
target: object:blockList
when: selected pump
do: select pump

Click **pump**. It is a table source: each row of `valve1/1.csv` is one second of the rig's 8
sensors (vibration, current, pressure, temperatures, voltage, flow). `anomaly` and
`changepoint` are the labels, so they are excluded.

## The last 60 seconds
target: object:blockList
when: selected win
do: select win

**win** turns each second into the last 60 seconds, oldest first: 60 × 8 values. That window
is what the autoencoder reads.

## The autoencoder
target: object:blockList
when: selected ae
do: select ae

Click **ae**. The **ONNX model** panel shows the network. The scaling of the 8 sensors is
inside the model. Two strided `Conv` layers compress the window, three `ConvTranspose` layers
rebuild it, and the output is the mean squared error between the window and its
reconstruction: one score per second.

## Check it against ONNX Runtime
target: button:Check against ONNX Runtime
when: onnxchecked
do: select ae; onnxcheck

Click **Check against ONNX Runtime**. The model runs in SignalLab's interpreter and in ONNX
Runtime on the same windows, and Studio compares the results.

## Learn the alarm limit
target: button:Learn baseline
when: learned
do: learn 400

Set the frames next to **Learn baseline** to **400** and click it. **alarm** learns its limit
from the first 400 seconds, the healthy part SKAB's protocol trains on: 4/3 × the 99.9 %
quantile of the training scores. **alarm5s** uses the same limit with a 5-second delay.

## Run the experiment
target: button:Run on Windows
when: ran
do: run

Click **Run on Windows**. The table source plays the whole experiment, one row per second.

## Read the score
target: tab:Last run
when: manual
do: signal ae.value

In **Last run**, `ae.value` stays low in the healthy part and rises when the valve fault
starts. `alarm.alarm` raises within seconds.

Over the 34 SKAB experiments (one model per experiment, trained on its first 400 seconds),
the Conv-AE reaches F1 0.77 and finds 33 of 34 anomalies. It misses 6.9 % of the anomalous
seconds, against 33 % for the T-squared detector (F1 0.70). Its false alarm rate is higher, 55
% of the normal test seconds against 26 %. The 5-second delay keeps F1 and cuts the false-alarm
episodes from 158 to 25. `python/tools/project_skab_convae.py` reproduces the numbers and checks
that the C++ scores equal PyTorch's.
