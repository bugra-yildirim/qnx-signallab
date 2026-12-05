"""Converts trained models to `signallab.model/1` (docs/adr/003-model-format.md).

to_model(estimator, features, task, classes) returns (model, reference): the model to run in
C++ and a function giving the library's own outputs, so the two can be compared.

Supported (scikit-learn): Pipeline, StandardScaler, MinMaxScaler, PCA (transform),
LinearRegression / Ridge / Lasso / ElasticNet, LogisticRegression, DecisionTree* and
RandomForest* (classifier and regressor), GradientBoostingRegressor, IsolationForest,
KNeighborsClassifier, MLPClassifier / MLPRegressor; and signallab.estimators (PCA monitor,
k-nearest-neighbour distance). A signallab.Model built by hand is passed through.
"""

from __future__ import annotations

import numpy as np

from .model import Model, average_path_length


class UnsupportedModel(ValueError):
    pass


def _name(est) -> str:
    return type(est).__name__


def _producer(est) -> dict:
    lib = type(est).__module__.split(".")[0]
    version = ""
    try:
        version = __import__(lib).__version__
    except Exception:  # noqa: BLE001 - informational only
        pass
    return {"library": lib, "version": version, "estimator": _name(est)}


# ---- transformers: append steps, return the new feature count


def _add_transformer(m: Model, est, n: int) -> int:
    name = _name(est)
    if name == "StandardScaler":
        mean = est.mean_ if getattr(est, "mean_", None) is not None else np.zeros(n)
        scale = est.scale_ if getattr(est, "scale_", None) is not None else np.ones(n)
        m.scale(mean, 1.0 / np.asarray(scale))
        return n
    if name == "MinMaxScaler":
        m.scale(-est.min_ / est.scale_, est.scale_)
        return n
    if name == "PCA":
        w = est.components_
        if est.whiten:
            w = w / np.sqrt(est.explained_variance_)[:, None]
        m.affine(w, -w @ est.mean_)
        return w.shape[0]
    raise UnsupportedModel(f"{name} is not supported as a pipeline step")


# ---- tree helpers


def _tree_dict(tree, values) -> dict:
    t = tree.tree_
    return {"feature": [int(f) for f in t.feature], "threshold": [float(v) for v in t.threshold],
            "left": [int(v) for v in t.children_left], "right": [int(v) for v in t.children_right], "value": values}


def _classifier_tree(tree) -> dict:
    v = tree.tree_.value[:, 0, :].astype(float)
    sums = v.sum(axis=1, keepdims=True)
    sums[sums == 0] = 1.0
    return _tree_dict(tree, (v / sums).tolist())


def _regressor_tree(tree, scale: float = 1.0) -> dict:
    v = tree.tree_.value[:, :, 0].astype(float) * scale
    return _tree_dict(tree, v.tolist())


def _iforest_trees(est) -> list[dict]:
    out = []
    for tree, feats in zip(est.estimators_, est.estimators_features_):
        t = tree.tree_
        n = t.node_count
        depth = np.zeros(n)
        for i in range(n):  # children follow their parent in scikit-learn's node order
            for c in (t.children_left[i], t.children_right[i]):
                if c >= 0:
                    depth[c] = depth[i] + 1
        path = [float(depth[i] + average_path_length(t.n_node_samples[i])) if t.children_left[i] < 0 else 0.0 for i in range(n)]
        out.append({"feature": [int(feats[f]) if f >= 0 else -2 for f in t.feature], "threshold": [float(v) for v in t.threshold],
                    "left": [int(v) for v in t.children_left], "right": [int(v) for v in t.children_right], "path": path})
    return out


# ---- final estimators


def _add_final(m: Model, est, n: int, task: str):
    """Appends the steps of the final estimator; returns (output names, reference(Xt))."""
    name = _name(est)
    classes = [str(c) for c in getattr(est, "classes_", [])]

    if hasattr(est, "signallab_steps"):  # signallab.estimators
        outputs = est.signallab_steps(m)
        return outputs, est.signallab_reference

    if name in ("LinearRegression", "Ridge", "Lasso", "ElasticNet"):
        coef = np.atleast_2d(est.coef_)
        m.affine(coef, np.atleast_1d(est.intercept_))
        return ["value"] if coef.shape[0] == 1 else [f"y{i}" for i in range(coef.shape[0])], lambda X: np.atleast_2d(est.predict(X).T).T.reshape(len(X), -1)

    if name == "LogisticRegression":
        coef = np.atleast_2d(est.coef_)
        m.affine(coef, np.atleast_1d(est.intercept_))
        m.activation("logistic_pair" if coef.shape[0] == 1 else "softmax")
        m.classes = classes
        return classes, est.predict_proba

    if name in ("DecisionTreeClassifier", "RandomForestClassifier", "ExtraTreesClassifier"):
        trees = [est] if name == "DecisionTreeClassifier" else list(est.estimators_)
        m.trees([_classifier_tree(t) for t in trees], outputs=len(classes), combine="mean")
        m.classes = classes
        return classes, est.predict_proba

    if name in ("DecisionTreeRegressor", "RandomForestRegressor", "ExtraTreesRegressor"):
        trees = [est] if name == "DecisionTreeRegressor" else list(est.estimators_)
        outs = trees[0].tree_.value.shape[1]
        m.trees([_regressor_tree(t) for t in trees], outputs=outs, combine="mean")
        return ["value"] if outs == 1 else [f"y{i}" for i in range(outs)], lambda X: np.asarray(est.predict(X)).reshape(len(X), -1)

    if name == "GradientBoostingRegressor":
        if est.loss not in ("squared_error",):
            raise UnsupportedModel("GradientBoostingRegressor: only loss='squared_error' is supported")
        base = float(np.ravel(est._raw_predict_init(np.zeros((1, n))))[0])
        trees = [_regressor_tree(t, est.learning_rate) for t in est.estimators_[:, 0]]
        m.trees(trees, outputs=1, combine="sum", base=[base])
        return ["value"], lambda X: np.asarray(est.predict(X)).reshape(-1, 1)

    if name == "IsolationForest":
        m.isolation_forest(_iforest_trees(est), average_path_length(est.max_samples_))
        m.threshold = float(-est.offset_)  # scikit-learn's own decision threshold (0.5 for contamination="auto")
        return ["score"], lambda X: (-est.score_samples(X)).reshape(-1, 1)

    if name == "KNeighborsClassifier":
        if est.weights != "uniform" or est.effective_metric_ != "euclidean":
            raise UnsupportedModel("KNeighborsClassifier: only uniform weights and the Euclidean metric are supported")
        m.knn(est._fit_X, est.n_neighbors, mode="vote", labels=est._y, classes=len(classes))
        m.classes = classes
        return classes, est.predict_proba

    if name in ("MLPClassifier", "MLPRegressor"):
        act = {"relu": "relu", "tanh": "tanh", "logistic": "logistic", "identity": "identity"}.get(est.activation)
        if act is None:
            raise UnsupportedModel(f"MLP activation {est.activation} is not supported")
        for i, (w, b) in enumerate(zip(est.coefs_, est.intercepts_)):
            m.affine(w.T, b)
            if i < len(est.coefs_) - 1:
                m.activation(act)
        if name == "MLPClassifier":
            m.activation("logistic_pair" if est.coefs_[-1].shape[1] == 1 else "softmax")
            m.classes = classes
            return classes, est.predict_proba
        outs = est.coefs_[-1].shape[1]
        return ["value"] if outs == 1 else [f"y{i}" for i in range(outs)], lambda X: np.asarray(est.predict(X)).reshape(len(X), -1)

    if task == "transform":
        n2 = _add_transformer(m, est, n)
        return [f"pc{i + 1}" if name == "PCA" else f"y{i}" for i in range(n2)], est.transform

    raise UnsupportedModel(f"{name} is not supported; supported: scalers, PCA, linear and logistic models, trees, "
                           "random forests, gradient boosting (regression), isolation forest, k-NN, MLP")


def to_model(est, features: list[str], task: str, classes=None):
    """Converts `est` (fitted) to a Model; returns (model, reference) with reference(X) -> array."""
    if isinstance(est, Model):
        est.task = task
        est.features = list(features)
        return est, est.predict

    m = Model(task, features)
    m.producer = _producer(est)
    n = len(features)
    if _name(est) == "Pipeline":
        steps = [s for _, s in est.steps if s is not None and s != "passthrough"]
        m.producer["estimator"] = " → ".join(_name(s) for s in steps)
        for s in steps[:-1]:
            n = _add_transformer(m, s, n)
        final = steps[-1]
        if task == "transform" and not hasattr(final, "predict") and not hasattr(final, "signallab_steps"):
            n = _add_transformer(m, final, n)
            outputs, reference = [f"y{i}" for i in range(n)], est.transform
        else:
            outputs, _ = _add_final(m, final, n, task)
            reference = _pipeline_reference(est, final, task)
    else:
        outputs, reference = _add_final(m, est, n, task)
    m.outputs = outputs
    if task == "classify" and not m.classes:
        raise UnsupportedModel("a classify block must return a classifier (with predict_proba)")
    return m, lambda X: np.atleast_2d(np.asarray(reference(np.asarray(X, float)), float)).reshape(len(X), -1)


def _pipeline_reference(pipe, final, task):
    name = _name(final)
    if hasattr(final, "signallab_reference"):
        def ref(X):
            Xt = X
            for _, s in pipe.steps[:-1]:
                if s is not None and s != "passthrough":
                    Xt = s.transform(Xt)
            return final.signallab_reference(Xt)
        return ref
    if name == "IsolationForest":
        return lambda X: -pipe.score_samples(X)
    if task == "classify":
        return pipe.predict_proba
    return pipe.predict
