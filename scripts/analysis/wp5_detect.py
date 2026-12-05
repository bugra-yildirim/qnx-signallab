"""WP5 (detection) of docs/process/ALGORITHM_ANALYSIS_PLAN.md: detectors on SKAB with SignalLab's protocol.

Same protocol as python/tools/project_skab.py: per experiment the first 400 rows train, the rest
test; TP / FP / TN / FN summed over all test rows; F1 = TP / (TP + (FP + FN) / 2). Every
detector gets the same alarm rule, chosen before looking at results:
  limit = 4/3 x the 99.9 % quantile of its training scores (SKAB's rule), then a 5 s alarm delay.
Detectors: Hotelling T^2 with the sample covariance (SignalLab today), with Ledoit-Wolf shrinkage,
with the minimum covariance determinant (robust), PCA T^2 + Q (SPE), and PyOD's ECOD, COPOD,
Isolation Forest, LOF (novelty) and k-NN.

    .venv\\Scripts\\python -I scripts\\analysis\\wp5_detect.py
"""
from __future__ import annotations

import json
import os
import warnings
from pathlib import Path

import numpy as np
from sklearn.covariance import EmpiricalCovariance, LedoitWolf, MinCovDet
from sklearn.decomposition import PCA

warnings.filterwarnings("ignore")
DATA = Path(os.environ.get("USERPROFILE", Path.home())) / "Documents" / "SignalLab" / "data" / "skab"
TRAIN = 400


def experiments():
    files = []
    for sub in ("valve1", "valve2", "other"):
        files += sorted((DATA / sub).glob("*.csv"), key=lambda p: int(p.stem))
    return files


def load(p: Path):
    a = np.genfromtxt(p, delimiter=";", names=True, dtype=None, encoding="utf-8")
    cols = [c for c in a.dtype.names if c not in ("datetime", "anomaly", "changepoint")]
    X = np.column_stack([np.asarray(a[c], float) for c in cols])
    return X, np.asarray(a["anomaly"], float)


def delay(alarm: np.ndarray, d: int = 5) -> np.ndarray:
    out = np.zeros_like(alarm)
    on = False
    run_hi = run_lo = 0
    for i, v in enumerate(alarm):
        run_hi = run_hi + 1 if v else 0
        run_lo = run_lo + 1 if not v else 0
        if not on and run_hi >= d:
            on = True
        elif on and run_lo >= d:
            on = False
        out[i] = on
    return out


def t2(cov_cls):
    def f(Xtr, Xte):
        mu = Xtr.mean(0)
        sd = Xtr.std(0) + 1e-12
        Z, Zt = (Xtr - mu) / sd, (Xte - mu) / sd
        c = cov_cls().fit(Z)
        return c.mahalanobis(Z), c.mahalanobis(Zt)
    return f


def t2q(Xtr, Xte):
    mu, sd = Xtr.mean(0), Xtr.std(0) + 1e-12
    Z, Zt = (Xtr - mu) / sd, (Xte - mu) / sd
    p = PCA(n_components=0.85).fit(Z)
    def s(A):
        T = p.transform(A)
        t = np.sum(T ** 2 / p.explained_variance_, 1)
        q = np.sum((A - p.inverse_transform(T)) ** 2, 1)
        return t, q
    return s(Z), s(Zt)


def pyod(name):
    def f(Xtr, Xte):
        from pyod.models.copod import COPOD
        from pyod.models.ecod import ECOD
        from pyod.models.iforest import IForest
        from pyod.models.knn import KNN
        from pyod.models.lof import LOF
        m = {"ecod": ECOD(), "copod": COPOD(), "iforest": IForest(random_state=0), "lof": LOF(novelty=True),
             "knn": KNN()}[name]
        mu, sd = Xtr.mean(0), Xtr.std(0) + 1e-12
        m.fit((Xtr - mu) / sd)
        return m.decision_function((Xtr - mu) / sd), m.decision_function((Xte - mu) / sd)
    return f


DETECTORS = {
    "t2_sample_cov (SignalLab)": t2(EmpiricalCovariance),
    "t2_ledoit_wolf": t2(LedoitWolf),
    "t2_mcd_robust": t2(lambda: MinCovDet(random_state=0)),
    "pca_t2_or_q": None,
    "ecod": pyod("ecod"), "copod": pyod("copod"), "iforest": pyod("iforest"), "lof": pyod("lof"), "knn": pyod("knn"),
}


def events(truth, alarm):
    det = miss = fa = 0
    delays = []
    i = 0
    n = len(truth)
    while i < n:
        if truth[i]:
            j = i
            while j < n and truth[j]:
                j += 1
            hit = np.flatnonzero(alarm[i:j])
            if hit.size:
                det += 1
                delays.append(int(hit[0]))
            else:
                miss += 1
            i = j
        else:
            i += 1
    a = alarm.astype(bool) & ~truth.astype(bool)
    fa = int(np.sum(a[1:] & ~a[:-1]) + (1 if a.size and a[0] else 0))
    return det, miss, delays, fa


def main(factor: float = 4 / 3):
    files = experiments()
    tot = {k: np.zeros(4) for k in DETECTORS}
    ev = {k: [0, 0, [], 0] for k in DETECTORS}
    for p in files:
        X, y = load(p)
        Xtr, Xte, yte = X[:TRAIN], X[TRAIN:], y[TRAIN:]
        for name, f in DETECTORS.items():
            if name == "pca_t2_or_q":
                (ttr, qtr), (tte, qte) = t2q(Xtr, Xte)
                a = (tte > factor * np.quantile(ttr, 0.999)) | (qte > factor * np.quantile(qtr, 0.999))
            else:
                s_tr, s_te = f(Xtr, Xte)
                q = np.quantile(s_tr, 0.999)
                # the factor scales a non-negative score; for scores of either sign, scale the
                # margin above the training median instead
                med = np.median(s_tr)
                a = s_te > (factor * q if np.min(s_tr) >= 0 else med + factor * (q - med))
            a = delay(a.astype(float), 5)
            tp = np.sum((a == 1) & (yte == 1)); fp = np.sum((a == 1) & (yte == 0))
            tn = np.sum((a == 0) & (yte == 0)); fn = np.sum((a == 0) & (yte == 1))
            tot[name] += [tp, fp, tn, fn]
            d, m, dl, fa = events(yte, a)
            ev[name][0] += d; ev[name][1] += m; ev[name][2] += dl; ev[name][3] += fa
    res = {}
    for name, (tp, fp, tn, fn) in tot.items():
        d, m, dl, fa = ev[name]
        res[name] = {"f1": round(tp / (tp + (fp + fn) / 2), 3), "far_pct": round(fp / (fp + tn) * 100, 1),
                     "mar_pct": round(fn / (fn + tp) * 100, 1), "anomalies_found": f"{d}/{d + m}",
                     "median_delay_s": float(np.median(dl)) if dl else None, "false_alarm_episodes": fa}
        print(f"factor {factor:.3f} {name:28s} {json.dumps(res[name])}")
    return res


if __name__ == "__main__":
    Path("wp5_detect.json").write_text(json.dumps({"factor_4/3": main(4 / 3), "factor_1": main(1.0)}, indent=1))
