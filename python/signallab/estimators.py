"""Small estimators for condition monitoring that scikit-learn does not have as such.
Each knows its signallab.model steps (signallab_steps) and its reference output."""

from __future__ import annotations

import numpy as np


class PcaMonitor:
    """PCA process monitoring: Hotelling's T² in the principal subspace and the squared
    prediction error (SPE, Q) of what the subspace does not explain. Fit on healthy data; the
    score (first output) rises when the machine leaves the healthy pattern."""

    def __init__(self, n_components: int | float = 0.95, score: str = "spe"):
        self.n_components = n_components
        self.score = score

    def fit(self, X, y=None):
        from sklearn.decomposition import PCA

        X = np.asarray(X, float)
        self.pca_ = PCA(n_components=self.n_components, svd_solver="full").fit(X)
        return self

    def signallab_steps(self, m):
        p = self.pca_
        m.pca_residual(p.mean_, p.components_, p.explained_variance_, first=self.score)
        return ["spe", "t2"] if self.score == "spe" else ["t2", "spe"]

    def signallab_reference(self, X):
        p = self.pca_
        d = np.asarray(X, float) - p.mean_
        t = d @ p.components_.T
        t2 = np.sum(t * t / p.explained_variance_, axis=1)
        spe = np.sum((d - t @ p.components_) ** 2, axis=1)
        return np.column_stack([spe, t2] if self.score == "spe" else [t2, spe])


class KnnDistance:
    """Anomaly score: mean distance to the k nearest healthy frames."""

    def __init__(self, k: int = 5, max_points: int = 500):
        self.k = k
        self.max_points = max_points

    def fit(self, X, y=None):
        X = np.asarray(X, float)
        if len(X) > self.max_points:  # keep the model small enough for the real-time loop
            X = X[np.linspace(0, len(X) - 1, self.max_points).astype(int)]
        self.points_ = X
        return self

    def signallab_steps(self, m):
        m.knn(self.points_, min(self.k, len(self.points_)), mode="distance")
        return ["distance"]

    def signallab_reference(self, X):
        from sklearn.neighbors import NearestNeighbors

        k = min(self.k, len(self.points_))
        d, _ = NearestNeighbors(n_neighbors=k).fit(self.points_).kneighbors(np.asarray(X, float))
        return d.mean(axis=1).reshape(-1, 1)
