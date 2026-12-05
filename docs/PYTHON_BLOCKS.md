# Python blocks: design in Python, run in C++ on QNX

SignalLab blocks can be written in Python and use any Python library (scikit-learn, SciPy,
NumPy, …), but **Python never runs on the device**. Python trains the block in Studio on
Windows. The result is a model, as data, that a fixed C++ engine runs in the real-time loop
on Windows and on QNX 8.0.

```
 Studio (Windows)                                   QNX 8.0
 ┌──────────────────────────────────────────┐       ┌──────────────────────────────┐
 │ block.slblock.py ── fit() with any library│       │ signallab-runtime            │
 │        │                                  │       │   ml.model block (C++)       │
 │        ▼                                  │ deploy│   runs the model's steps     │
 │ signallab.model/1 (JSON) ── check: Python ├──────►│   every frame, no allocation │
 │        = C++ engine on the same frames    │       │   no Python, no interpreter  │
 └──────────────────────────────────────────┘       └──────────────────────────────┘
```

![Python blocks in Studio](images/studio_ai.png)

## Ready-made AI blocks

In the Pipeline catalogue (group **AI**) and in the Browser (BLOCKS → AI). Each ships with a
model trained on `fan_monitor`'s features, so it runs even without Python.

| Block | Task | What it does |
|---|---|---|
| Isolation Forest anomaly | anomaly | Score from an isolation forest trained on healthy frames (about 0.45 healthy, towards 1 for anomalies) |
| PCA monitor (SPE / T²) | anomaly | Classic multivariate monitoring: standardised features, PCA of healthy data, squared prediction error or Hotelling's T² |
| k-NN distance anomaly | anomaly | Mean distance to the k nearest healthy frames |
| Fault classifier | classify | Random forest: healthy / imbalance / bearing defect; `value` is the class index (0 = healthy) |

Add one after the block that produces the features (in `fan_monitor`: after `features`), then
put a **Threshold alarm** on its `value`. For a classifier, use an alarm with
`direction = above` and threshold 0.5 to alarm on any fault.

## Training

Select the block and press **Train** (also in the toolstrip: PIPELINE → AI). Studio then:

1. runs the pipeline on the simulated board and records the block's input features:
   - anomaly blocks: healthy frames,
   - classifiers: frames of every class, at full fan speed and at the protective speed;
2. starts Python in a separate process and calls the block's `fit()`;
3. converts the result to a `signallab.model/1` document;
4. runs the same frames through the C++ engine and compares the outputs with Python's. The
   block shows the result: `Python = C++ ✓ (max 1e-16)`.

The model is stored with the project as the block's learned value. **Deploy** takes it to QNX
inside the pipeline file. **Compare** runs the pipeline on Windows and QNX and checks the AI
outputs too.

## Writing your own

Select a block and press **Copy to my blocks**, or create `Documents\SignalLab\blocks\my.slblock.py`:

```python
from signallab import Param, block


@block(id="user.my_detector", title="My detector", task="anomaly",
       description="One line for the catalogue")
class MyDetector:
    trees = Param.integer(50, 10, 400, label="Trees")
    features = Param.text("", label="Features", help="comma-separated; empty = all")

    def fit(self, X, names, y=None, classes=None):
        # X: frames x features (NumPy), names: feature names, y: labels for classifiers
        from sklearn.ensemble import IsolationForest
        return IsolationForest(n_estimators=self.trees, random_state=0).fit(X)
```

- `task`: `anomaly`, `classify`, `regress` or `transform`.
- `Param.number / integer / boolean / choice / text`: settings. Studio shows them like the
  settings of any C++ block.
- A setting named `features` selects input features by name; the model remembers them, so its
  inputs are always taken in the trained order.
- **Edit code** opens the Python editor (`Ctrl+E`), with syntax colours. **Apply** reads the
  block through Python. **Open in external editor** edits the file in VS Code or any other
  editor, and saving there updates Studio.

### What `fit()` may return

| Returned object | Becomes |
|---|---|
| `StandardScaler`, `MinMaxScaler`, `PCA` (also as pipeline steps) | `scale`, `affine` |
| `LinearRegression`, `Ridge`, `Lasso`, `ElasticNet` | `affine` |
| `LogisticRegression` | `affine` + logistic / softmax |
| `DecisionTree*`, `RandomForest*`, `ExtraTrees*` | `trees` (mean) |
| `GradientBoostingRegressor` (squared error) | `trees` (sum, with base) |
| `IsolationForest` | `isolation_forest` |
| `KNeighborsClassifier` (uniform, Euclidean) | `knn` (vote) |
| `MLPClassifier`, `MLPRegressor` | `affine` + activations |
| `signallab.estimators.PcaMonitor`, `KnnDistance` | `pca_residual`, `knn` (distance) |
| `sklearn.pipeline.Pipeline` of the above | the steps in order |
| `signallab.Model` built by hand | as written |

Anything else (e.g. kernel SVMs) is refused with a clear message. Format:
[`docs/adr/003-model-format.md`](adr/003-model-format.md).

## Python environment

Studio finds Python in this order:

1. the interpreter you chose (PIPELINE → AI → Python → Choose interpreter),
2. `SIGNALLAB_PYTHON`,
3. `Documents\SignalLab\python`,
4. the repository's `.venv`,
5. `py -3`, then `python` on PATH.

**Set up Python** creates `Documents\SignalLab\python` and installs the locked packages
(NumPy, SciPy, scikit-learn; it downloads about 100 MB). **Check Python** shows what was
found.

Without Python, Studio and the shipped models work unchanged; only training and editing are
disabled.

## Tests

| Where | What |
|---|---|
| `python/tools/make_ml_fixtures.py` | 15 scikit-learn models → `tests/fixtures/ml_cases.json` |
| `tests/unit/test_ml.cpp` | the C++ engine reproduces scikit-learn's outputs for every case (Windows and QNX; worst error about 1e-15) |
| `python/tests/test_sdk.py` | block declaration, settings, worker, class order, refusals |
| `signallab-studio --selftest` | adds the shipped blocks, checks the run (Isolation Forest score rises with an imbalance; the classifier names it), retrains the classifier and checks Python = C++ |
| `signallab-studio --selftest --qnx` | additionally checks that QNX gives the same AI outputs as Windows |
| `signallab-studio --make-example-models` | retrains the shipped models |
