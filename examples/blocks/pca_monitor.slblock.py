"""PCA monitor: squared prediction error (SPE) and Hotelling's T².

Classic multivariate process monitoring. Healthy frames span a few principal directions; a
fault that breaks the usual relations between the features shows up in the SPE (the part the
healthy subspace cannot explain), a larger excursion along the usual directions in T².
Features are standardised first, so features of different units weigh alike.
"""

from signallab import Param, block


@block(id="ai.pca_monitor", title="PCA monitor (SPE / T²)", task="anomaly",
       description="PCA of healthy, standardised features; score = SPE or T² (scikit-learn)")
class PcaMonitorBlock:
    variance = Param.number(0.95, 0.5, 0.999, label="Explained variance", help="share of the healthy variance the subspace keeps")
    score = Param.choice(["spe", "t2"], "spe", label="Score")
    features = Param.text("", label="Features", help="comma-separated feature names; empty = all")

    def fit(self, X, names, y=None):
        from sklearn.pipeline import make_pipeline
        from sklearn.preprocessing import StandardScaler

        from signallab.estimators import PcaMonitor

        return make_pipeline(StandardScaler(), PcaMonitor(n_components=self.variance, score=self.score)).fit(X)
