"""`signallab.model/1`: a trained model as a list of steps (docs/adr/003-model-format.md).

Model.predict() evaluates the steps with NumPy exactly as the C++ engine does
(src/ml/model.cpp), so a converted model can be checked against the library it came from.
"""

from __future__ import annotations

import math

import numpy as np

FORMAT = "signallab.model/1"


def average_path_length(n: float) -> float:
    """scikit-learn's c(n): average path length of an unsuccessful search in a BST of n points."""
    if n <= 1:
        return 0.0
    if n <= 2:
        return 1.0
    return 2.0 * (math.log(n - 1.0) + 0.5772156649015329) - 2.0 * (n - 1.0) / n


class Model:
    def __init__(self, task: str, features: list[str], outputs: list[str] | None = None, classes: list[str] | None = None):
        self.task = task
        self.features = list(features)
        self.outputs = list(outputs or [])
        self.classes = [str(c) for c in (classes or [])]
        self.steps: list[dict] = []
        self.producer: dict = {}
        self.trained: dict = {}
        self.threshold: float | None = None  # the library's own decision threshold for an anomaly score, if any

    # ---- building
    def scale(self, offset, scale):
        self.steps.append({"kind": "scale", "offset": _list(offset), "scale": _list(scale)})
        return self

    def affine(self, weights, bias):
        w = np.atleast_2d(np.asarray(weights, dtype=float))
        self.steps.append({"kind": "affine", "weights": w.tolist(), "bias": _list(bias)})
        return self

    def activation(self, function: str):
        self.steps.append({"kind": "activation", "function": function})
        return self

    def pca_residual(self, mean, components, variances, first: str = "t2"):
        self.steps.append({"kind": "pca_residual", "mean": _list(mean), "components": np.asarray(components, float).tolist(),
                           "variances": _list(variances), "first": first})
        return self

    def trees(self, trees: list[dict], outputs: int, combine: str = "mean", base=None):
        self.steps.append({"kind": "trees", "outputs": outputs, "combine": combine,
                           "base": _list(base if base is not None else np.zeros(outputs)), "trees": trees})
        return self

    def isolation_forest(self, trees: list[dict], norm: float):
        self.steps.append({"kind": "isolation_forest", "norm": float(norm), "trees": trees})
        return self

    def knn(self, points, k: int, mode: str = "distance", labels=None, classes: int = 0):
        s = {"kind": "knn", "points": np.asarray(points, float).tolist(), "k": int(k), "mode": mode}
        if mode == "vote":
            s["labels"] = [int(v) for v in labels]
            s["classes"] = int(classes)
        self.steps.append(s)
        return self

    def to_json(self) -> dict:
        n = self.output_size()
        outputs = self.outputs if len(self.outputs) == n else (["value"] if n == 1 else [f"y{i}" for i in range(n)])
        doc = {"format": FORMAT, "task": self.task, "features": self.features, "outputs": outputs,
               "classes": self.classes, "steps": self.steps, "producer": self.producer, "trained": self.trained}
        if self.threshold is not None:
            doc["threshold"] = float(self.threshold)
        return doc

    # ---- evaluation (mirror of src/ml/model.cpp)
    def output_size(self) -> int:
        n = len(self.features)
        for s in self.steps:
            n = _out_size(s, n)
        return n

    def predict(self, X) -> np.ndarray:
        X = np.atleast_2d(np.asarray(X, dtype=float))
        return np.array([self._one(x) for x in X])

    def _one(self, x):
        v = np.asarray(x, dtype=float)
        for s in self.steps:
            v = _run(s, v)
        return v


def _list(a):
    return [float(v) for v in np.ravel(np.asarray(a, dtype=float))]


def _out_size(s: dict, n: int) -> int:
    k = s["kind"]
    if k == "affine":
        return len(s["bias"])
    if k == "activation":
        return 2 if s["function"] == "logistic_pair" else n
    if k == "pca_residual":
        return 2
    if k == "trees":
        return int(s["outputs"])
    if k == "isolation_forest":
        return 1
    if k == "knn":
        return int(s["classes"]) if s.get("mode") == "vote" else 1
    return n


def _leaf(t: dict, x) -> int:
    node = 0
    left, right, feature, threshold = t["left"], t["right"], t["feature"], t["threshold"]
    while left[node] >= 0:
        v = float(np.float32(x[feature[node]]))  # as scikit-learn: float32 input, float64 thresholds
        node = left[node] if v <= threshold[node] else right[node]
    return node


def _run(s: dict, x):
    k = s["kind"]
    if k == "scale":
        return (x - np.asarray(s["offset"])) * np.asarray(s["scale"])
    if k == "affine":
        return np.asarray(s["weights"]) @ x + np.asarray(s["bias"])
    if k == "activation":
        f = s["function"]
        if f == "identity":
            return x.copy()
        if f == "relu":
            return np.maximum(x, 0.0)
        if f == "tanh":
            return np.tanh(x)
        if f == "logistic":
            return 1.0 / (1.0 + np.exp(-x))
        if f == "softmax":
            e = np.exp(x - np.max(x))
            return e / e.sum()
        if f == "logistic_pair":
            p = 1.0 / (1.0 + math.exp(-x[0]))
            return np.array([1.0 - p, p])
        raise ValueError(f"unknown activation {f}")
    if k == "pca_residual":
        d = x - np.asarray(s["mean"])
        c = np.asarray(s["components"])
        t = c @ d
        t2 = float(np.sum(t * t / np.asarray(s["variances"])))
        spe = float(np.sum((d - c.T @ t) ** 2))
        return np.array([spe, t2] if s.get("first") == "spe" else [t2, spe])
    if k == "trees":
        m = int(s["outputs"])
        acc = np.zeros(m)
        for t in s["trees"]:
            acc += np.asarray(t["value"][_leaf(t, x)])
        f = 1.0 / len(s["trees"]) if s.get("combine", "mean") == "mean" else 1.0
        return np.asarray(s["base"]) + acc * f
    if k == "isolation_forest":
        depth = np.mean([t["path"][_leaf(t, x)] for t in s["trees"]])
        return np.array([2.0 ** (-depth / s["norm"])])
    if k == "knn":
        p = np.asarray(s["points"])
        d2 = np.sum((p - x) ** 2, axis=1)
        order = np.lexsort((np.arange(len(d2)), d2))[: s["k"]]
        if s.get("mode") == "vote":
            out = np.zeros(int(s["classes"]))
            for i in order:
                out[s["labels"][i]] += 1.0 / s["k"]
            return out
        return np.array([np.mean(np.sqrt(d2[order]))])
    raise ValueError(f"unknown step kind {k}")
