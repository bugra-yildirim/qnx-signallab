"""Writes tests/fixtures/onnx_cases.json: ONNX models (PyTorch, scikit-learn via skl2onnx, and
hand-built graphs), test inputs and ONNX Runtime's outputs. SignalLab's C++ interpreter must
reproduce them (tests/unit/test_onnx.cpp, on Windows and QNX).

    .venv\\Scripts\\python python\\tools\\make_onnx_fixtures.py
"""

from __future__ import annotations

import base64
import io
import json
import sys
import warnings
from pathlib import Path

import numpy as np

warnings.filterwarnings("ignore")

ROOT = Path(__file__).resolve().parents[2]
OUT = ROOT / "tests" / "fixtures" / "onnx_cases.json"

ROWS = 6  # test inputs per model


def run_ort(model_bytes: bytes, inputs: np.ndarray, shape: list[int]) -> list[list[float]]:
    import onnxruntime as ort

    sess = ort.InferenceSession(model_bytes, providers=["CPUExecutionProvider"])
    name = sess.get_inputs()[0].name
    outs = []
    for row in inputs:
        res = sess.run(None, {name: row.reshape(shape).astype(np.float32)})
        flat = []
        for r in res:
            flat.extend(np.asarray(r, dtype=np.float64).ravel().tolist())
        outs.append(flat)
    return outs


def case(name: str, model_bytes: bytes, shape: list[int], rng: np.random.Generator, scale: float = 1.0, inputs=None) -> dict:
    n = int(np.prod(shape))
    if inputs is None:
        inputs = rng.normal(0, scale, (ROWS, n))
    inputs = np.asarray(inputs, dtype=np.float32).reshape(-1, n)
    return {
        "name": name,
        "model": base64.b64encode(model_bytes).decode(),
        "shape": shape,
        "inputs": inputs.astype(np.float64).tolist(),
        "outputs": run_ort(model_bytes, inputs, shape),
    }


# ---------------------------------------------------------------- PyTorch

def torch_bytes(model, example) -> bytes:
    import torch

    model.eval()
    buf = io.BytesIO()
    try:
        torch.onnx.export(model, example, buf, input_names=["x"], output_names=["y"], opset_version=17, dynamo=False)
    except TypeError:
        torch.onnx.export(model, example, buf, input_names=["x"], output_names=["y"], opset_version=17)
    return buf.getvalue()


def torch_cases(rng: np.random.Generator) -> list[dict]:
    import torch
    from torch import nn

    torch.manual_seed(0)
    cases = []

    class Mlp(nn.Module):
        def __init__(self):
            super().__init__()
            self.net = nn.Sequential(nn.Linear(8, 16), nn.BatchNorm1d(16), nn.ReLU(), nn.Linear(16, 12), nn.Tanh(),
                                     nn.Linear(12, 3), nn.Softmax(dim=1))

        def forward(self, x):
            return self.net(x)

    m = Mlp()
    with torch.no_grad():  # non-trivial batch-norm statistics
        m.net[1].running_mean.uniform_(-0.5, 0.5)
        m.net[1].running_var.uniform_(0.5, 2.0)
    cases.append(case("torch_mlp_batchnorm_softmax", torch_bytes(m, torch.randn(1, 8)), [1, 8], rng))

    class Cnn(nn.Module):  # 1-D CNN on a raw frame
        def __init__(self):
            super().__init__()
            self.c1 = nn.Conv1d(1, 4, 7, stride=2, padding=3)
            self.bn = nn.BatchNorm1d(4)
            self.c2 = nn.Conv1d(4, 6, 5, padding=2, dilation=1)
            self.pool = nn.MaxPool1d(2)
            self.avg = nn.AvgPool1d(3, stride=2, padding=1)
            self.head = nn.Linear(6, 2)

        def forward(self, x):
            x = torch.relu(self.bn(self.c1(x)))
            x = self.pool(torch.relu(self.c2(x)))
            x = self.avg(x)
            x = x.mean(dim=2)
            return self.head(x)

    m = Cnn()
    with torch.no_grad():
        m.bn.running_mean.uniform_(-0.2, 0.2)
        m.bn.running_var.uniform_(0.5, 1.5)
    cases.append(case("torch_cnn1d", torch_bytes(m, torch.randn(1, 1, 64)), [1, 1, 64], rng))

    class Lstm(nn.Module):  # sequence of feature vectors -> remaining life
        def __init__(self):
            super().__init__()
            self.lstm = nn.LSTM(5, 8, batch_first=True)
            self.head = nn.Linear(8, 1)

        def forward(self, x):
            y, _ = self.lstm(x)
            return self.head(y[:, -1, :])

    cases.append(case("torch_lstm", torch_bytes(Lstm(), torch.randn(1, 12, 5)), [1, 12, 5], rng))

    class BiGru(nn.Module):
        def __init__(self):
            super().__init__()
            self.gru = nn.GRU(4, 6, batch_first=True, bidirectional=True)
            self.head = nn.Linear(12, 2)

        def forward(self, x):
            y, _ = self.gru(x)
            return self.head(y[:, -1, :])

    cases.append(case("torch_bigru", torch_bytes(BiGru(), torch.randn(1, 10, 4)), [1, 10, 4], rng))

    class AutoEncoder(nn.Module):  # anomaly score = reconstruction error, inside the graph
        def __init__(self):
            super().__init__()
            self.enc = nn.Sequential(nn.Linear(10, 6), nn.ReLU(), nn.Linear(6, 3))
            self.dec = nn.Sequential(nn.Linear(3, 6), nn.ReLU(), nn.Linear(6, 10))

        def forward(self, x):
            r = self.dec(self.enc(x))
            return ((x - r) ** 2).mean(dim=1, keepdim=True)

    cases.append(case("torch_autoencoder_error", torch_bytes(AutoEncoder(), torch.randn(1, 10)), [1, 10], rng))

    class Norm(nn.Module):  # LayerNorm, GELU, Conv2d, global pooling
        def __init__(self):
            super().__init__()
            self.conv = nn.Conv2d(1, 3, (3, 3), padding=1, stride=(1, 2))
            self.ln = nn.LayerNorm(3)
            self.head = nn.Linear(3, 2)

        def forward(self, x):
            x = torch.nn.functional.gelu(self.conv(x))
            x = torch.nn.functional.adaptive_avg_pool2d(x, 1).flatten(1)
            return self.head(self.ln(x))

    cases.append(case("torch_conv2d_layernorm_gelu", torch_bytes(Norm(), torch.randn(1, 1, 8, 12)), [1, 1, 8, 12], rng))
    return cases


# ---------------------------------------------------------------- scikit-learn

def sk_data(rng, n=240, d=5, classes=3):
    y = rng.integers(0, classes, n)
    centers = rng.normal(0, 2.0, (classes, d))
    X = centers[y] + rng.normal(0, 1.0, (n, d))
    X[:, 1] *= 5
    return X.astype(np.float32), y


def sk_bytes(est, d: int) -> bytes:
    from skl2onnx import to_onnx

    options = {id(est): {"zipmap": False}} if hasattr(est, "predict_proba") or hasattr(est, "classes_") else None
    try:
        onx = to_onnx(est, np.zeros((1, d), dtype=np.float32), target_opset={"": 17, "ai.onnx.ml": 3}, options=options)
    except Exception:
        onx = to_onnx(est, np.zeros((1, d), dtype=np.float32), target_opset={"": 17, "ai.onnx.ml": 3})
    return onx.SerializeToString()


def sklearn_cases(rng: np.random.Generator) -> list[dict]:
    from sklearn.ensemble import GradientBoostingClassifier, GradientBoostingRegressor, IsolationForest, RandomForestClassifier
    from sklearn.linear_model import LogisticRegression, Ridge
    from sklearn.neural_network import MLPRegressor
    from sklearn.pipeline import make_pipeline
    from sklearn.preprocessing import MinMaxScaler, StandardScaler
    from sklearn.svm import SVC, SVR, OneClassSVM

    cases = []
    X3, y3 = sk_data(rng, classes=3)
    X2, y2 = sk_data(rng, classes=2)
    test3 = X3[:ROWS] + rng.normal(0, 0.5, (ROWS, X3.shape[1])).astype(np.float32)
    test2 = X2[:ROWS] + rng.normal(0, 0.5, (ROWS, X2.shape[1])).astype(np.float32)
    d = X3.shape[1]

    models = [
        ("sk_logreg_multiclass", make_pipeline(StandardScaler(), LogisticRegression(max_iter=500)).fit(X3, y3), test3),
        ("sk_logreg_binary", LogisticRegression(max_iter=500).fit(X2, y2), test2),
        ("sk_rf_multiclass", RandomForestClassifier(n_estimators=12, max_depth=5, random_state=0).fit(X3, y3), test3),
        ("sk_rf_binary", RandomForestClassifier(n_estimators=8, max_depth=4, random_state=0).fit(X2, y2), test2),
        ("sk_gbm_binary", GradientBoostingClassifier(n_estimators=15, max_depth=3, random_state=0).fit(X2, y2), test2),
        ("sk_gbm_multiclass", GradientBoostingClassifier(n_estimators=10, max_depth=3, random_state=0).fit(X3, y3), test3),
        ("sk_gbm_regressor", GradientBoostingRegressor(n_estimators=20, max_depth=3, random_state=0).fit(X3, X3[:, 0] * 2 - X3[:, 2]), test3),
        ("sk_svc_rbf_multiclass", make_pipeline(StandardScaler(), SVC(kernel="rbf", gamma=0.3)).fit(X3, y3), test3),
        ("sk_svc_rbf_binary", make_pipeline(StandardScaler(), SVC(kernel="rbf")).fit(X2, y2), test2),
        ("sk_svc_proba", make_pipeline(StandardScaler(), SVC(kernel="rbf", probability=True, random_state=0)).fit(X3, y3), test3),
        ("sk_svc_poly", make_pipeline(MinMaxScaler(), SVC(kernel="poly", degree=3)).fit(X3, y3), test3),
        ("sk_svr", make_pipeline(StandardScaler(), SVR(kernel="rbf")).fit(X3, X3[:, 0]), test3),
        ("sk_oneclass_svm", make_pipeline(StandardScaler(), OneClassSVM(nu=0.1, gamma=0.2)).fit(X3[y3 == 0]), test3),
        ("sk_isolation_forest", IsolationForest(n_estimators=20, max_samples=64, random_state=0).fit(X3[y3 == 0]), test3),
        ("sk_mlp_regressor", make_pipeline(StandardScaler(), MLPRegressor(hidden_layer_sizes=(10, 6), max_iter=400, random_state=0)).fit(X3, X3[:, 3]), test3),
        ("sk_ridge", Ridge(alpha=0.5).fit(X3, np.c_[X3[:, 0], X3[:, 4]]), test3),
    ]
    for name, est, test in models:
        try:
            b = sk_bytes(est, d)
        except Exception as e:  # report, keep going
            print(f"skip {name}: {e}")
            continue
        cases.append(case(name, b, [1, d], rng, inputs=test))
    return cases


# ---------------------------------------------------------------- hand-built graphs

def helper_cases(rng: np.random.Generator) -> list[dict]:
    from onnx import TensorProto, helper, numpy_helper

    cases = []

    def build(name, nodes, inits, in_shape, outs, opset=17):
        graph = helper.make_graph(nodes, name, [helper.make_tensor_value_info("x", TensorProto.FLOAT, in_shape)],
                                  [helper.make_tensor_value_info(o, TensorProto.FLOAT if not o.startswith("i_") else TensorProto.INT64, None) for o in outs],
                                  initializer=[numpy_helper.from_array(v, k) for k, v in inits.items()])
        model = helper.make_model(graph, opset_imports=[helper.make_opsetid("", opset)], producer_name="signallab-fixtures")
        model.ir_version = 8
        return model.SerializeToString()

    # shape and indexing operators
    nodes = [
        helper.make_node("Reshape", ["x", "shape34"], ["r"]),
        helper.make_node("Transpose", ["r"], ["t"], perm=[1, 0]),
        helper.make_node("Slice", ["t", "starts", "ends", "axes", "steps"], ["s"]),
        helper.make_node("Gather", ["r", "idx"], ["g"], axis=1),
        helper.make_node("Concat", ["s", "g2"], ["c"], axis=0),
        helper.make_node("Reshape", ["g", "shape_g"], ["g2"]),
        helper.make_node("Clip", ["c", "lo", "hi"], ["clip"]),
        helper.make_node("Greater", ["r", "zero"], ["mask"]),
        helper.make_node("Where", ["mask", "r", "neg"], ["w"]),
        helper.make_node("Neg", ["r"], ["neg"]),
        helper.make_node("ReduceSum", ["w", "ax1"], ["rs"], keepdims=0),
        helper.make_node("ArgMax", ["r"], ["i_am"], axis=1, keepdims=0),
        helper.make_node("Split", ["r", "split"], ["sp1", "sp2"], axis=1),
        helper.make_node("Expand", ["sp1", "eshape"], ["e"]),
        helper.make_node("Softmax", ["e"], ["sm"], axis=0),
        helper.make_node("Pow", ["clip", "two"], ["p"]),
        helper.make_node("Sqrt", ["p"], ["sq"]),
    ]
    inits = {
        "shape34": np.array([3, 4], dtype=np.int64), "starts": np.array([3, 0], dtype=np.int64), "ends": np.array([0, 3], dtype=np.int64),
        "axes": np.array([0, 1], dtype=np.int64), "steps": np.array([-2, 1], dtype=np.int64), "idx": np.array([2, 0], dtype=np.int64),
        "shape_g": np.array([2, 3], dtype=np.int64), "lo": np.array(-0.5, dtype=np.float32), "hi": np.array(0.8, dtype=np.float32),
        "zero": np.array(0, dtype=np.float32), "ax1": np.array([1], dtype=np.int64), "split": np.array([1, 3], dtype=np.int64),
        "eshape": np.array([3, 2], dtype=np.int64), "two": np.array(2, dtype=np.float32),
    }
    order = ["r", "t", "s", "g", "g2", "c", "clip", "mask", "w", "neg", "rs", "i_am", "sp1", "sp2", "e", "sm", "p", "sq"]
    nodes = sorted(nodes, key=lambda n: max(order.index(o) for o in n.output))
    cases.append(case("graph_shape_ops", build("shape_ops", nodes, inits, [12], ["sq", "rs", "i_am", "sm", "sp2"]), [12], rng))

    # pooling corner cases: ceil mode, count_include_pad, 2-D max pool with strides
    nodes = [
        helper.make_node("Reshape", ["x", "s4"], ["r"]),
        helper.make_node("AveragePool", ["r"], ["a"], kernel_shape=[3, 3], strides=[2, 2], pads=[1, 1, 1, 1], ceil_mode=1, count_include_pad=1),
        helper.make_node("MaxPool", ["r"], ["m"], kernel_shape=[2, 3], strides=[2, 2], auto_pad="SAME_UPPER"),
        helper.make_node("GlobalMaxPool", ["r"], ["gm"]),
        helper.make_node("LeakyRelu", ["a"], ["lr"], alpha=0.1),
        helper.make_node("HardSigmoid", ["m"], ["hs"]),
        helper.make_node("Elu", ["gm"], ["el"]),
    ]
    inits = {"s4": np.array([1, 2, 7, 9], dtype=np.int64)}
    cases.append(case("graph_pooling", build("pooling", nodes, inits, [126], ["lr", "hs", "el"]), [126], rng))

    # GRU with linear_before_reset = 0 (PyTorch always exports 1), reverse direction, initial state;
    # LSTM with peepholes
    H, I, T = 5, 3, 7
    w = lambda *s: rng.normal(0, 0.5, s).astype(np.float32)  # noqa: E731
    nodes = [
        helper.make_node("Reshape", ["x", "s3"], ["seq"]),
        helper.make_node("GRU", ["seq", "W", "R", "B", "", "h0"], ["Y", "Yh"], hidden_size=H, direction="reverse", linear_before_reset=0),
        helper.make_node("LSTM", ["seq", "lW", "lR", "lB", "", "", "", "P"], ["lY", "lYh", "lYc"], hidden_size=H),
    ]
    inits = {"s3": np.array([T, 1, I], dtype=np.int64), "W": w(1, 3 * H, I), "R": w(1, 3 * H, H), "B": w(1, 6 * H), "h0": w(1, 1, H),
             "lW": w(1, 4 * H, I), "lR": w(1, 4 * H, H), "lB": w(1, 8 * H), "P": w(1, 3 * H)}
    cases.append(case("graph_gru_reverse_lstm_peephole", build("rnn", nodes, inits, [T * I], ["Y", "Yh", "lYh", "lYc"]), [T * I], rng))

    # ConvTranspose: 2-D with groups, strides, dilation, pads and output_padding; 1-D VALID
    nodes = [
        helper.make_node("Reshape", ["x", "s4"], ["r"]),
        helper.make_node("ConvTranspose", ["r", "W", "B"], ["y2"], group=2, strides=[2, 3], dilations=[1, 2], pads=[1, 0, 0, 2],
                         output_padding=[1, 0]),
        helper.make_node("Reshape", ["x", "s3"], ["r1"]),
        helper.make_node("ConvTranspose", ["r1", "W1"], ["y1"], auto_pad="VALID", strides=[2]),
    ]
    inits = {"s4": np.array([1, 4, 3, 5], dtype=np.int64), "W": w(4, 3, 3, 2), "B": w(6),
             "s3": np.array([1, 3, 20], dtype=np.int64), "W1": w(3, 2, 4)}
    cases.append(case("graph_conv_transpose", build("conv_transpose", nodes, inits, [60], ["y2", "y1"]), [60], rng))

    # a 1-D convolutional autoencoder as PyTorch exports it (Conv1d / ConvTranspose1d), with
    # the reconstruction error as the output (the SKAB Conv-AE recipe)
    import torch
    from torch import nn

    torch.manual_seed(5)

    class ConvAE(nn.Module):
        def __init__(self):
            super().__init__()
            self.enc = nn.Sequential(nn.Conv1d(4, 8, 7, stride=2, padding=3), nn.ReLU(), nn.Conv1d(8, 4, 7, stride=2, padding=3), nn.ReLU())
            self.dec = nn.Sequential(nn.ConvTranspose1d(4, 8, 7, stride=2, padding=3, output_padding=1), nn.ReLU(),
                                     nn.ConvTranspose1d(8, 4, 7, stride=2, padding=3, output_padding=1))

        def forward(self, x):
            s = x.reshape(1, 16, 4).transpose(1, 2)
            r = self.dec(self.enc(s))
            return ((s - r) ** 2).mean(dim=(1, 2)).reshape(1, 1)

    cases.append(case("torch_conv_autoencoder_error", torch_bytes(ConvAE().eval(), torch.randn(1, 64)), [1, 64], rng))
    return cases


def main() -> None:
    rng = np.random.default_rng(42)
    cases = torch_cases(rng) + sklearn_cases(rng) + helper_cases(rng)
    OUT.write_text(json.dumps({"format": "signallab.onnx-cases/1", "cases": cases}, indent=None) + "\n")
    print(f"{len(cases)} cases -> {OUT}")


if __name__ == "__main__":
    main()
