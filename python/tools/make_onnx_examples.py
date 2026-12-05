"""Trains the example ONNX models in examples/models/ with PyTorch, on data that the fan_monitor
pipeline produced on the simulated board (Studio collects it: signallab-studio --make-example-onnx).

    fan_autoencoder.onnx  input: fan_monitor's features (features.out)
                          output: score = reconstruction error of the standardized features
    fan_fault_cnn.onnx    input: one filtered vibration frame (hp.out, 512 samples)
                          outputs: class (0 healthy, 1 imbalance, 2 bearing), probabilities

Usage: python make_onnx_examples.py data.json OUTDIR   (needs python/requirements-examples.txt)
"""

from __future__ import annotations

import io
import json
import sys
from pathlib import Path

import numpy as np
import torch
from torch import nn


def export(model: nn.Module, example: torch.Tensor, path: Path, outputs: list[str], doc: str) -> None:
    import onnx

    model.eval()
    buf = io.BytesIO()
    try:
        torch.onnx.export(model, example, buf, input_names=["x"], output_names=outputs, opset_version=17, dynamo=False)
    except TypeError:
        torch.onnx.export(model, example, buf, input_names=["x"], output_names=outputs, opset_version=17)
    m = onnx.load_from_string(buf.getvalue())
    m.doc_string = doc
    m.producer_name = "pytorch"
    onnx.save(m, str(path))


def auc(neg: np.ndarray, pos: np.ndarray) -> float:
    """Probability that a faulty score exceeds a healthy one (Mann-Whitney)."""
    allv = np.concatenate([neg, pos])
    ranks = allv.argsort().argsort() + 1
    rp = ranks[len(neg):].sum()
    return float((rp - len(pos) * (len(pos) + 1) / 2) / (len(pos) * len(neg)))


class AutoEncoder(nn.Module):
    def __init__(self, mean: np.ndarray, std: np.ndarray):
        super().__init__()
        self.register_buffer("mean", torch.tensor(mean, dtype=torch.float32).reshape(1, -1))
        self.register_buffer("inv_std", torch.tensor(1.0 / std, dtype=torch.float32).reshape(1, -1))
        n = len(mean)
        self.enc = nn.Sequential(nn.Linear(n, 8), nn.Tanh(), nn.Linear(8, 3))
        self.dec = nn.Sequential(nn.Linear(3, 8), nn.Tanh(), nn.Linear(8, n))

    def forward(self, x):
        z = (x - self.mean) * self.inv_std
        r = self.dec(self.enc(z))
        return ((z - r) ** 2).mean(dim=1, keepdim=True)


class FaultCnn(nn.Module):
    def __init__(self, scale: float, classes: int):
        super().__init__()
        self.scale = 1.0 / scale
        self.net = nn.Sequential(
            nn.Conv1d(1, 8, 9, stride=2, padding=4), nn.BatchNorm1d(8), nn.ReLU(), nn.MaxPool1d(2),
            nn.Conv1d(8, 16, 7, stride=2, padding=3), nn.BatchNorm1d(16), nn.ReLU(), nn.MaxPool1d(2),
            nn.Conv1d(16, 16, 5, padding=2), nn.ReLU(),
        )
        self.head = nn.Linear(16, classes)

    def logits(self, x):
        h = self.net(x * self.scale)
        return self.head(h.mean(dim=2))

    def forward(self, x):
        p = torch.softmax(self.logits(x), dim=1)
        return torch.argmax(p, dim=1), p


def main(data_path: str, out_dir: str) -> int:
    torch.manual_seed(0)
    np.random.seed(0)
    data = json.loads(Path(data_path).read_text())
    out = Path(out_dir)
    out.mkdir(parents=True, exist_ok=True)

    # ---- autoencoder on the healthy feature vectors
    H = np.asarray(data["healthy_features"]["X"], dtype=np.float32)
    names = data["healthy_features"]["names"]
    mean, std = H.mean(axis=0), H.std(axis=0) + 1e-6
    ae = AutoEncoder(mean, std)
    opt = torch.optim.Adam(ae.parameters(), lr=1e-2)
    xt = torch.tensor(H)
    for _ in range(600):
        opt.zero_grad()
        loss = ae(xt).mean()
        loss.backward()
        opt.step()
    ae.eval()
    L = data["labelled_features"]
    LX = np.asarray(L["X"], dtype=np.float32)
    ly = np.asarray(L["y"])
    with torch.no_grad():
        s = ae(torch.tensor(LX)).numpy().ravel()
    print(f"autoencoder: {len(names)} features, AUC healthy vs faulty {auc(s[ly == 'healthy'], s[ly != 'healthy']):.3f}, "
          f"healthy scores median {np.median(s[ly == 'healthy']):.3f}, faulty median {np.median(s[ly != 'healthy']):.3f}")
    export(ae, torch.tensor(H[:1]), out / "fan_autoencoder.onnx", ["score"],
           "Anomaly score: reconstruction error of fan_monitor's standardized features (" + ", ".join(names) + ")")

    # ---- 1-D CNN on filtered vibration frames
    F = data["labelled_frames"]
    X = np.asarray(F["X"], dtype=np.float32)
    classes = F["classes"]
    y = np.asarray([classes.index(c) for c in F["y"]])
    # time split per class: first 70 % train, last 30 % test
    train, test = [], []
    for c in range(len(classes)):
        idx = np.flatnonzero(y == c)
        k = int(len(idx) * 0.7)
        train += idx[:k].tolist()
        test += idx[k:].tolist()
    cnn = FaultCnn(float(X[train].std()), len(classes))
    opt = torch.optim.Adam(cnn.parameters(), lr=3e-3)
    xt, yt = torch.tensor(X[train]).unsqueeze(1), torch.tensor(y[train])
    lossf = nn.CrossEntropyLoss()
    for epoch in range(40):
        cnn.train()
        perm = torch.randperm(len(xt))
        for b in range(0, len(xt), 32):
            j = perm[b:b + 32]
            opt.zero_grad()
            loss = lossf(cnn.logits(xt[j]), yt[j])
            loss.backward()
            opt.step()
    cnn.eval()
    with torch.no_grad():
        pred, _ = cnn(torch.tensor(X[test]).unsqueeze(1))
    acc = float((pred.numpy() == y[test]).mean())
    print(f"fault CNN: classes {classes}, test accuracy {acc:.3f} on {len(test)} frames")
    export(cnn, torch.tensor(X[:1]).unsqueeze(1), out / "fan_fault_cnn.onnx", ["class", "probabilities"],
           "Fault class from one filtered vibration frame (fan_monitor hp.out, 512 samples): " +
           ", ".join(f"{k} {c}" for k, c in enumerate(classes)))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1], sys.argv[2]))
