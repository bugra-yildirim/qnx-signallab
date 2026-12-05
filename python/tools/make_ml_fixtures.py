"""Writes tests/fixtures/ml_cases.json: scikit-learn models converted to signallab.model/1,
test inputs and scikit-learn's own outputs. The C++ engine must reproduce them
(tests/unit/test_ml.cpp, on Windows and QNX).

    .venv\\Scripts\\python python\\tools\\make_ml_fixtures.py
"""

from __future__ import annotations

import json
import sys
from pathlib import Path

import warnings

import numpy as np

warnings.filterwarnings("ignore", category=UserWarning)
warnings.filterwarnings("ignore", message=".*converge.*")

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "python"))

from signallab import to_model  # noqa: E402
from signallab.estimators import KnnDistance, PcaMonitor  # noqa: E402


def data(seed: int, n: int = 200, d: int = 4, classes: int = 3):
    rng = np.random.default_rng(seed)
    y = rng.integers(0, classes, n)
    centers = rng.normal(0, 2.0, (classes, d))
    X = centers[y] + rng.normal(0, 1.0, (n, d))
    X[:, 1] *= 10  # different scales
    return X, y


def main() -> None:
    from sklearn.decomposition import PCA
    from sklearn.ensemble import GradientBoostingRegressor, IsolationForest, RandomForestClassifier, RandomForestRegressor
    from sklearn.linear_model import LinearRegression, LogisticRegression
    from sklearn.neighbors import KNeighborsClassifier
    from sklearn.neural_network import MLPClassifier, MLPRegressor
    from sklearn.pipeline import make_pipeline
    from sklearn.preprocessing import MinMaxScaler, StandardScaler
    from sklearn.tree import DecisionTreeClassifier

    X, y = data(1)
    Xt, _ = data(2, n=40)
    Xt = np.vstack([Xt, Xt[:5] * 4.0])  # a few outliers
    names = [f"f{i}" for i in range(X.shape[1])]
    labels = np.array(["healthy", "imbalance", "bearing"])[y]
    yr = X @ np.array([0.5, -0.02, 1.5, 0.0]) + 0.1 * np.sin(X[:, 0])

    cases = [
        ("isolation_forest", IsolationForest(n_estimators=20, max_samples=64, random_state=0).fit(X), "anomaly"),
        ("pca_monitor_spe", make_pipeline(StandardScaler(), PcaMonitor(2, "spe")).fit(X), "anomaly"),
        ("pca_monitor_t2", make_pipeline(StandardScaler(), PcaMonitor(0.9, "t2")).fit(X), "anomaly"),
        ("knn_distance", make_pipeline(StandardScaler(), KnnDistance(k=4, max_points=60)).fit(X), "anomaly"),
        ("random_forest_classifier", RandomForestClassifier(n_estimators=8, max_depth=6, random_state=0).fit(X, labels), "classify"),
        ("decision_tree_classifier", DecisionTreeClassifier(max_depth=5, random_state=0).fit(X, labels), "classify"),
        ("logistic_multiclass", make_pipeline(StandardScaler(), LogisticRegression(max_iter=500)).fit(X, labels), "classify"),
        ("logistic_binary", make_pipeline(MinMaxScaler(), LogisticRegression(max_iter=500)).fit(X, labels == "healthy"), "classify"),
        ("knn_classifier", make_pipeline(StandardScaler(), KNeighborsClassifier(n_neighbors=5)).fit(X, labels), "classify"),
        ("mlp_classifier", make_pipeline(StandardScaler(), MLPClassifier(hidden_layer_sizes=(8,), max_iter=400, random_state=0)).fit(X, labels), "classify"),
        ("linear_regression", LinearRegression().fit(X, yr), "regress"),
        ("random_forest_regressor", RandomForestRegressor(n_estimators=6, max_depth=5, random_state=0).fit(X, yr), "regress"),
        ("gradient_boosting", GradientBoostingRegressor(n_estimators=15, max_depth=3, random_state=0).fit(X, yr), "regress"),
        ("mlp_regressor", make_pipeline(StandardScaler(), MLPRegressor(hidden_layer_sizes=(6,), activation="tanh", max_iter=800, random_state=0)).fit(X, yr), "regress"),
        ("pca_transform", make_pipeline(StandardScaler(), PCA(n_components=2, whiten=True)).fit(X), "transform"),
    ]
    out = []
    for name, est, task in cases:
        model, reference = to_model(est, names, task)
        expected = reference(Xt)
        ours = model.predict(Xt)
        err = float(np.max(np.abs(expected - ours)))
        scale = float(np.max(np.abs(expected))) or 1.0
        if err > 1e-9 * max(1.0, scale):
            raise SystemExit(f"{name}: NumPy evaluation differs from scikit-learn by {err}")
        out.append({"name": name, "model": model.to_json(), "X": Xt.tolist(), "expected": expected.tolist()})
        print(f"{name:26s} outputs {expected.shape[1]}  max |numpy - sklearn| = {err:.2e}")
    path = ROOT / "tests" / "fixtures" / "ml_cases.json"
    path.write_text(json.dumps({"cases": out}), encoding="utf-8")
    print(f"{len(out)} cases written to {path} ({path.stat().st_size // 1024} kB)")


if __name__ == "__main__":
    main()
