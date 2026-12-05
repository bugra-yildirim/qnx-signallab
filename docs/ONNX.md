# ONNX models

Train a model wherever you like, export it as ONNX, and SignalLab runs it as a block, in the
real-time loop on QNX 8.0 as on Windows. SignalLab has its own ONNX interpreter in C++
([ADR-008](adr/008-onnx.md)): no ONNX Runtime and no Python on the target, every buffer allocated
when the model is loaded, the model inside the pipeline.

## Use a model

1. In **Pipeline**, select the block whose output the model reads: a filter (a raw frame), a
   spectrum, a feature vector, or a `features.window` (a sequence).
2. **PIPELINE → ONNX** and choose the `.onnx` file (or double-click a shipped model under
   **BLOCKS → AI** in the Browser). The model becomes an `ml.onnx` block reading that output.
3. The **ONNX model** panel shows the model: producer, input and outputs, operators,
   parameters. Studio has read every operator and shape; a model it cannot run is refused with
   the node and the reason.
4. **Check against ONNX Runtime**: Studio collects frames of the block's input on the simulated
   board (healthy and faulty), runs the model in its interpreter and in ONNX Runtime (Python,
   design time) and shows `ONNX Runtime = SignalLab C++` with the largest relative difference
   (criterion 1e-4) and the time per frame against the loop period.
5. Run, deploy, compare Windows and QNX like any other block.

The block's input values are copied, in order, into the model's single float input. Their
number must equal the input's size without the batch dimension. For features, **Features**
picks and orders them by name (empty: all, in the pipeline's order). Outputs: all model outputs
flattened into `out`; `value` is the first value of the first output (a score, a class index or
a prediction).

## Examples

`examples/models/`, trained in PyTorch on data from the simulated fan
(`signallab-studio --make-example-onnx`, `python/tools/make_onnx_examples.py`):

| Model | Input | Output | Result |
|---|---|---|---|
| `fan_fault_cnn.onnx` | after `hp`: one filtered vibration frame, 1 × 1 × 512 | `class` (0 healthy, 1 imbalance, 2 bearing), `probabilities` | 1-D CNN, 3 convolutions: 100 % on the held-out frames; in a run, 69/69 healthy before the fault and 75/75 imbalance after |
| `fan_autoencoder.onnx` | after `features`: the 8 features of `fan_monitor` | `score`: reconstruction error of the standardized features | healthy about 0.2, with the imbalance several thousand |

The tutorial *Bring your own ONNX model* (Help → Tutorials) walks through the CNN.

## Exporting

**PyTorch**

```python
model.eval()
torch.onnx.export(model, torch.randn(1, 1, 512), "model.onnx",
                  input_names=["x"], output_names=["y"], opset_version=17, dynamo=False)
```

Return the score you want in the graph (e.g. the reconstruction error of an autoencoder,
`torch.argmax` for a class) rather than computing it afterwards.

**Keras / TensorFlow**: `python -m tf2onnx.convert --saved-model model --output model.onnx --opset 17`.

**scikit-learn** (skl2onnx): no ZipMap for classifiers, and the older tree operators:

```python
from skl2onnx import to_onnx
onx = to_onnx(clf, X[:1].astype("float32"), options={id(clf): {"zipmap": False}},
              target_opset={"": 17, "ai.onnx.ml": 3})
open("model.onnx", "wb").write(onx.SerializeToString())
```

**MATLAB**: `exportONNXNetwork(net, "model.onnx")` (Deep Learning Toolbox).

## What runs

`ConvTranspose` (1-D and 2-D, groups, strides, dilations, pads, output padding) is supported,
so convolutional autoencoders export as PyTorch writes them. The recipe on SKAB
(`python/tools/project_skab_convae.py`, tutorial *Anomalies in time with a Conv autoencoder*)
trains one per experiment, checks that the C++ scores equal PyTorch's (largest relative
difference 4e-7) and scores it with SKAB's protocol: [PROJECTS.md](PROJECTS.md).


ONNX IR 3–12, opsets 7–23, `ai.onnx.ml` 1–5; float32 values, one input, fixed shapes (a symbolic
batch dimension is 1), one file up to 16 MB. Dense, convolutional (1-D and 2-D) and recurrent
(LSTM, GRU) networks, normalisation, pooling, reductions, shape operators, and classic ML (tree
ensembles, SVMs, linear models, scalers). The full list is in [ADR-008](adr/008-onnx.md).

Not supported: control flow (`If`, `Loop`, `Scan`), string tensors, quantized or float16 models,
external data files, more than one input.

## Proof

`tests/fixtures/onnx_cases.json` holds 25 models (PyTorch, scikit-learn, hand-built graphs) with
ONNX Runtime's outputs; the C++ tests reproduce all of them on Windows and on QNX 8.0
(`scripts\qnx-test.cmd`). Studio's selftest imports both examples, checks them against ONNX
Runtime, and with `--qnx` compares their outputs between Windows and QNX.
