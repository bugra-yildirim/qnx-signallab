# ADR-005: Python block API

**Status:** accepted (v1.3, 2026-11-21)

## Decision

A Python block is one file (`*.slblock.py`):

```python
from signallab import block, Param

@block(id="user.iforest", title="Isolation Forest", task="anomaly",
       description="Anomaly score from an isolation forest trained on healthy frames")
class IsolationForestBlock:
    trees = Param.integer(100, 10, 1000, label="Trees")
    features = Param.text("", label="Features", help="comma-separated; empty = all")

    def fit(self, X, names, y=None, classes=None):
        from sklearn.ensemble import IsolationForest
        return IsolationForest(n_estimators=self.trees, random_state=0).fit(X)
```

- `@block` declares the identity and the **task** (`anomaly`, `classify`, `regress`,
  `transform`). `Param` declares settings in the same form as C++ blocks (number, integer,
  boolean, choice, text), so Studio builds the same settings panel for them.
- `fit()` may use any Python library. It returns either a supported scikit-learn estimator or
  pipeline, which `signallab.export` converts, or a `signallab.Model` built by hand from
  the step kinds.
- Training data comes from Studio:
  - anomaly blocks get healthy frames from the simulated board,
  - classifiers get frames of several labelled fault scenarios,
  - both arrive as the block's input features.
- In a pipeline a Python block is an `ml.model` block. `params.python` holds
  `{name, code, params}`: the source code itself, so a project is self-contained. The model it
  trained is the block's learned value.
- Ready-made AI blocks ship as Python files in `examples/blocks/`, each with a pretrained
  model (`*.model.json`) so that it runs without Python. **Copy and edit** turns one into the
  user's own block (`Documents\SignalLab\blocks`).
- The C++ process that runs on QNX is the same for every Python block (`ml.model`). Custom
  per-frame Python code (`process()`) is the later Coder step (v1.7).
