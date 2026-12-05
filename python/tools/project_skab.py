"""Project P3: anomalies of a real water-pump test rig (SKAB v0.9), docs/PROJECTS.md.

SKAB's protocol (core/utils.py, notebooks): in each of the 34 experiments with anomalies, the
first 400 rows train a detector and the rest test it; TP, FP, TN, FN are summed over the test
rows of all experiments; F1 = TP / (TP + (FP + FN) / 2), FAR = FP / (FP + TN), MAR = FN / (FN + TP).

examples/skab_pump.slpipe.json runs in signallab-runtime (SignalLab's C++ engine) on every
experiment: `--fit 400` learns the Mahalanobis (Hotelling's T-squared) baseline and, behind it,
the EWMA and CUSUM charts of the score from the first 400 rows. Detectors scored:

  t2        T-squared above its upper control limit, UCL = 4/3 x the 99.9 % quantile of the
            training scores (the rule of SKAB's own Conv-AE notebook), learned by detect.limit
  limit5s   the same limit with a 5 s alarm delay (raise after 5 s above, clear after 5 s below)
  ewma      EWMA chart of the T-squared score (lambda 0.2, limit 3)
  cusum     CUSUM chart of the T-squared score (k 0.5, h 5)
  always    every point an anomaly: the F1 a detector gets for nothing on these test rows

Writes docs/projects/skab.json (the numbers Studio's selftest reproduces).

    .venv\\Scripts\\python python\\tools\\project_skab.py   (data: get_project_data.py skab)
"""

from __future__ import annotations

import json
import subprocess
import sys
import tempfile
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))
from sl_paths import data_dir  # noqa: E402

ROOT = Path(__file__).resolve().parents[2]
DATA = data_dir() / "skab"  # Documents\SignalLab\data as Studio sees it, or $SIGNALLAB_DATA
RUNTIME = ROOT / "build" / "windows-release" / "signallab-runtime.exe"
TRAIN = 400


def experiments() -> list[Path]:
    files = []
    for sub in ("valve1", "valve2", "other"):
        files += sorted((DATA / sub).glob("*.csv"), key=lambda p: int(p.stem))
    return files


def labels(path: Path) -> np.ndarray:
    a = np.genfromtxt(path, delimiter=";", names=True, dtype=None, encoding="utf-8")
    return np.asarray(a["anomaly"], dtype=float)


def run(path: Path, tmp: Path) -> dict:
    pipe = json.loads((ROOT / "examples" / "skab_pump.slpipe.json").read_text())
    pipe["blocks"][0]["params"]["path"] = str(path)
    for ref, name in (("t2.score", "t2"), ("alarm.alarm", "limit"), ("alarm5s.alarm", "limit5s"), ("ewma.alarm", "ewma"), ("cusum.alarm", "cusum")):
        pipe["blocks"].append({"id": "rec_" + name, "type": "output.recorder", "inputs": {"in": ref}, "params": {"path": name + ".csv"}})
    pp = tmp / "p.json"
    pp.write_text(json.dumps(pipe))
    out = tmp / path.stem
    subprocess.run([str(RUNTIME), "run", str(pp), "--fit", str(TRAIN), "--out", str(out)], check=True, capture_output=True)
    r = {"t2": np.genfromtxt(out / "t2.csv", delimiter=",", names=True)["value"]}
    for n in ("limit", "limit5s", "ewma", "cusum"):
        r[n] = np.genfromtxt(out / f"{n}.csv", delimiter=",", names=True)["active"]
    return r


def events(truth: np.ndarray, alarm: np.ndarray) -> tuple[int, int, list[int], int]:
    """Event level on the test rows: anomaly episodes detected and missed, detection delays (s),
    false-alarm episodes (alarm onsets while the rig is normal)."""
    detected = missed = false = 0
    delays: list[int] = []
    k = 0
    n = len(truth)
    while k < n:
        if truth[k] == 1:
            e = k
            while e < n and truth[e] == 1:
                e += 1
            hit = np.flatnonzero(alarm[k:e] == 1)
            if len(hit):
                detected += 1
                delays.append(int(hit[0]))
            else:
                missed += 1
            k = e
        else:
            if alarm[k] == 1 and (k == 0 or alarm[k - 1] == 0):
                false += 1
            k += 1
    return detected, missed, delays, false


def score(tp, tn, fp, fn) -> dict:
    return {"f1": round(tp / (tp + (fn + fp) / 2), 4), "far": round(fp / (fp + tn) * 100, 2), "mar": round(fn / (fn + tp) * 100, 2),
            "tp": int(tp), "tn": int(tn), "fp": int(fp), "fn": int(fn)}


def main() -> int:
    files = experiments()
    totals = {k: [0, 0, 0, 0] for k in ("t2", "limit5s", "ewma", "cusum", "always")}
    ev = {k: [0, 0, [], 0] for k in totals}
    per_file = []
    with tempfile.TemporaryDirectory() as t:
        for f in files:
            y = labels(f)
            r = run(f, Path(t))
            n = len(y)
            assert len(r["t2"]) == n, f"{f}: {len(r['t2'])} scores for {n} rows"
            ucl = float(np.quantile(r["t2"][:TRAIN], 0.999) * 4 / 3)
            # "always": a detector that calls every point an anomaly, for scale
            # the limit learned by detect.limit in C++ must equal SKAB's rule computed here
            agree = bool(np.array_equal(r["limit"], (r["t2"] > ucl).astype(float)))
            pred = {"t2": r["limit"], "limit5s": r["limit5s"], "ewma": r["ewma"], "cusum": r["cusum"], "always": np.ones(n)}
            truth = y[TRAIN:]
            for k, p in pred.items():
                p = p[TRAIN:]
                tp = float(np.sum((truth == 1) & (p == 1)))
                tn = float(np.sum((truth == 0) & (p == 0)))
                fp = float(np.sum((truth == 0) & (p == 1)))
                fn = float(np.sum((truth == 1) & (p == 0)))
                for i, v in enumerate((tp, tn, fp, fn)):
                    totals[k][i] += v
                d, m, dl, fa = events(truth, p)
                ev[k][0] += d
                ev[k][1] += m
                ev[k][2] += dl
                ev[k][3] += fa
            per_file.append({"file": f"{f.parent.name}/{f.name}", "rows": n, "ucl": ucl, "cpp_limit_matches_python": bool(agree)})
    res = {"experiments": len(files), "train_rows": TRAIN, "files": per_file}
    for k, (tp, tn, fp, fn) in totals.items():
        res[k] = score(tp, tn, fp, fn)
        d, m, dl, fa = ev[k]
        res[k]["events"] = {"detected": d, "missed": m, "median_delay_s": float(np.median(dl)) if dl else None, "false_alarm_episodes": fa}
        print(f"{k:6s} F1 {res[k]['f1']:.2f}  FAR {res[k]['far']:.2f} %  MAR {res[k]['mar']:.2f} %  | anomalies detected {d}/{d + m}, "
              f"median delay {res[k]['events']['median_delay_s']} s, false-alarm episodes {fa}")
    dst = ROOT / "docs" / "projects"
    dst.mkdir(parents=True, exist_ok=True)
    (dst / "skab.json").write_text(json.dumps(res, indent=1) + "\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
