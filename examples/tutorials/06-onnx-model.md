---
format: signallab.tutorial/1
id: onnx-model
title: Bring your own ONNX model
summary: Import a trained deep-learning model, check it against ONNX Runtime and run it in the loop
minutes: 6
requires: python
---

Models trained anywhere (PyTorch, TensorFlow/Keras, scikit-learn, MATLAB) can be exported as
ONNX. SignalLab runs them with its own C++ interpreter, on Windows and on QNX alike. There is
no ONNX Runtime on the device, and the model travels inside the pipeline.

The example is a small 1-D convolutional network trained in PyTorch. It reads one raw vibration
frame and tells healthy, imbalance and bearing defect apart.

## Open the fan_monitor example
target: button:fan_monitor | nav:Start
when: example fan_monitor
do: example fan_monitor.slpipe.json

On the **Start** page, click **fan_monitor**.

## Select the filtered vibration
target: object:blockList
when: selected hp
do: select hp

In the block list, click **hp**: the high-pass filtered accelerometer frame, 512 samples. The
network was trained on exactly this signal.

## Import the ONNX model
target: strip:ONNX | object:blockCatalog
when: added ml.onnx
do: onnx fan_fault_cnn.onnx

Click **ONNX** in the PIPELINE toolstrip and choose `examples/models/fan_fault_cnn.onnx`, or
double-click **fan_fault_cnn (ONNX)** under **BLOCKS → AI** in the Browser.

The model becomes an `ml.onnx` block after `hp`, reading its frame.

## What Studio checked
target: box:ONNX model
when: manual
do: select fan_fault_cnn

The **ONNX model** panel shows what the model is made of: convolutions, batch normalisation,
pooling, a dense layer and a softmax. Its input is 1 × 1 × 512, matching the 512-sample frame.

Studio read every operator and every shape when you imported it. A model with an operator
SignalLab does not support is refused with the node's name and the reason, never half-run.

## Check it against ONNX Runtime
target: button:Check against ONNX Runtime
when: onnxchecked
do: select fan_fault_cnn; onnxcheck

Click **Check against ONNX Runtime**. Studio collects frames of the block's input on the
simulated board (healthy and faulty), runs the model in SignalLab's C++ interpreter and in ONNX
Runtime, and compares the outputs.

The result appears as **ONNX Runtime = SignalLab C++**, with the largest difference and the time
per frame.

## Run the pipeline
target: button:Run on Windows (simulated board)
when: ran
do: run

Click **Run on Windows (simulated board)**. The run injects an imbalance after 15 s.

## Read the class
target: tab:Last run
when: manual
do: lastrun

In **Last run**, choose `fan_fault_cnn.value`: the class is 0 (healthy) before the fault and 1
(imbalance) after it. `fan_fault_cnn.out` also holds the three class probabilities.

**Deploy** sends the same pipeline, the model inside, to QNX 8.0. There it runs in the
`SCHED_FIFO` loop with no Python and no ONNX Runtime on the target.
