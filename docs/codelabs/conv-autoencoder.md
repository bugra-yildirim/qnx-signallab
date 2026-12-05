# Anomalies in time with a Conv autoencoder

*Detect pump faults from 60-second windows with a 1-D convolutional autoencoder trained in PyTorch.* About 6 minutes. Needs Python with the SignalLab SDK (Python → Set up in Studio).

> Generated from `examples/tutorials/08-conv-autoencoder.md`. In Studio the same tutorial runs step by step: Help → Tutorials, or the Learn section of the Start page. Each step highlights where to click, and **Do it for me** does the step.

A single reading can look normal while the way the readings change over time does not: a
valve that closes too slowly, or a pressure that oscillates. An autoencoder learns to
reconstruct short windows of healthy operation. When the machine behaves in a new way, the
reconstruction error rises.

The data is SKAB, a water-pump test rig with 8 sensors and labelled faults. The model is a 1-D
convolutional autoencoder trained in PyTorch on the first 400 seconds of the experiment and
exported to ONNX. SignalLab runs it in its C++ engine, on Windows and on QNX.

Prepare the data once: `.venv\Scripts\python python\tools\get_project_data.py skab`.

## 1. Open the project

On the **Start** page, under *Projects on real data*, click **Pump anomalies in time**.

## 2. One step, one second

Click **pump**. It is a table source: each row of `valve1/1.csv` is one second of the rig's 8
sensors (vibration, current, pressure, temperatures, voltage, flow). `anomaly` and
`changepoint` are the labels, so they are excluded.

## 3. The last 60 seconds

**win** turns each second into the last 60 seconds, oldest first: 60 × 8 values. That window
is what the autoencoder reads.

## 4. The autoencoder

Click **ae**. The **ONNX model** panel shows the network. The scaling of the 8 sensors is
inside the model. Two strided `Conv` layers compress the window, three `ConvTranspose` layers
rebuild it, and the output is the mean squared error between the window and its
reconstruction: one score per second.

## 5. Check it against ONNX Runtime

Click **Check against ONNX Runtime**. The model runs in SignalLab's interpreter and in ONNX
Runtime on the same windows, and Studio compares the results.

## 6. Learn the alarm limit

Set the frames next to **Learn baseline** to **400** and click it. **alarm** learns its limit
from the first 400 seconds, the healthy part SKAB's protocol trains on: 4/3 × the 99.9 %
quantile of the training scores. **alarm5s** uses the same limit with a 5-second delay.

## 7. Run the experiment

Click **Run on Windows**. The table source plays the whole experiment, one row per second.

## 8. Read the score

In **Last run**, `ae.value` stays low in the healthy part and rises when the valve fault
starts. `alarm.alarm` raises within seconds.

Over the 34 SKAB experiments (one model per experiment, trained on its first 400 seconds),
the Conv-AE reaches F1 0.77 and finds 33 of 34 anomalies. It misses 6.9 % of the anomalous
seconds, against 33 % for the T-squared detector (F1 0.70). Its false alarm rate is higher, 55
% of the normal test seconds against 26 %. The 5-second delay keeps F1 and cuts the false-alarm
episodes from 158 to 25. `python/tools/project_skab_convae.py` reproduces the numbers and checks
that the C++ scores equal PyTorch's.

