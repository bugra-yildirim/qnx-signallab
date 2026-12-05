"""WP5 (features, evaluation) of docs/process/ALGORITHM_ANALYSIS_PLAN.md: feature sets and leakage.

Paderborn bearing data (real damages: 6 healthy K0xx, 5 outer-race KAxx, 6 inner-race KIxx;
operating condition N15_M07_F10; vibration_1 at 64 kHz). Frames of 16384 samples (0.26 s).

Feature sets:
  OURS  what SignalLab's blocks compute today: RMS, peak, crest, kurtosis, std (features.time) and
        envelope-spectrum power in 8 bands (analysis.envelope + features.band)
  EXT   OURS + skewness, peak-to-peak, shape / impulse / clearance factors, spectral centroid,
        spread, entropy, envelope kurtosis, spectral kurtosis of the band
Classifier: random forest (exportable to SignalLab). Two splits:
  random   frames shuffled (the same bearing in train and test: the common leaky protocol)
  bearing  grouped 5-fold by bearing (no bearing in both)

    .venv\\Scripts\\python -I scripts\\analysis\\wp5_features.py [--data D:\\datasets\\PaderbornBearing\\extracted_main]
"""
from __future__ import annotations

import argparse
import json
from pathlib import Path

import numpy as np
import scipy.io
from scipy import signal, stats
from sklearn.ensemble import RandomForestClassifier
from sklearn.metrics import accuracy_score, f1_score
from sklearn.model_selection import GroupKFold, StratifiedKFold

FS = 64000
N = 16384
SOS = signal.butter(4, [2000, 20000], btype="bandpass", fs=FS, output="sos")
EDGES = np.geomspace(20, 2000, 9)


def frame_features(x):
    rms = np.sqrt(np.mean(x ** 2))
    peak = np.max(np.abs(x))
    std = np.std(x)
    kurt = stats.kurtosis(x)
    y = signal.sosfilt(SOS, x)
    e = np.abs(signal.hilbert(y))
    e0 = e - e.mean()
    w = np.hanning(N)
    a = np.abs(np.fft.rfft(e0 * w)) / w.sum() * 2
    f = np.arange(a.size) * FS / N
    bands = [np.sum(a[(f >= lo) & (f < hi)] ** 2) for lo, hi in zip(EDGES[:-1], EDGES[1:])]
    ours = [rms, peak, peak / rms, kurt, std] + bands
    p = np.abs(np.fft.rfft(x * w)) ** 2
    pn = p / p.sum()
    fx = np.arange(p.size) * FS / N
    cen = np.sum(fx * pn)
    spread = np.sqrt(np.sum((fx - cen) ** 2 * pn))
    ent = -np.sum(pn * np.log(pn + 1e-300)) / np.log(pn.size)
    mabs = np.mean(np.abs(x))
    ext = ours + [stats.skew(x), np.ptp(x), rms / mabs, peak / mabs, peak / np.mean(np.sqrt(np.abs(x))) ** 2,
                  cen, spread, ent, stats.kurtosis(e), stats.kurtosis(y)]
    return ours, ext


def load(folder: Path):
    O, E, y, g = [], [], [], []
    for d in sorted(folder.iterdir()):
        label = {"K0": 0, "KA": 1, "KI": 2}[d.name[:2]]
        for f in sorted(d.glob("N15_M07_F10_*.mat")):
            m = scipy.io.loadmat(f, squeeze_me=True, struct_as_record=False)
            o = m[[k for k in m if not k.startswith("__")][0]]
            x = [c.Data for c in o.Y if c.Name == "vibration_1"][0].astype(float)
            for i in range(x.size // N):
                a, b = frame_features(x[i * N:(i + 1) * N])
                O.append(a); E.append(b); y.append(label); g.append(d.name)
        print("loaded", d.name, len(y))
    return np.array(O), np.array(E), np.array(y), np.array(g)


def evaluate(X, y, g, split):
    accs, f1s = [], []
    cv = StratifiedKFold(5, shuffle=True, random_state=0).split(X, y) if split == "random" else GroupKFold(5).split(X, y, g)
    for tr, te in cv:
        m = RandomForestClassifier(200, random_state=0, n_jobs=-1).fit(X[tr], y[tr])
        p = m.predict(X[te])
        accs.append(accuracy_score(y[te], p))
        f1s.append(f1_score(y[te], p, average="macro"))
    return {"accuracy": round(float(np.mean(accs)), 3), "macro_f1": round(float(np.mean(f1s)), 3),
            "worst_fold_accuracy": round(float(np.min(accs)), 3)}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--data", default=r"D:\datasets\PaderbornBearing\extracted_main")
    a = ap.parse_args()
    O, E, y, g = load(Path(a.data))
    res = {"frames": int(len(y)), "bearings": int(len(set(g)))}
    for fs_name, X in (("OURS", O), ("EXT", E)):
        for split in ("random", "bearing"):
            res[f"{fs_name}_{split}"] = evaluate(X, y, g, split)
            print(fs_name, split, json.dumps(res[f"{fs_name}_{split}"]))
    Path("wp5_features.json").write_text(json.dumps(res, indent=1))


if __name__ == "__main__":
    main()
