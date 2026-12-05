"""SignalLab Python SDK: write blocks in Python, train them with any library, run them on QNX.

Python only runs at design time (in Studio on Windows). A block's fit() returns a trained
model; signallab.export turns it into a `signallab.model/1` document that the C++ engine
runs on Windows and QNX (docs/adr/003-model-format.md, docs/adr/005-python-blocks.md).

    from signallab import block, Param

    @block(id="user.iforest", title="Isolation Forest", task="anomaly")
    class IsolationForestBlock:
        trees = Param.integer(100, 10, 1000, label="Trees")

        def fit(self, X, names, y=None, classes=None):
            from sklearn.ensemble import IsolationForest
            return IsolationForest(n_estimators=self.trees, random_state=0).fit(X)
"""

from .blocks import Param, block, describe, instantiate, load_block
from .export import UnsupportedModel, to_model
from .model import Model

__all__ = ["Param", "block", "describe", "instantiate", "load_block", "Model", "to_model", "UnsupportedModel"]
__version__ = "1.3.0"
