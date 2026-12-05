---
format: signallab.tutorial/1
id: python-ai-block
title: An AI block written in Python
summary: Add an Isolation Forest block, read its Python code, retrain it and run it in C++
minutes: 7
requires: python
---

AI blocks are written in Python with scikit-learn, but Python never runs on the device. The
block's `fit` trains the model in Python on your computer; Studio exports it as a small JSON
model that the C++ engine evaluates, on Windows and on QNX alike.

## Open the fan_monitor example
target: button:fan_monitor | nav:Start
when: example fan_monitor
do: example fan_monitor.slpipe.json

On the **Start** page, click **fan_monitor**.

## Select the features block
target: object:blockList
when: selected features
do: select features

In the block list, click **features**. It merges order amplitudes and time statistics into one
feature vector per frame. A new block is added after the selected one and reads its output.

## Add the Isolation Forest block
target: object:blockCatalog
when: added ml.model
do: addpy isolation_forest.slblock.py

In the **Block catalogue**, open **AI** and double-click **Isolation Forest anomaly** (or
double-click it under **BLOCKS → AI** in the Browser).

The block arrives with the model trained when it was shipped. Its panel shows the check that
matters: **Python = C++**, the largest difference between scikit-learn's scores and the
engine's on the same frames.

## Read its code
target: button:Edit code | strip:Edit code
when: editor
do: select isolation_forest; editor

Click **Edit code**. A block is one small Python file:

- `@block(...)`: its id, title and task (here `anomaly`)
- `Param.integer(...)`, `Param.text(...)`: its settings, shown in Studio like those of any block
- `fit(self, X, names, y=None)`: trains and returns a scikit-learn model on the feature frames

You do not write any export code: the SDK turns the fitted model into `signallab.model/1`, the
format the C++ engine evaluates. Edit the code and click **Apply** to use your version.

## Train it on the simulated fan
target: button:Train | strip:Train
when: trained
do: select isolation_forest; train

Click **Train**. Studio collects healthy frames from the simulated board, runs `fit` in a
separate Python process, and checks the exported model in C++ against Python. Training takes
up to a minute.

## Run the pipeline
target: button:Run on Windows (simulated board)
when: ran
do: run

Click **Run on Windows (simulated board)**. The run injects an imbalance after 15 s.

## See the anomaly score
target: tab:Last run
when: manual
do: lastrun

In **Last run**, choose `isolation_forest.value`. The score rises when the imbalance starts.

The same JSON model goes to QNX with **Deploy**: no Python and no scikit-learn on the device,
and **Compare** shows that Windows and QNX compute the same values.
