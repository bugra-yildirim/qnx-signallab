"""Temporal anomaly recipe (docs/UPDATE_PACK.md, U24): a 1-D convolutional autoencoder on SKAB,
trained in PyTorch, exported to ONNX and run by SignalLab's C++ engine.

SKAB's protocol, as in project_skab.py: in each of the 34 experiments the first 400 rows train
the detector and the rest test it; the counts are summed over the test rows of all experiments.
Per experiment:

  1. the 8 sensors are standardised with the mean and deviation of the 400 training rows;
  2. a Conv-AE (Conv1d 8-32-16, stride 2, then ConvTranspose1d back; the architecture of SKAB's
     own Conv-AE notebook) learns to reconstruct 60-second windows of the training rows;
  3. the exported model takes features.window's 60 x 8 values (oldest first), standardises them
     itself and outputs the mean squared reconstruction error of the window: one score per step;
  4. the pipeline source.table -> features.window -> ml.onnx -> detect.limit runs in
     signallab-runtime with --fit 400: the limit is 4/3 x the 99.9 % quantile of the training
     scores, as for the T-squared detector.

The score is causal: the window ending at a row, so an alarm needs no future data.
Checks that the C++ scores equal PyTorch's (float32) on the test rows, and writes
docs/projects/skab_convae.json, examples/models/skab_convae.onnx (valve1/1, the experiment of
examples/skab_convae.slpipe.json).

    .venv\\Scripts\\python python\\tools\\project_skab_convae.py [--epochs 60] [--only valve1/1]
"""

from __future__ import annotations

import argparse
import base64
import io
import json
import subprocess
import sys
import tempfile
import time
from pathlib import Path

import numpy as np
import torch
from torch import nn

sys.path.insert(0, str(Path(__file__).resolve().parent))
from project_skab import DATA, ROOT, RUNTIME, TRAIN, events, experiments, labels, score  # noqa: E402

WINDOW = 60
SENSORS = ["Accelerometer1RMS", "Accelerometer2RMS", "Current", "Pressure", "Temperature", "Thermocouple", "Voltage",
           "Volume Flow RateRMS"]


def read(path: Path) -> np.ndarray:
    a = np.genfromtxt(path, delimiter=";", names=True, dtype=None, encoding="utf-8")
    return np.stack([np.asarray(a[n.replace(" ", "_")], dtype=np.float64) for n in SENSORS], axis=1)


class ConvAE(nn.Module):
    """x: [1, 60 x 8] as features.window gives it (time-major); output: [1, 1] score."""

    def __init__(self, mean: np.ndarray, std: np.ndarray, channels: int = 8):
        super().__init__()
        self.register_buffer("mean", torch.tensor(mean, dtype=torch.float32).reshape(1, 1, -1))
        self.register_buffer("std", torch.tensor(std, dtype=torch.float32).reshape(1, 1, -1))
        self.enc = nn.Sequential(nn.Conv1d(channels, 32, 7, stride=2, padding=3), nn.ReLU(), nn.Dropout(0.2),
                                 nn.Conv1d(32, 16, 7, stride=2, padding=3), nn.ReLU())
        self.dec = nn.Sequential(nn.ConvTranspose1d(16, 16, 7, stride=2, padding=3, output_padding=1), nn.ReLU(), nn.Dropout(0.2),
                                 nn.ConvTranspose1d(16, 32, 7, stride=2, padding=3, output_padding=1), nn.ReLU(),
                                 nn.ConvTranspose1d(32, channels, 7, padding=3))
        self.channels = channels

    def reconstruct(self, s: torch.Tensor) -> torch.Tensor:  # s: [B, C, T], standardised
        return self.dec(self.enc(s))

    def standardise(self, x: torch.Tensor) -> torch.Tensor:  # [B, T x C] -> [B, C, T]
        w = x.reshape(x.shape[0], WINDOW, self.channels)
        return ((w - self.mean) / self.std).transpose(1, 2)

    def forward(self, x: torch.Tensor) -> torch.Tensor:
        s = self.standardise(x)
        r = self.reconstruct(s)
        return ((s - r) ** 2).mean(dim=(1, 2)).reshape(-1, 1)


def windows(rows: np.ndarray) -> np.ndarray:
    """features.window's view: window t = rows t-59..t, the first row repeated before the start."""
    pad = np.concatenate([np.repeat(rows[:1], WINDOW - 1, axis=0), rows])
    return np.stack([pad[t:t + WINDOW].reshape(-1) for t in range(len(rows))])


def train(rows: np.ndarray, epochs: int, seed: int) -> ConvAE:
    torch.manual_seed(seed)
    mean = rows[:TRAIN].mean(axis=0)
    std = rows[:TRAIN].std(axis=0)
    std[std < 1e-9] = 1.0
    m = ConvAE(mean, std)
    # training windows lie wholly inside the training rows; the last 10 % validate
    w = windows(rows[:TRAIN])[WINDOW - 1:]
    x = torch.tensor(w, dtype=torch.float32)
    n_val = max(1, len(x) // 10)
    xt, xv = x[:-n_val], x[-n_val:]
    opt = torch.optim.Adam(m.parameters(), lr=1e-3)
    best, best_state, wait = float("inf"), None, 0
    g = torch.Generator().manual_seed(seed)
    for _ in range(epochs):
        m.train()
        for idx in torch.randperm(len(xt), generator=g).split(32):
            opt.zero_grad()
            loss = m(xt[idx]).mean()
            loss.backward()
            opt.step()
        m.eval()
        with torch.no_grad():
            v = float(m(xv).mean())
        if v < best - 1e-6:
            best, best_state, wait = v, {k: t.clone() for k, t in m.state_dict().items()}, 0
        else:
            wait += 1
            if wait >= 8:
                break
    m.load_state_dict(best_state)
    return m.eval()


def onnx_bytes(m: ConvAE, doc: str) -> bytes:
    import onnx

    buf = io.BytesIO()
    example = torch.zeros(1, WINDOW * m.channels)
    try:
        torch.onnx.export(m, example, buf, input_names=["x"], output_names=["score"], opset_version=17, dynamo=False)
    except TypeError:
        torch.onnx.export(m, example, buf, input_names=["x"], output_names=["score"], opset_version=17)
    model = onnx.load_from_string(buf.getvalue())
    model.doc_string = doc
    model.producer_name = "pytorch"
    return model.SerializeToString()


def pipeline(path: Path, model: bytes) -> dict:
    p = json.loads((ROOT / "examples" / "skab_convae.slpipe.json").read_text())
    p["blocks"][0]["params"]["path"] = str(path)
    for b in p["blocks"]:
        if b["type"] == "ml.onnx":
            b["params"]["onnx"] = {"name": "skab_convae.onnx", "data": base64.b64encode(model).decode()}
    for ref, name in (("ae.value", "score"), ("alarm.alarm", "limit"), ("alarm5s.alarm", "limit5s")):
        p["blocks"].append({"id": "rec_" + name, "type": "output.recorder", "inputs": {"in": ref}, "params": {"path": name + ".csv"}})
    return p


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--epochs", type=int, default=60)
    ap.add_argument("--only", default="")
    args = ap.parse_args()
    files = [f for f in experiments() if not args.only or f"{f.parent.name}/{f.stem}" == args.only]
    if not files:
        print("no SKAB data: python python/tools/get_project_data.py skab")
        return 1
    totals = {k: [0, 0, 0, 0] for k in ("convae", "convae5s")}
    ev = {k: [0, 0, [], 0] for k in totals}
    per_file = []
    worst_parity = 0.0
    t0 = time.time()
    with tempfile.TemporaryDirectory() as t:
        for i, f in enumerate(files):
            rows = read(f)
            y = labels(f)
            m = train(rows, args.epochs, seed=1000 + i)
            name = f"{f.parent.name}/{f.stem}"
            model = onnx_bytes(m, f"SKAB {name}: 1-D convolutional autoencoder trained on the first {TRAIN} rows; "
                                  f"input features.window({WINDOW}) of the 8 sensors, output the mean squared "
                                  f"reconstruction error of the window")
            if name == "valve1/1":
                (ROOT / "examples" / "models" / "skab_convae.onnx").write_bytes(model)
            pp = Path(t) / "p.json"
            pp.write_text(json.dumps(pipeline(f, model)))
            out = Path(t) / f.stem
            subprocess.run([str(RUNTIME), "run", str(pp), "--fit", str(TRAIN), "--out", str(out)], check=True, capture_output=True)
            s_cpp = np.genfromtxt(out / "score.csv", delimiter=",", names=True)["value"]
            with torch.no_grad():
                s_torch = m(torch.tensor(windows(rows), dtype=torch.float32)).numpy().ravel()
            parity = float(np.max(np.abs(s_cpp - s_torch) / np.maximum(1e-3, np.abs(s_torch))))
            worst_parity = max(worst_parity, parity)
            pred = {"convae": np.genfromtxt(out / "limit.csv", delimiter=",", names=True)["active"],
                    "convae5s": np.genfromtxt(out / "limit5s.csv", delimiter=",", names=True)["active"]}
            truth = y[TRAIN:]
            for k, p in pred.items():
                p = p[TRAIN:]
                c = (float(np.sum((truth == 1) & (p == 1))), float(np.sum((truth == 0) & (p == 0))),
                     float(np.sum((truth == 0) & (p == 1))), float(np.sum((truth == 1) & (p == 0))))
                for j, v in enumerate(c):
                    totals[k][j] += v
                d, mi, dl, fa = events(truth, p)
                ev[k][0] += d
                ev[k][1] += mi
                ev[k][2] += dl
                ev[k][3] += fa
            ucl = float(np.quantile(s_cpp[:TRAIN], 0.999) * 4 / 3)
            per_file.append({"file": name, "rows": len(y), "ucl": ucl, "cpp_vs_torch_rel_error": parity})
            print(f"{name:12s} ucl {ucl:.4f}  C++ vs PyTorch {parity:.1e}  ({time.time() - t0:.0f} s)", flush=True)
    res = {"experiments": len(files), "train_rows": TRAIN, "window": WINDOW, "worst_cpp_vs_torch_rel_error": worst_parity,
           "files": per_file}
    for k, (tp, tn, fp, fn) in totals.items():
        res[k] = score(tp, tn, fp, fn)
        d, mi, dl, fa = ev[k]
        res[k]["events"] = {"detected": d, "missed": mi, "median_delay_s": float(np.median(dl)) if dl else None, "false_alarm_episodes": fa}
        print(f"{k:8s} F1 {res[k]['f1']:.2f}  FAR {res[k]['far']:.2f} %  MAR {res[k]['mar']:.2f} %  | anomalies detected {d}/{d + mi}, "
              f"median delay {res[k]['events']['median_delay_s']} s, false-alarm episodes {fa}")
    if not args.only:
        (ROOT / "docs" / "projects" / "skab_convae.json").write_text(json.dumps(res, indent=1) + "\n")
    return 0 if worst_parity < 1e-3 else 2


if __name__ == "__main__":
    sys.exit(main())
