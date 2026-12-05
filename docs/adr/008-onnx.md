# ADR-008: ONNX models run by SignalLab's own interpreter

**Status:** accepted (v1.6, 2026-11-21)

## Context

Users train models wherever they like (PyTorch, TensorFlow/Keras, scikit-learn, MATLAB) and
export them as ONNX. These models have to run in the real-time loop on QNX 8.0. ONNX Runtime
has no QNX port; building it and its dependencies (protobuf, abseil, Eigen) with qcc is a
project of its own, and its thread pools and allocations would run inside our `SCHED_FIFO`
loop.

## Decision

- SignalLab runs ONNX models with **its own C++ interpreter** (`signallab::ml::OnnxModel`), the
  same code on Windows and QNX. ONNX Runtime is used only at design time, in the Python worker,
  as the reference that the interpreter is checked against.
- The block **`ml.onnx`** carries the model in its reserved parameter `onnx`
  (`{name, data: base64, sha256, ...}`), so the model travels with the pipeline like a learned
  baseline. Models up to 16 MB.
- Its input can be features (all or a chosen list, in order), a frame, a spectrum or a scalar.
  The values are copied, in order, into the model's single float input; its size without the
  batch dimension must match. `features.window` provides sequences (the last N feature
  vectors) for recurrent and convolutional models.
- Outputs: every model output is flattened into the block's `out` features; `value` is the
  first value of the first output.
- **Supported:** ONNX IR 3–12, default domain opsets 7–23, `ai.onnx.ml` opsets 1–5 (not the
  opset-5 `TreeEnsemble`; skl2onnx writes the older tree operators with `ai.onnx.ml` 3); tensors
  float32 (int64 for shapes and labels), fixed shapes (a symbolic batch dimension is set to
  1), one file (no external data).

  | Group | Operators |
  |---|---|
  | Dense | Gemm, MatMul, Add, Sub, Mul, Div, Pow, Mod, Sum, Mean, Min, Max, Neg, Abs, Sign, Sqrt, Reciprocal, Exp, Log, Erf, Sin, Cos, Floor, Ceil, Round, Clip |
  | Activations | Relu, LeakyRelu, Elu, Selu, Sigmoid, HardSigmoid, HardSwish, Tanh, Gelu, Softplus, Softsign, Softmax, LogSoftmax |
  | Logic | Equal, Greater, Less, GreaterOrEqual, LessOrEqual, And, Or, Xor, Not, Where |
  | Normalisation | BatchNormalization (inference), LayerNormalization |
  | Shape | Reshape, Flatten, Squeeze, Unsqueeze, Transpose, Concat, Split, Slice, Gather, Expand, Shape, Size, Range, Constant, ConstantOfShape, Identity, Dropout, Cast |
  | Reductions | ReduceMean, ReduceSum, ReduceMax, ReduceMin, ReduceL2, ReduceSumSquare, ArgMax, ArgMin |
  | Convolution | Conv (1-D, 2-D, groups, dilations, padding), MaxPool, AveragePool, GlobalAveragePool, GlobalMaxPool |
  | Recurrent | LSTM (peepholes), GRU (both reset variants); forward, reverse, bidirectional; default activations |
  | `ai.onnx.ml` | TreeEnsembleClassifier, TreeEnsembleRegressor, SVMClassifier (probabilities too), SVMRegressor (also one-class), LinearClassifier, LinearRegressor, Scaler, Normalizer, LabelEncoder (numbers), ArrayFeatureExtractor |

- Loading checks every operator, attribute and shape. Anything else is refused with the node
  and the reason ("node 'zipmap': ZipMap is not supported; export with zipmap=False"). Nodes
  whose inputs are all constant (shape arithmetic in PyTorch exports) are evaluated once at
  load time.
- All buffers are allocated at load; evaluating a frame does not allocate. Values are stored
  as float32 like in ONNX; dot products and sums accumulate in double.
- **Proof.** Studio evaluates the model with ONNX Runtime and with the interpreter on the same
  frames and shows the result (*ONNX Runtime = SignalLab C++*). The criterion is
  `max |c++ − ort| ≤ 1e-4 · max(1, max |ort|)`: float32 results depend on the order of
  summation, which differs between ONNX Runtime's kernels and ours. Studio also measures the
  time per frame and compares it with the loop period before deploying.

## Consequences

- No new dependency on the target; the model is data, as with `signallab.model/1`.
- Operators outside the list need code in SignalLab. The list covers dense, convolutional and
  recurrent networks as exported by PyTorch and Keras (tf2onnx), and scikit-learn models as
  exported by skl2onnx.
- Interpreting is slower than an optimised runtime. For the models SignalLab targets (a few
  thousand to a few hundred thousand parameters per frame) this is microseconds to a few
  milliseconds, measured and shown before deployment.

## Results (v1.6)

25 models in `tests/fixtures/onnx_cases.json` (`python/tools/make_onnx_fixtures.py`): PyTorch
(MLP with batch norm, 1-D CNN, LSTM, bidirectional GRU, autoencoder with the reconstruction
error in the graph, Conv2d + LayerNorm + GELU), scikit-learn through skl2onnx (logistic
regression, random forest, gradient boosting, SVC with RBF and polynomial kernels and with
probabilities, SVR, one-class SVM, Isolation Forest, MLP, ridge) and hand-built graphs (shape
operators, pooling corner cases, reverse GRU, LSTM with peepholes). All reproduce ONNX Runtime
1.32 within the criterion on Windows and on QNX 8.0. The shipped 1-D CNN agrees with ONNX
Runtime to 1.2e-7 (relative) on frames from the simulated board and takes about 0.4 ms per
frame on the development PC.
