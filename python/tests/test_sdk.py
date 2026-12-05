"""SignalLab Python SDK: block declaration, settings, the worker, and model conversion."""

from __future__ import annotations

import json
import sys
from pathlib import Path

import numpy as np
import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "python"))

from signallab import Model, Param, UnsupportedModel, block, describe, instantiate, load_block, to_model  # noqa: E402
from signallab import worker  # noqa: E402

EXAMPLES = sorted((ROOT / "examples" / "blocks").glob("*.slblock.py"))


def test_examples_load_and_describe():
    assert len(EXAMPLES) >= 4
    for path in EXAMPLES:
        cls = load_block(path.read_text(encoding="utf-8"), path.name)
        meta = describe(cls)
        assert meta["id"].startswith("ai.")
        assert meta["task"] in ("anomaly", "classify")
        assert all({"key", "label", "type", "default"} <= set(p) for p in meta["params"])
        shipped = json.loads(path.with_name(path.name.replace(".slblock.py", ".block.json")).read_text(encoding="utf-8"))
        assert shipped["id"] == meta["id"] and shipped["params"] == meta["params"]


def test_settings_are_checked():
    @block(id="t.x", title="X", task="anomaly")
    class X:
        n = Param.integer(5, 1, 10)
        mode = Param.choice(["a", "b"], "a")

        def fit(self, X, names):
            return None

    assert instantiate(X).n == 5
    assert instantiate(X, {"n": 7, "mode": "b"}).mode == "b"
    with pytest.raises(ValueError):
        instantiate(X, {"n": 11})
    with pytest.raises(ValueError):
        instantiate(X, {"mode": "c"})
    with pytest.raises(ValueError):
        instantiate(X, {"unknown": 1})


def test_block_file_errors():
    with pytest.raises(ValueError, match="no class decorated"):
        load_block("x = 1\n")


def _job(code: str, task_y=None):
    rng = np.random.default_rng(0)
    X = rng.normal(size=(120, 3))
    job = {"code": code, "name": "t.slblock.py", "X": X.tolist(), "names": ["a", "b", "c"], "params": {}}
    if task_y is not None:
        job["y"] = task_y(X)
        job["classes"] = ["healthy", "fault"]
    return job


def test_worker_trains_and_checks_itself():
    code = (ROOT / "examples" / "blocks" / "isolation_forest.slblock.py").read_text(encoding="utf-8")
    res = worker.train(_job(code))
    assert res["ok"] and res["model"]["format"] == "signallab.model/1"
    assert res["check"]["numpy_vs_library_max_abs"] < 1e-12
    assert len(res["python_out"]) == 120


def test_classifier_outputs_follow_the_given_class_order():
    code = (ROOT / "examples" / "blocks" / "fault_classifier.slblock.py").read_text(encoding="utf-8")
    res = worker.train(_job(code, lambda X: ["fault" if v > 0 else "healthy" for v in X[:, 0]]))
    assert res["model"]["classes"] == ["healthy", "fault"]
    out = np.asarray(res["python_out"])
    X = np.asarray(_job(code)["X"])
    # class 0 (healthy) is likely where a <= 0
    assert np.mean(out[X[:, 0] < -0.5, 0] > 0.5) > 0.9


def test_feature_selection():
    code = '''
from signallab import Param, block

@block(id="t.sel", title="Sel", task="anomaly")
class Sel:
    features = Param.text("c, a")

    def fit(self, X, names, y=None):
        from sklearn.ensemble import IsolationForest
        assert names == ["c", "a"] and X.shape[1] == 2
        return IsolationForest(n_estimators=5, random_state=0).fit(X)
'''
    res = worker.train(_job(code))
    assert res["model"]["features"] == ["c", "a"]


def test_unsupported_estimator_is_refused():
    from sklearn.svm import SVC

    X = np.random.default_rng(1).normal(size=(40, 2))
    est = SVC().fit(X, X[:, 0] > 0)
    with pytest.raises(UnsupportedModel):
        to_model(est, ["a", "b"], "classify")


def test_hand_built_model():
    m = Model("regress", ["x", "y"]).affine([[2.0, -1.0]], [0.5]).activation("tanh")
    out = m.predict([[1.0, 1.0], [0.0, 0.0]])
    assert np.allclose(out[:, 0], np.tanh([1.5, 0.5]))
    doc = m.to_json()
    assert doc["outputs"] == ["value"] and doc["steps"][1]["function"] == "tanh"


def test_worker_onnx_job_returns_onnxruntime_outputs(tmp_path):
    """The `onnx` worker job (Studio's check of ml.onnx blocks) runs a model in ONNX Runtime."""
    import json
    import subprocess
    import sys

    import numpy as np
    import pytest

    onnx = pytest.importorskip("onnx")
    pytest.importorskip("onnxruntime")
    from onnx import TensorProto, helper, numpy_helper

    w = np.array([[1.0, -2.0], [0.5, 3.0], [2.0, 1.0]], dtype=np.float32)
    graph = helper.make_graph(
        [helper.make_node("MatMul", ["x", "w"], ["m"]), helper.make_node("Relu", ["m"], ["y"])], "g",
        [helper.make_tensor_value_info("x", TensorProto.FLOAT, [1, 3])],
        [helper.make_tensor_value_info("y", TensorProto.FLOAT, [1, 2])],
        initializer=[numpy_helper.from_array(w, "w")])
    model = helper.make_model(graph, opset_imports=[helper.make_opsetid("", 17)])
    model.ir_version = 8
    path = tmp_path / "m.onnx"
    onnx.save(model, str(path))
    X = [[1.0, 2.0, 3.0], [-1.0, 0.0, 1.0]]
    job, out = tmp_path / "job.json", tmp_path / "out.json"
    job.write_text(json.dumps({"model": str(path), "X": X}))
    root = Path(__file__).resolve().parents[1]
    r = subprocess.run([sys.executable, "-m", "signallab.worker", "onnx", str(job), str(out)], cwd=root, capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    res = json.loads(out.read_text())
    expected = np.maximum(np.asarray(X, dtype=np.float32) @ w, 0)
    assert np.allclose(res["outputs"], expected)
    assert res["inputs_info"][0]["shape"] == [1, 3]
