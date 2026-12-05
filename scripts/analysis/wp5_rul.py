"""WP5 (prognosis) of docs/process/ALGORITHM_ANALYSIS_PLAN.md: remaining useful life and health indicators.

1. Fleet of simulated run-to-failure units (exponential degradation, random rate and amplitude,
   multiplicative noise; the setting of Gebraeel et al. and MATLAB's exponentialDegradationModel):
     LS   SignalLab today: least squares on ln(HI - baseline) over a sliding window above the onset
     BAY  Bayesian exponential model: prior on (ln theta, beta) learned from 30 training units,
          conjugate update with every new point, RUL from the posterior (Monte Carlo)
   Metrics on 30 test units: MAE of RUL, alpha-lambda accuracy (alpha = 20 %) at lambda = 50 % and
   75 % of the life after onset, coverage of the 90 % interval, first time with an estimate.
2. NASA IMS test 2 bearing 1: health-indicator metrics (monotonicity, Spearman trend) of the
   indicators SignalLab offers (RMS, kurtosis, crest, BPFO envelope band power).

    .venv\\Scripts\\python -I scripts\\analysis\\wp5_rul.py [--ims D:\\datasets\\ims\\2nd_test]
"""
from __future__ import annotations

import argparse
import json
from pathlib import Path

import numpy as np
from scipy import signal, stats

RNG = np.random.default_rng(11)
BASE, NOISE_SD, THR = 0.1, 0.02, 3.0


def unit(rng):
    onset = rng.integers(150, 300)
    theta = np.exp(rng.normal(np.log(0.05), 0.4))
    beta = rng.normal(1 / 120, 0.002)
    beta = max(beta, 1 / 400)
    T = int(onset + np.log((THR - BASE) / theta) / beta) + 1
    t = np.arange(T, dtype=float)
    hi = BASE + NOISE_SD * rng.normal(size=T)
    deg = theta * np.exp(beta * (t[onset:] - onset)) * np.exp(0.05 * rng.normal(size=T - onset))
    hi[onset:] += deg
    return t, hi, onset, T


def ls_rul(t, hi, k, window=120, min_points=8, onset_sigma=3.0, z=1.645, horizon=1e5):
    base, spread = hi[:100].mean(), hi[:100].std(ddof=1)
    on = base + onset_sigma * spread
    sel = [i for i in range(max(0, k - window + 1), k + 1) if hi[i] > on and hi[i] > base]
    if len(sel) < min_points:
        return None
    x = t[sel]
    y = np.log(hi[sel] - base)
    tm, ym = x.mean(), y.mean()
    sxx = np.sum((x - tm) ** 2)
    r = np.sum((x - tm) * (y - ym)) / sxx
    se = np.sqrt(np.sum((y - ym - r * (x - tm)) ** 2) / (len(sel) - 2) / sxx)
    yf = np.log(THR - base)
    rem = lambda s: horizon if s <= 0 else np.clip(tm + (yf - ym) / s - t[k], 0, horizon)
    return rem(r), rem(r + z * se), rem(r - z * se)


class Bayes:
    """ln(HI - base) = a + b * (t - t_onset) + e, prior N(mu0, S0) on (a, b), e ~ N(0, s2)."""

    def __init__(self, train):
        params, res = [], []
        for t, hi, onset, T in train:
            x = t[onset:] - onset
            y = np.log(np.maximum(hi[onset:] - BASE, 1e-6))
            A = np.c_[np.ones_like(x), x]
            p, *_ = np.linalg.lstsq(A, y, rcond=None)
            params.append(p)
            res.append(np.var(y - A @ p))
        P = np.array(params)
        self.mu0, self.S0 = P.mean(0), np.cov(P.T)
        self.s2 = float(np.mean(res))

    def rul(self, t, hi, k, onset_sigma=3.0, n_mc=400):
        base, spread = hi[:100].mean(), hi[:100].std(ddof=1)
        above = np.flatnonzero(hi[: k + 1] > base + onset_sigma * spread)
        # onset = first of 3 consecutive points above the limit
        on = next((i for i in above if i + 2 <= k and np.all(hi[i:i + 3] > base + onset_sigma * spread)), None)
        if on is None:
            return None
        idx = np.arange(on, k + 1)
        idx = idx[hi[idx] > base]
        x = t[idx] - t[on]
        y = np.log(hi[idx] - base)
        A = np.c_[np.ones_like(x), x]
        Si = np.linalg.inv(self.S0)
        Sn = np.linalg.inv(Si + A.T @ A / self.s2)
        mn = Sn @ (Si @ self.mu0 + A.T @ y / self.s2)
        draws = RNG.multivariate_normal(mn, Sn, size=n_mc)
        yf = np.log(THR - base)
        tf = np.where(draws[:, 1] > 0, (yf - draws[:, 0]) / np.maximum(draws[:, 1], 1e-9), 1e5)
        rem = np.clip(t[on] + tf - t[k], 0, 1e5)
        return float(np.median(rem)), float(np.quantile(rem, 0.05)), float(np.quantile(rem, 0.95))


def fleet():
    train = [unit(RNG) for _ in range(30)]
    test = [unit(RNG) for _ in range(30)]
    bay = Bayes(train)
    out = {}
    for name in ("LS", "BAY"):
        errs, al50, al75, cover, first = [], [], [], [], []
        for t, hi, onset, T in test:
            fail = T - 1
            for k in range(onset, fail, 5):
                r = ls_rul(t, hi, k) if name == "LS" else bay.rul(t, hi, k)
                if r is None:
                    continue
                true = fail - k
                errs.append(abs(r[0] - true))
                cover.append(r[1] <= true <= r[2])
            for lam, acc in ((0.5, al50), (0.75, al75)):
                k = int(onset + lam * (fail - onset))
                r = ls_rul(t, hi, k) if name == "LS" else bay.rul(t, hi, k)
                acc.append(r is not None and abs(r[0] - (fail - k)) <= 0.2 * (fail - k))
            ks = [k for k in range(onset, fail) if (ls_rul(t, hi, k) if name == "LS" else bay.rul(t, hi, k)) is not None]
            first.append((ks[0] - onset) / (fail - onset) if ks else 1.0)
        out[name] = {"mae": round(float(np.mean(errs)), 1), "alpha_lambda_50": round(float(np.mean(al50)), 2),
                     "alpha_lambda_75": round(float(np.mean(al75)), 2), "coverage_90": round(float(np.mean(cover)), 2),
                     "first_estimate_at_life_fraction": round(float(np.mean(first)), 2)}
        print("fleet", name, json.dumps(out[name]))
    return out


def monotonicity(x):
    d = np.diff(x)
    return abs(np.sum(d > 0) - np.sum(d < 0)) / (len(x) - 1)


def ims(folder: Path):
    fs = 20000.0
    sos = signal.butter(4, [2000, 8000], btype="bandpass", fs=fs, output="sos")
    rows = []
    for p in sorted(q for q in folder.iterdir() if q.is_file()):
        x = np.loadtxt(p, usecols=0)[:2048]
        rms = np.sqrt(np.mean(x ** 2))
        e = np.abs(signal.hilbert(signal.sosfilt(sos, x)))
        e -= e.mean()
        w = np.hanning(e.size)
        a = np.abs(np.fft.rfft(e * w)) / w.sum() * 2
        f = np.arange(a.size) * fs / e.size
        rows.append([rms, stats.kurtosis(x), np.max(np.abs(x)) / rms, np.sum(a[(f >= 225) & (f < 245)] ** 2)])
    R = np.array(rows)
    t = np.arange(len(R))
    out = {}
    for j, n in enumerate(("rms", "kurtosis", "crest", "bpfo_band")):
        x = R[:, j]
        sm = np.convolve(x, np.ones(9) / 9, mode="valid")  # light smoothing, as HI metrics usually assume
        out[n] = {"monotonicity_raw": round(float(monotonicity(x)), 3), "monotonicity_smoothed": round(float(monotonicity(sm)), 3),
                  "spearman_trend": round(float(stats.spearmanr(t, x).statistic), 3)}
        print("ims HI", n, json.dumps(out[n]))
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--ims", default=r"D:\datasets\ims\2nd_test")
    ap.add_argument("--cpp", action="store_true", help="also run SignalLab's prognosis.rul on the fleet (needs the Windows build)")
    a = ap.parse_args()
    if a.cpp:
        import tempfile
        rt = str(Path(__file__).resolve().parents[2] / "build" / "windows-release" / "signallab-runtime.exe")
        Path("wp5_rul_cpp.json").write_text(json.dumps(cpp_fleet(rt, Path(tempfile.gettempdir()) / "signallab_wp5_rul"), indent=1))
        return
    res = {"fleet": fleet(), "ims_health_indicators": ims(Path(a.ims))}
    Path("wp5_rul.json").write_text(json.dumps(res, indent=1))



# ---- the C++ block (prognosis.rul) on the same fleet ---------------------------------------

def cpp_fleet(runtime: str, work: Path):
    """Runs signallab-runtime's prognosis.rul (least squares and Bayesian with the fleet prior)
    on the test units and reports the same metrics as fleet()."""
    import subprocess
    rng = np.random.default_rng(11)
    train = [unit(rng) for _ in range(30)]
    test = [unit(rng) for _ in range(30)]
    bay = Bayes(train)
    prior = [float(bay.mu0[0]), float(bay.mu0[1]), float(bay.S0[0, 0]), float(bay.S0[0, 1]), float(bay.S0[1, 1]), float(bay.s2)]
    work.mkdir(parents=True, exist_ok=True)
    out = {}
    for method in ("least_squares", "bayesian"):
        early, late, cover = [], [], []
        for u, (t, hi, onset, T) in enumerate(test):
            fail = T - 1
            (work / "t.csv").write_text("hi\n" + "\n".join(f"{v:.17g}" for v in hi) + "\n")
            params = {"failure_threshold": THR, "window_s": 120, "min_points": 8, "onset_sigma": 3.0, "horizon_s": 1e5,
                      "confidence": 0.9, "method": method}
            if method == "bayesian":
                params["prior"] = prior
            pipe = {"format": "signallab.pipeline/1", "name": "rul", "blocks": [
                {"id": "src", "type": "source.table", "params": {"path": "t.csv", "frame_interval_s": 1.0}},
                {"id": "r", "type": "prognosis.rul", "params": params, "inputs": {"in": "src.out"}}]}
            (work / "p.json").write_text(json.dumps(pipe))
            subprocess.run([runtime, "run", "p.json", "--fit", "100", "--out", "out", "--trace", "tr.jsonl"], cwd=work,
                           check=True, capture_output=True)
            rows = [json.loads(l)["v"]["r.out"] for l in (work / "tr.jsonl").read_text().splitlines()[1:]]
            for k in range(onset, fail, 5):
                rul, lo, hi_ = rows[k][0], rows[k][1], rows[k][2]
                if rul >= 1e5:
                    continue
                true = fail - k
                frac = (k - onset) / (fail - onset)
                (early if frac < 0.3 else late).append(abs(rul - true) / (fail - onset))
                cover.append(lo <= true <= hi_)
        out[method] = {"median_err_first30": round(float(np.median(early)), 3), "p90_err_first30": round(float(np.percentile(early, 90)), 2),
                       "median_err_after30": round(float(np.median(late)), 3), "coverage_90": round(float(np.mean(cover)), 2)}
        print("C++", method, json.dumps(out[method]))
    return out


if __name__ == "__main__":
    main()
