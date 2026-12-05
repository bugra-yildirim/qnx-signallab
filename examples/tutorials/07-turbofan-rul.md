---
format: signallab.tutorial/1
id: turbofan-rul
title: Turbofan remaining life with an LSTM
summary: Predict how many flights a jet engine has left, with a PyTorch LSTM on NASA's C-MAPSS data
minutes: 6
requires: python, data:cmapss/test_FD001.csv
---

NASA's C-MAPSS data simulates turbofan engines that wear until they fail. For each of the 100
test engines the record stops some time before the failure, and NASA gives the true remaining
useful life (RUL). This tutorial runs the shipped LSTM, trained in PyTorch, on these engines.
The model runs in SignalLab's C++ engine.

Prepare the data once: `.venv\Scripts\python python\tools\get_project_data.py cmapss`.

## Open the turbofan project
target: button:Turbofan remaining life · NASA C-MAPSS | nav:Start
when: example cmapss_rul
do: example cmapss_rul.slpipe.json

On the **Start** page, under *Projects on real data*, click **Turbofan remaining life**.

## One step, one flight
target: object:blockList
when: selected engine
do: select engine

Click **engine**. It is a table source: every row of `test_FD001.csv` is one flight cycle of
one engine, with 14 sensor values (temperatures, pressures, speeds). **Group** chooses the
engine, here number 31.

## The last 30 flights
target: object:blockList
when: selected window
do: select window

**window** turns each cycle into the last 30 cycles, oldest first: 30 × 14 values. That
sequence is what the LSTM reads.

## The LSTM
target: object:blockList
when: selected rul
do: select rul

Click **rul**. The **ONNX model** panel shows a PyTorch LSTM: the min-max scaling is inside
the model, then the LSTM, then a small dense head. It predicts the remaining cycles, capped at
125 as in the usual C-MAPSS protocol. **linear** is a baseline: a ridge regression on the same
window.

## Check it against ONNX Runtime
target: button:Check against ONNX Runtime
when: onnxchecked
do: select rul; onnxcheck

Click **Check against ONNX Runtime**. The LSTM runs in SignalLab's interpreter and in ONNX
Runtime on the same windows, and Studio compares the results.

## Run the engine's record
target: button:Run on Windows
when: ran
do: run

Click **Run on Windows**. A table source plays its whole record, one row per step.

## Read the remaining life
target: tab:Last run
when: manual
do: signal rul.value

In **Last run**, `rul.value` falls as the engine wears. Its last value is the prediction for
the engine's last recorded flight. `due` raises when fewer than 30 cycles are left.

Over all 100 test engines, the LSTM's RMSE is 14.7 cycles and the linear baseline's 17.2.
Published deep-learning results on this data are 13 to 19 (docs/PROJECTS.md). Studio's
selftest reproduces the number in C++, and **Compare** shows that QNX computes the same values.
