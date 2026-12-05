"""Project P2: remaining useful life of turbofan engines (NASA C-MAPSS FD001), docs/PROJECTS.md.

1. Trains in PyTorch an LSTM on windows of 30 cycles of the 14 informative sensors (min-max
   scaling inside the model, RUL target capped at 125), and a linear baseline on the same
   window (scikit-learn ridge). Both exported to examples/models/.
2. Runs examples/cmapss_rul.slpipe.json in signallab-runtime (SignalLab's C++ engine and ONNX
   interpreter) on every one of the 100 test engines and takes the RUL at its last cycle.
3. Compares with the true RUL (RUL_FD001): RMSE and the PHM08 score; checks the C++ outputs
   against ONNX Runtime on the same windows.
4. Writes docs/projects/cmapss.json (the numbers Studio's selftest reproduces).

    .venv\\Scripts\\python python\\tools\\project_cmapss.py   (data: get_project_data.py cmapss; needs PyTorch)
"""

from __future__ import annotations

import io
import json
import subprocess
import sys
import tempfile
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))
from sl_paths import data_dir  # noqa: E402

ROOT = Path(__file__).resolve().parents[2]
DATA = data_dir() / "cmapss"  # Documents\SignalLab\data as Studio sees it, or $SIGNALLAB_DATA
RUNTIME = ROOT / "build" / "windows-release" / "signallab-runtime.exe"
SENSORS = ["s2", "s3", "s4", "s7", "s8", "s9", "s11", "s12", "s13", "s14", "s15", "s17", "s20", "s21"]
WINDOW, CAP = 30, 125.0


def load(name: str):
    a = np.genfromtxt(DATA / name, delimiter=",", names=True)
    return a


def windows(table, cap: bool):
    X, y = [], []
    for u in np.unique(table["unit"]):
        rows = table[table["unit"] == u]
        S = np.stack([rows[s] for s in SENSORS], axis=1).astype(np.float32)
        n = len(S)
        for end in range(WINDOW, n + 1):
            X.append(S[end - WINDOW:end])
            r = n - end
            y.append(min(r, CAP) if cap else r)
    return np.asarray(X), np.asarray(y, dtype=np.float32)


def phm_score(err: np.ndarray) -> float:
    """PHM08 scoring: late predictions (err > 0) are penalised more than early ones."""
    return float(np.sum(np.where(err < 0, np.exp(-err / 13.0) - 1, np.exp(err / 10.0) - 1)))


def train_models(out: Path):
    import torch
    from torch import nn
    from sklearn.linear_model import Ridge
    from skl2onnx import to_onnx

    torch.manual_seed(0)
    np.random.seed(0)
    train = load("train_FD001.csv")
    X, y = windows(train, cap=True)
    lo = X.reshape(-1, len(SENSORS)).min(axis=0)
    hi = X.reshape(-1, len(SENSORS)).max(axis=0)
    span = np.where(hi - lo > 0, hi - lo, 1.0)

    class Rul(nn.Module):
        def __init__(self):
            super().__init__()
            self.register_buffer("lo", torch.tensor(lo).reshape(1, 1, -1))
            self.register_buffer("inv", torch.tensor(1.0 / span, dtype=torch.float32).reshape(1, 1, -1))
            self.lstm = nn.LSTM(len(SENSORS), 64, batch_first=True)
            self.head = nn.Sequential(nn.Linear(64, 32), nn.ReLU(), nn.Linear(32, 1))

        def forward(self, x):
            z = (x - self.lo) * self.inv
            h, _ = self.lstm(z)
            r = self.head(h[:, -1, :]) * CAP  # trained on RUL / CAP
            # the exported model limits the prediction to [0, CAP]; training sees it unclipped
            return r if self.training else torch.clamp(r, 0.0, CAP)

    model = Rul()
    opt = torch.optim.Adam(model.parameters(), lr=2e-3)
    xt, yt = torch.tensor(X), torch.tensor(y).reshape(-1, 1)
    lossf = nn.MSELoss()
    for epoch in range(35):
        model.train()
        perm = torch.randperm(len(xt))
        for b in range(0, len(xt), 256):
            j = perm[b:b + 256]
            opt.zero_grad()
            loss = lossf(model(xt[j]) / CAP, yt[j] / CAP)
            loss.backward()
            opt.step()
        if epoch % 5 == 4:
            print(f"  epoch {epoch + 1}: train RMSE {float(loss.detach()) ** 0.5 * CAP:.2f}")
    model.eval()
    buf = io.BytesIO()
    torch.onnx.export(model, torch.tensor(X[:1]), buf, input_names=["x"], output_names=["rul"], opset_version=17, dynamo=False)
    import onnx

    m = onnx.load_from_string(buf.getvalue())
    m.doc_string = f"Remaining useful life (cycles, capped at {CAP:g}) from the last {WINDOW} cycles of {', '.join(SENSORS)} (NASA C-MAPSS FD001)"
    onnx.save(m, str(out / "cmapss_rul_lstm.onnx"))

    # linear baseline on the same window: per-column min-max scaling, then ridge regression
    from sklearn.pipeline import make_pipeline
    from sklearn.preprocessing import MinMaxScaler

    ridge = make_pipeline(MinMaxScaler(), Ridge(alpha=1.0)).fit(X.reshape(len(X), -1), y)
    onx = to_onnx(ridge, X[:1].reshape(1, -1).astype(np.float32), target_opset={"": 17, "ai.onnx.ml": 3})
    onx.doc_string = "Linear baseline: ridge regression on the flattened 30-cycle window"
    open(out / "cmapss_rul_linear.onnx", "wb").write(onx.SerializeToString())
    print("models written")


def evaluate() -> dict:
    import onnxruntime as ort

    test = load("test_FD001.csv")
    truth = np.genfromtxt(DATA / "RUL_FD001.csv", delimiter=",", names=True)["rul"]
    pipe = json.loads((ROOT / "examples" / "cmapss_rul.slpipe.json").read_text())
    for b in pipe["blocks"]:
        if b["type"] == "source.table":
            b["params"]["path"] = str(DATA / "test_FD001.csv")
        if b["type"] == "ml.onnx":
            b["params"]["onnx"] = {"name": b["params"]["onnx"]["name"],
                                   "data": __import__("base64").b64encode((ROOT / "examples" / "models" / b["params"]["onnx"]["name"]).read_bytes()).decode()}
    pipe["blocks"].append({"id": "rec_lstm", "type": "output.recorder", "inputs": {"in": "rul.value"}, "params": {"path": "lstm.csv"}})
    pipe["blocks"].append({"id": "rec_lin", "type": "output.recorder", "inputs": {"in": "linear.value"}, "params": {"path": "linear.csv"}})
    lstm_pred, lin_pred = [], []
    sess = {n: ort.InferenceSession(str(ROOT / "examples" / "models" / n)) for n in ("cmapss_rul_lstm.onnx", "cmapss_rul_linear.onnx")}
    max_diff = 0.0
    with tempfile.TemporaryDirectory() as tmp:
        for u in range(1, 101):
            for b in pipe["blocks"]:
                if b["type"] == "source.table":
                    b["params"]["group"] = str(u)
            pp = Path(tmp) / "p.json"
            pp.write_text(json.dumps(pipe))
            out = Path(tmp) / f"u{u}"
            subprocess.run([str(RUNTIME), "run", str(pp), "--out", str(out)], check=True, capture_output=True)
            l1 = np.genfromtxt(out / "lstm.csv", delimiter=",", names=True)["value"]
            l2 = np.genfromtxt(out / "linear.csv", delimiter=",", names=True)["value"]
            lstm_pred.append(float(np.atleast_1d(l1)[-1]))
            lin_pred.append(float(np.atleast_1d(l2)[-1]))
            # the same last window in ONNX Runtime
            rows = test[test["unit"] == u]
            W = np.stack([rows[s] for s in SENSORS], axis=1).astype(np.float32)[-WINDOW:]
            o1 = sess["cmapss_rul_lstm.onnx"].run(None, {"x": W[None]})[0].ravel()[0]
            o2 = sess["cmapss_rul_linear.onnx"].run(None, {sess["cmapss_rul_linear.onnx"].get_inputs()[0].name: W.reshape(1, -1)})[0].ravel()[0]
            max_diff = max(max_diff, abs(o1 - lstm_pred[-1]) / max(1, abs(o1)), abs(o2 - lin_pred[-1]) / max(1, abs(o2)))
    lstm_pred, lin_pred = np.asarray(lstm_pred), np.asarray(lin_pred)
    res = {"engines": 100, "window": WINDOW, "cap": CAP, "sensors": SENSORS, "cpp_vs_onnxruntime_max_rel": float(max_diff)}
    for name, p in (("lstm", lstm_pred), ("linear", lin_pred)):
        err = p - truth
        errc = p - np.minimum(truth, CAP)
        res[name] = {"rmse": float(np.sqrt(np.mean(err ** 2))), "rmse_capped_truth": float(np.sqrt(np.mean(errc ** 2))),
                     "score": phm_score(err), "mae": float(np.mean(np.abs(err))), "predictions": [round(float(v), 6) for v in p]}
        print(f"{name}: RMSE {res[name]['rmse']:.2f} (true RUL capped at {CAP:g}: {res[name]['rmse_capped_truth']:.2f}), "
              f"PHM08 score {res[name]['score']:.0f}")
    print(f"C++ vs ONNX Runtime on the last windows: max relative difference {max_diff:.2e}")
    return res


def main() -> int:
    out = ROOT / "examples" / "models"
    out.mkdir(parents=True, exist_ok=True)
    if "--eval-only" not in sys.argv:
        train_models(out)
    res = evaluate()
    dst = ROOT / "docs" / "projects"
    dst.mkdir(parents=True, exist_ok=True)
    (dst / "cmapss.json").write_text(json.dumps(res, indent=1) + "\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
