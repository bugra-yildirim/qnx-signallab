"""WP2 of docs/process/ALGORITHM_ANALYSIS_PLAN.md: SignalLab blocks against reference implementations.

Each case writes an input file, runs a small pipeline with `signallab-runtime run --trace`, and
compares every step with NumPy / SciPy computed here. Prints one line per case and writes
wp2_results.json next to the work folder.

    .venv\\Scripts\\python -I scripts\\analysis\\wp2_correctness.py [--runtime PATH] [--work DIR]
"""
from __future__ import annotations

import argparse
import json
import subprocess
import tempfile
from pathlib import Path

import numpy as np
from scipy import signal

ROOT = Path(__file__).resolve().parents[2]
FS = 3200.0
N = 1024


class Runner:
    def __init__(self, exe: Path, work: Path):
        self.exe, self.work = exe, work

    def run(self, name: str, blocks: list, fit: int = 0) -> tuple[dict, dict]:
        d = self.work / name
        d.mkdir(parents=True, exist_ok=True)
        p = d / "p.json"
        p.write_text(json.dumps({"format": "signallab.pipeline/1", "name": name, "blocks": blocks}))
        args = [str(self.exe), "run", str(p), "--out", str(d / "out"), "--trace", str(d / "trace.jsonl")]
        if fit:
            args += ["--fit", str(fit)]
        r = subprocess.run(args, cwd=d, capture_output=True, text=True)
        if r.returncode != 0:
            raise RuntimeError(f"{name}: {r.stderr.strip() or r.stdout.strip()}")
        lines = (d / "trace.jsonl").read_text().splitlines()
        trace: dict[str, list] = {}
        for line in lines[1:]:
            for ref, v in json.loads(line)["v"].items():
                trace.setdefault(ref, []).append(v)
        summary = json.loads((d / "out" / "summary.json").read_text())
        return trace, summary


def write_signal(path: Path, x: np.ndarray, fs: float = FS) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(f"# fs={fs:g}\nx\n" + "\n".join(f"{v:.17g}" for v in x) + "\n")


def write_table(path: Path, cols: dict) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    names = list(cols)
    rows = zip(*[cols[k] for k in names])
    path.write_text(",".join(names) + "\n" + "\n".join(",".join(f"{v:.17g}" for v in r) for r in rows) + "\n")


def rel_err(a, b) -> float:
    a, b = np.asarray(a, float), np.asarray(b, float)
    scale = max(np.max(np.abs(b)), 1e-300)
    return float(np.max(np.abs(a - b)) / scale)


def amp_spectrum(frame: np.ndarray, w: np.ndarray) -> np.ndarray:
    a = np.abs(np.fft.rfft(frame * w)) / w.sum()
    a[1:-1] *= 2
    return a


def test_signal(seed: int, n_frames: int) -> np.ndarray:
    rng = np.random.default_rng(seed)
    t = np.arange(n_frames * N) / FS
    x = 0.8 * np.sin(2 * np.pi * 41.7 * t) + 0.05 * rng.normal(size=t.size)
    # bearing-like impulses at 147 Hz exciting 1.2 kHz
    imp = np.zeros_like(t)
    imp[(np.arange(0, t[-1], 1 / 147.0) * FS).astype(int)] = 1.0
    ring = np.exp(-np.arange(64) / FS / 0.002) * np.sin(2 * np.pi * 1200 * np.arange(64) / FS)
    return x + 0.6 * np.convolve(imp, ring)[: t.size]


# --- cases -------------------------------------------------------------------------------

def case_time_features(r: Runner) -> dict:
    x = test_signal(1, 8)
    write_signal(r.work / "time" / "x.csv", x)
    tr, _ = r.run("time", [
        {"id": "s", "type": "source.recording", "params": {"path": "x.csv", "frame_size": N}},
        {"id": "f", "type": "features.time", "inputs": {"in": "s.out"}},
    ])
    got = np.array(tr["f.out"])
    ref = []
    for k in range(got.shape[0]):
        fr = x[k * N:(k + 1) * N]
        rms = np.sqrt(np.mean(fr ** 2))
        peak = np.max(np.abs(fr))
        from scipy.stats import kurtosis
        ref.append([rms, peak, peak / rms, kurtosis(fr, fisher=True, bias=True), np.std(fr)])
    return {"max_rel_err": rel_err(got, np.array(ref)), "tol": 1e-12}


def case_spectrum_band(r: Runner) -> dict:
    x = test_signal(2, 8)
    write_signal(r.work / "band" / "x.csv", x)
    bands = [30, 60, 60, 120, 900, 1500]
    tr, _ = r.run("band", [
        {"id": "s", "type": "source.recording", "params": {"path": "x.csv", "frame_size": N}},
        {"id": "sp", "type": "analysis.spectrum", "inputs": {"in": "s.out"}},
        {"id": "b", "type": "features.band", "params": {"bands_hz": bands}, "inputs": {"in": "sp.out"}},
    ])
    w = signal.get_window("hann", N, fftbins=True)
    enbw = N * np.sum(w ** 2) / np.sum(w) ** 2
    spec_ref, band_ref = [], []
    df = FS / N
    for k in range(len(tr["sp.out"])):
        a = amp_spectrum(x[k * N:(k + 1) * N], w)
        spec_ref.append(a)
        row = []
        for lo, hi in zip(bands[::2], bands[1::2]):
            k0, k1 = int(np.ceil(lo / df - 1e-9)), int(np.ceil(hi / df - 1e-9))
            row.append(np.sum(a[k0:k1] ** 2 / 2) / enbw)
        band_ref.append(row)
    # sanity of the definition: a sine of amplitude A in a band reads A^2/2 (Welch-style check)
    return {"spectrum_max_rel_err": rel_err(tr["sp.out"], spec_ref),
            "band_max_rel_err": rel_err(tr["b.out"], band_ref), "tol": 1e-12}


def case_envelope(r: Runner) -> dict:
    x = test_signal(3, 8)
    write_signal(r.work / "env" / "x.csv", x)
    tr, _ = r.run("env", [
        {"id": "s", "type": "source.recording", "params": {"path": "x.csv", "frame_size": N}},
        {"id": "e", "type": "analysis.envelope", "params": {"band_low_hz": 800, "band_high_hz": 1500, "order": 4},
         "inputs": {"in": "s.out"}},
    ])
    sos = signal.butter(4, [800, 1500], btype="bandpass", fs=FS, output="sos")
    y = signal.sosfilt(sos, x)  # continuous state across frames, as the block keeps its state
    w = signal.get_window("hann", N, fftbins=True)
    ref = []
    for k in range(len(tr["e.spectrum"])):
        env = np.abs(signal.hilbert(y[k * N:(k + 1) * N]))
        ref.append(amp_spectrum(env - env.mean(), w))
    got = np.array(tr["e.spectrum"])
    # the defect line: does the envelope spectrum peak at 147 Hz (and how strongly)?
    f = np.arange(N // 2 + 1) * FS / N
    band = (f > 20) & (f < 400)
    peak_hz = f[band][np.argmax(got[-1][band])]
    return {"max_rel_err": rel_err(got, ref), "tol": 1e-9, "envelope_peak_hz": float(peak_hz)}


def case_order(r: Runner) -> dict:
    # A 1x tone that is NOT bin-centred, at several speeds; the block must read its amplitude.
    out = {}
    for rpm in (1500.0, 2511.3, 2987.0):
        f1 = rpm / 60
        t = np.arange(8 * N) / FS
        x = 1.0 * np.sin(2 * np.pi * f1 * t) + 0.3 * np.sin(2 * np.pi * 2 * f1 * t + 0.4)
        name = f"order_{int(rpm)}"
        write_signal(r.work / name / "x.csv", x)
        tr, _ = r.run(name, [
            {"id": "s", "type": "source.recording", "params": {"path": "x.csv", "frame_size": N}},
            {"id": "rpm", "type": "source.constant", "params": {"value": rpm}},
            {"id": "sp", "type": "analysis.spectrum", "inputs": {"in": "s.out"}},
            {"id": "o", "type": "features.order", "params": {"orders": [1, 2]},
             "inputs": {"spectrum": "sp.out", "rpm": "rpm.out"}},
        ])
        got = np.array(tr["o.out"][-1])
        out[str(rpm)] = {"amp_1x": float(got[0]), "amp_2x": float(got[1]),
                         "err_1x": float(abs(got[0] - 1.0)), "err_2x": float(abs(got[1] - 0.3) / 0.3)}
    out["worst_rel_err"] = max(max(v["err_1x"], v["err_2x"]) for v in out.values() if isinstance(v, dict))
    return out


def case_order_speed_change(r: Runner) -> dict:
    # Speed ramps 1500 -> 1800 rpm within each frame (run-up): spectrum-based orders smear.
    t = np.arange(8 * N) / FS
    rpm_t = 1500 + 300 * (t % (N / FS)) / (N / FS)
    phase = 2 * np.pi * np.cumsum(rpm_t / 60) / FS
    x = np.sin(phase)
    write_signal(r.work / "ramp" / "x.csv", x)
    tr, _ = r.run("ramp", [
        {"id": "s", "type": "source.recording", "params": {"path": "x.csv", "frame_size": N}},
        {"id": "rpm", "type": "source.constant", "params": {"value": 1650.0}},
        {"id": "sp", "type": "analysis.spectrum", "inputs": {"in": "s.out"}},
        {"id": "o", "type": "features.order", "params": {"orders": [1], "search_width": 0.1},
         "inputs": {"spectrum": "sp.out", "rpm": "rpm.out"}},
    ])
    a = float(tr["o.out"][-1][0])
    # angle-domain reference: resample to constant angle, then the 1x amplitude is exactly 1
    return {"amp_1x_spectrum_method": a, "true_amp": 1.0, "rel_err": abs(a - 1.0)}


def case_zscore_cancellation(r: Runner) -> dict:
    rng = np.random.default_rng(5)
    a = 1e4 + 1e-3 * rng.normal(size=300)
    b = rng.normal(size=300)
    write_table(r.work / "z" / "t.csv", {"a": a, "b": b})
    tr, s = r.run("z", [
        {"id": "src", "type": "source.table", "params": {"path": "t.csv"}},
        {"id": "z", "type": "detect.zscore", "params": {"feature": "a"}, "inputs": {"in": "src.out"}},
        {"id": "ew", "type": "detect.ewma", "params": {"feature": "a"}, "inputs": {"in": "src.out"}},
        {"id": "cu", "type": "detect.cusum", "params": {"feature": "a"}, "inputs": {"in": "src.out"}},
    ], fit=200)
    std_ref = np.std(a[:200], ddof=1)
    z = s["learned"]["z"]
    ew = s["learned"]["ew"]
    res = {"zscore_std_rel_err": abs(z["std"][0] - std_ref) / std_ref,
           "ewma_std_rel_err": abs(ew["std"] - std_ref) / std_ref,
           "cusum_std_rel_err": abs(s["learned"]["cu"]["std"] - std_ref) / std_ref}
    # an even larger offset (e.g. absolute temperature in mK, counters): 1e8 +- 1e-3
    a2 = 1e8 + 1e-3 * rng.normal(size=300)
    write_table(r.work / "z2" / "t.csv", {"a": a2, "b": b})
    _, s2 = r.run("z2", [
        {"id": "src", "type": "source.table", "params": {"path": "t.csv"}},
        {"id": "z", "type": "detect.zscore", "params": {"feature": "a"}, "inputs": {"in": "src.out"}},
    ], fit=200)
    ref2 = np.std(a2[:200], ddof=1)
    res["zscore_std_rel_err_offset_1e8"] = abs(s2["learned"]["z"]["std"][0] - ref2) / ref2
    res["zscore_learned_std_offset_1e8"] = s2["learned"]["z"]["std"][0]
    res["numpy_std_offset_1e8"] = float(ref2)
    return res


def case_mahalanobis(r: Runner) -> dict:
    rng = np.random.default_rng(6)
    C = np.array([[1.0, 0.8, 0.1], [0.8, 1.0, 0.2], [0.1, 0.2, 0.5]])
    X = rng.multivariate_normal([5, -3, 100], C, size=400)
    write_table(r.work / "m" / "t.csv", {"a": X[:, 0], "b": X[:, 1], "c": X[:, 2]})
    reg = 0.01
    tr, s = r.run("m", [
        {"id": "src", "type": "source.table", "params": {"path": "t.csv"}},
        {"id": "m", "type": "detect.mahalanobis", "params": {"regularization": reg}, "inputs": {"in": "src.out"}},
    ], fit=200)
    Xf = X[:200]
    mu = Xf.mean(0)
    S = np.cov(Xf, rowvar=False)
    Sr = S + reg * np.diag(np.diag(S))
    d = X - mu
    ref = np.sqrt(np.einsum("ij,jk,ik->i", d, np.linalg.inv(Sr), d))
    got = np.array(tr["m.score"])[:, 0]
    # robust alternative on a contaminated baseline: 5 % outliers in the healthy data
    return {"max_rel_err": rel_err(got, ref), "tol": 1e-9}


def case_limit_quantile(r: Runner) -> dict:
    rng = np.random.default_rng(7)
    v = rng.gamma(2.0, 1.0, size=500)
    write_table(r.work / "q" / "t.csv", {"v": v})
    _, s = r.run("q", [
        {"id": "src", "type": "source.table", "params": {"path": "t.csv"}},
        {"id": "l", "type": "detect.limit", "params": {"quantile": 0.99, "factor": 1.0}, "inputs": {"in": "src.out"}},
    ], fit=300)
    ref = np.quantile(v[:300], 0.99)
    return {"rel_err": abs(s["learned"]["l"]["limit"] - ref) / ref, "tol": 1e-12}


def case_ewma_cusum(r: Runner) -> dict:
    rng = np.random.default_rng(8)
    v = np.r_[rng.normal(size=200), rng.normal(0.7, 1, size=200)]
    write_table(r.work / "c" / "t.csv", {"v": v})
    tr, s = r.run("c", [
        {"id": "src", "type": "source.table", "params": {"path": "t.csv"}},
        {"id": "ew", "type": "detect.ewma", "params": {"lambda": 0.2}, "inputs": {"in": "src.out"}},
        {"id": "cu", "type": "detect.cusum", "params": {"k": 0.5, "h": 5}, "inputs": {"in": "src.out"}},
    ], fit=200)
    m, sd = np.mean(v[:200]), np.std(v[:200], ddof=1)
    z = 0.0
    hi = lo = 0.0
    ew_ref, cu_ref = [], []
    for x in (v - m) / sd:
        z = 0.2 * x + 0.8 * z
        ew_ref.append(abs(z) / np.sqrt(0.2 / 1.8))
        hi, lo = max(0, hi + x - 0.5), max(0, lo - x - 0.5)
        cu_ref.append(max(hi, lo))
    ew = np.array(tr["ew.score"])[:, 0]
    cu = np.array(tr["cu.score"])[:, 0]
    first_alarm = int(np.argmax(cu > 5)) if np.any(cu > 5) else -1
    return {"ewma_max_rel_err": rel_err(ew, ew_ref), "cusum_max_rel_err": rel_err(cu, cu_ref),
            "cusum_detection_delay_steps": first_alarm - 200, "tol": 1e-9}


def case_rul(r: Runner) -> dict:
    # Exponential degradation with noise, 1 step per second; RUL truth is known.
    rng = np.random.default_rng(9)
    T = 600
    t = np.arange(T, dtype=float)
    base = 0.1
    hi = base + 0.02 * rng.normal(size=T)
    onset = 200
    hi[onset:] += 0.05 * np.exp((t[onset:] - onset) / 120.0)
    hi[onset:] *= np.exp(0.03 * rng.normal(size=T - onset))
    thr = 3.0
    fail = onset + 120.0 * np.log((thr - base) / 0.05)
    write_table(r.work / "rul" / "t.csv", {"hi": hi})
    tr, s = r.run("rul", [
        {"id": "src", "type": "source.table", "params": {"path": "t.csv", "frame_interval_s": 1.0}},
        {"id": "r", "type": "prognosis.rul", "params": {"failure_threshold": thr, "window_s": 120, "min_points": 8},
         "inputs": {"in": "src.out"}},
    ], fit=150)
    out = np.array(tr["r.out"])
    rul = out[:, 0]
    true = np.clip(fail - t, 0, None)
    idx = [k for k in range(300, min(T, int(fail))) if rul[k] < 86400]
    err = np.abs(rul[idx] - true[idx])
    # alpha-lambda accuracy (alpha 0.2) over the second half of life after onset
    half = [k for k in idx if k >= onset + (fail - onset) / 2]
    within = np.mean([abs(rul[k] - true[k]) <= 0.2 * true[k] for k in half]) if half else float("nan")
    cover = np.mean([(out[k, 1] <= true[k] <= out[k, 2]) for k in idx]) if idx else float("nan")
    return {"fail_s": float(fail), "mae_s": float(err.mean()) if idx else None,
            "alpha_lambda_0.2_share": float(within), "band_coverage_at_90pct": float(cover)}


CASES = [case_time_features, case_spectrum_band, case_envelope, case_order, case_order_speed_change,
         case_zscore_cancellation, case_mahalanobis, case_limit_quantile, case_ewma_cusum, case_rul]


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--runtime", default=str(ROOT / "build" / "windows-release" / "signallab-runtime.exe"))
    ap.add_argument("--work", default=str(Path(tempfile.gettempdir()) / "signallab_wp2"))
    a = ap.parse_args()
    work = Path(a.work)
    work.mkdir(parents=True, exist_ok=True)
    r = Runner(Path(a.runtime), work)
    results = {}
    for c in CASES:
        name = c.__name__[5:]
        try:
            results[name] = c(r)
        except Exception as e:  # report and continue
            results[name] = {"error": str(e)}
        print(name, json.dumps(results[name], default=float))
    (work / "wp2_results.json").write_text(json.dumps(results, indent=2, default=float))


if __name__ == "__main__":
    main()
