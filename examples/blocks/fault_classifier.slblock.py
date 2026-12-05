"""Fault diagnosis: which fault is it?

A random forest that tells healthy, imbalance and bearing defect apart. Studio trains it on
labelled frames of the simulated fan (one scenario per class); outputs are the class
probabilities and, on `value`, the index of the most likely class (0 = healthy).
"""

from signallab import Param, block


@block(id="ai.fault_classifier", title="Fault classifier (random forest)", task="classify",
       description="Healthy / imbalance / bearing defect from the features (scikit-learn random forest)")
class FaultClassifierBlock:
    trees = Param.integer(50, 5, 300, label="Trees")
    depth = Param.integer(8, 2, 30, label="Maximum depth")
    features = Param.text("", label="Features", help="comma-separated feature names; empty = all")

    def fit(self, X, names, y=None, classes=None):
        from sklearn.ensemble import RandomForestClassifier

        return RandomForestClassifier(n_estimators=self.trees, max_depth=self.depth, random_state=0).fit(X, y)
