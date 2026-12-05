# ADR-003: Model format `signallab.model/1` and the `ml.model` block

**Status:** accepted (v1.3, 2026-11-21)

## Context

Models are designed and trained in Python (scikit-learn and others), but Python never runs
on the device. The device needs the trained model as **data** that a fixed C++ engine can
execute in real time, without allocating memory and without a compiler.

## Decision

- A model is JSON:

  ```json
  {"format": "signallab.model/1", "task": "anomaly|classify|regress|transform",
   "features": ["rms", "order_1"], "outputs": ["score"], "classes": [],
   "steps": [{"kind": "scale", ...}, {"kind": "trees", ...}],
   "producer": {"library": "scikit-learn", "version": "1.x", "estimator": "IsolationForest"},
   "trained": {"frames": 600, "source": "simulated board"}}
  ```

  `features` is the input signature: the block selects these features by name, in this order,
  from its input. `steps` run in order, each mapping a vector to a vector.
- Step kinds:
  - `scale`: (x − offset) · scale
  - `affine`: W·x + b
  - `activation`: relu, tanh, logistic, softmax, identity
  - `pca_residual`: T² and SPE of a PCA model
  - `trees`: decision-tree ensemble, mean or sum, with a base value
  - `isolation_forest`: anomaly score 2^(−E[h]/c(n))
  - `knn`: mean distance to the k nearest, or class vote
- **`ml.model`** (category AI) runs any such model. Outputs:
  - `out`: Features named by `outputs`
  - `value`: Scalar. For `anomaly` it is the score, for `classify` the class index, for
    `regress` the prediction, for `transform` the first output.

  The model is the block's learned value: it travels like the baseline of
  `detect.mahalanobis` (project `learned` → `params.learned` → QNX).
- All buffers are sized in `prepare()`; `process()` does not allocate.
- The reserved parameter `python` (design time only) holds the Python block that made the
  model. The engine passes it through and blocks ignore it.

## Consequences

New scikit-learn estimators are supported by adding a converter in Python as long as they map
onto these steps. Estimators that do not map (e.g. kernel SVMs) are refused with a clear
message. Each step kind is tested against scikit-learn's own predictions on Windows and QNX.
