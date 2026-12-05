"""Isolation Forest anomaly score.

Learns from healthy frames only. Unusual frames are isolated by few random splits, so their
score (about 0.5 or less when healthy, towards 1 when anomalous) rises. Good when faults are
rare and unknown in advance. Put a Threshold alarm on the score (e.g. 0.6) or use the
threshold suggestion of a local run.
"""

from signallab import Param, block


@block(id="ai.isolation_forest", title="Isolation Forest anomaly", task="anomaly",
       description="Anomaly score of an isolation forest trained on healthy frames (scikit-learn)")
class IsolationForestBlock:
    trees = Param.integer(50, 10, 400, label="Trees", help="more trees: steadier score, more time per frame")
    samples = Param.integer(128, 16, 4096, label="Samples per tree")
    features = Param.text("", label="Features", help="comma-separated feature names; empty = all")

    def fit(self, X, names, y=None):
        from sklearn.ensemble import IsolationForest

        return IsolationForest(n_estimators=self.trees, max_samples=min(self.samples, len(X)), random_state=0).fit(X)
