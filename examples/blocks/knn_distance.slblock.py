"""k-nearest-neighbour distance to healthy frames.

The score is the mean distance from the current frame to its k closest healthy frames
(features standardised first). Simple, assumption-free, and easy to explain: "how far is
the machine from anything it did while healthy?"
"""

from signallab import Param, block


@block(id="ai.knn_distance", title="k-NN distance anomaly", task="anomaly",
       description="Mean distance to the k nearest healthy frames, standardised features")
class KnnDistanceBlock:
    k = Param.integer(5, 1, 50, label="Neighbours (k)")
    points = Param.integer(300, 20, 2000, label="Healthy frames kept", help="limits the work per frame on the target")
    features = Param.text("", label="Features", help="comma-separated feature names; empty = all")

    def fit(self, X, names, y=None):
        from sklearn.pipeline import make_pipeline
        from sklearn.preprocessing import StandardScaler

        from signallab.estimators import KnnDistance

        return make_pipeline(StandardScaler(), KnnDistance(k=self.k, max_points=self.points)).fit(X)
