# An AI block written in Python

*Add an Isolation Forest block, read its Python code, retrain it and run it in C++.* About 7 minutes. Needs Python with the SignalLab SDK (Python → Set up in Studio).

> Generated from `examples/tutorials/03-python-ai-block.md`. In Studio the same tutorial runs step by step: Help → Tutorials, or the Learn section of the Start page. Each step highlights where to click, and **Do it for me** does the step.

AI blocks are written in Python with scikit-learn, but Python never runs on the device. The
block's `fit` trains the model in Python on your computer; Studio exports it as a small JSON
model that the C++ engine evaluates, on Windows and on QNX alike.

## 1. Open the fan_monitor example

On the **Start** page, click **fan_monitor**.

## 2. Select the features block

In the block list, click **features**. It merges order amplitudes and time statistics into one
feature vector per frame. A new block is added after the selected one and reads its output.

## 3. Add the Isolation Forest block

In the **Block catalogue**, open **AI** and double-click **Isolation Forest anomaly** (or
double-click it under **BLOCKS → AI** in the Browser).

The block arrives with the model trained when it was shipped. Its panel shows the check that
matters: **Python = C++**, the largest difference between scikit-learn's scores and the
engine's on the same frames.

## 4. Read its code

Click **Edit code**. A block is one small Python file:

- `@block(...)`: its id, title and task (here `anomaly`)
- `Param.integer(...)`, `Param.text(...)`: its settings, shown in Studio like those of any block
- `fit(self, X, names, y=None)`: trains and returns a scikit-learn model on the feature frames

You do not write any export code: the SDK turns the fitted model into `signallab.model/1`, the
format the C++ engine evaluates. Edit the code and click **Apply** to use your version.

## 5. Train it on the simulated fan

Click **Train**. Studio collects healthy frames from the simulated board, runs `fit` in a
separate Python process, and checks the exported model in C++ against Python. Training takes
up to a minute.

## 6. Run the pipeline

Click **Run on Windows (simulated board)**. The run injects an imbalance after 15 s.

## 7. See the anomaly score

In **Last run**, choose `isolation_forest.value`. The score rises when the imbalance starts.

The same JSON model goes to QNX with **Deploy**: no Python and no scikit-learn on the device,
and **Compare** shows that Windows and QNX compute the same values.

