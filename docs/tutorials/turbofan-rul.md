# Turbofan remaining life with an LSTM

*Predict how many flights a jet engine has left, with a PyTorch LSTM on NASA's C-MAPSS data.* About 6 minutes. Needs Python with the SignalLab SDK (Python → Set up in Studio).

> Generated from `examples/tutorials/07-turbofan-rul.md`. In Studio the same tutorial runs step by step: Help → Tutorials, or the Learn section of the Start page. Each step highlights where to click, and **Do it for me** does the step.

NASA's C-MAPSS data simulates turbofan engines that wear until they fail. For each of the 100
test engines the record stops some time before the failure, and NASA gives the true remaining
useful life (RUL). This tutorial runs the shipped LSTM, trained in PyTorch, on these engines.
The model runs in SignalLab's C++ engine.

Prepare the data once: `.venv\Scripts\python python\tools\get_project_data.py cmapss`.

## 1. Open the turbofan project

On the **Start** page, under *Projects on real data*, click **Turbofan remaining life**.

## 2. One step, one flight

Click **engine**. It is a table source: every row of `test_FD001.csv` is one flight cycle of
one engine, with 14 sensor values (temperatures, pressures, speeds). **Group** chooses the
engine, here number 31.

## 3. The last 30 flights

**window** turns each cycle into the last 30 cycles, oldest first: 30 × 14 values. That
sequence is what the LSTM reads.

## 4. The LSTM

Click **rul**. The **ONNX model** panel shows a PyTorch LSTM: the min-max scaling is inside
the model, then the LSTM, then a small dense head. It predicts the remaining cycles, capped at
125 as in the usual C-MAPSS protocol. **linear** is a baseline: a ridge regression on the same
window.

## 5. Check it against ONNX Runtime

Click **Check against ONNX Runtime**. The LSTM runs in SignalLab's interpreter and in ONNX
Runtime on the same windows, and Studio compares the results.

## 6. Run the engine's record

Click **Run on Windows**. A table source plays its whole record, one row per step.

## 7. Read the remaining life

In **Last run**, `rul.value` falls as the engine wears. Its last value is the prediction for
the engine's last recorded flight. `due` raises when fewer than 30 cycles are left.

Over all 100 test engines, the LSTM's RMSE is 14.7 cycles and the linear baseline's 17.2.
Published deep-learning results on this data are 13 to 19 (docs/PROJECTS.md). Studio's
selftest reproduces the number in C++, and **Compare** shows that QNX computes the same values.

