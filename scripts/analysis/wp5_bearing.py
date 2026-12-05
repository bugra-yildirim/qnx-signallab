"""WP5 (bearings) of docs/process/ALGORITHM_ANALYSIS_PLAN.md: envelope methods on real bearing data.

Compares, on CWRU (12 kHz drive end, 0 hp) and NASA IMS test 2 bearing 1:
  M0  SignalLab today: Butterworth band-pass (fixed band) -> |Hilbert| -> amplitude spectrum
  M1  squared envelope spectrum (SES) of the same fixed band
  M2  SES of the band chosen automatically by spectral kurtosis (STFT kurtogram)
  M3  cepstrum pre-whitening (CPW) of the full band -> SES
and one frame against averaging several frames (Welch-style) for the same method.

Indicator: fault SNR in dB = energy of the first three harmonics of the defect frequency
(+-1.5 %) over the median level of the envelope spectrum between 0.3 and 4 x the defect
frequency. For IMS, also the first snapshot whose indicator exceeds healthy mean + 3 sigma
(healthy = first 200 snapshots) for 3 snapshots in a row.

    .venv\\Scripts\\python -I scripts\\analysis\\wp5_bearing.py [--cwru D:\\datasets\\cwru] [--ims D:\\datasets\\ims\\2nd_test]
"""
from __future__ import annotations

import argparse
import json
from pathlib import Path

import numpy as np
import scipy.io
from scipy import signal


# --- envelope methods ---------------------------------------------------------------------

def bandpass(x, fs, lo, hi, order=4):
    hi = min(hi, 0.45 * fs)
    sos = signal.butter(order, [lo, hi], btype="bandpass", fs=fs, output="sos")
    return signal.sosfilt(sos, x)


def env_spectrum(y, squared: bool):
    e = np.abs(signal.hilbert(y))
    if squared:
        e = e ** 2
    e = e - e.mean()
    w = signal.get_window("hann", e.size)
    a = np.abs(np.fft.rfft(e * w)) / w.sum()
    a[1:] *= 2
    return a


def kurtogram_band(x, fs, f_min):
    """Band of maximum spectral kurtosis over STFT window lengths 2^4..2^9 (Antoni 2006)."""
    best = (-np.inf, None)
    for nw in (16, 32, 64, 128, 256, 512):
        if nw * 4 > x.size:
            continue
        f, _, Z = signal.stft(x, fs=fs, window="hann", nperseg=nw, noverlap=3 * nw // 4)
        p2 = np.mean(np.abs(Z) ** 2, axis=1)
        p4 = np.mean(np.abs(Z) ** 4, axis=1)
        sk = p4 / np.maximum(p2 ** 2, 1e-300) - 2
        ok = (f > f_min) & (f < 0.45 * fs)
        if not np.any(ok):
            continue
        k = np.argmax(np.where(ok, sk, -np.inf))
        if sk[k] > best[0]:
            bw = fs / nw
            best = (sk[k], (max(f[k] - bw, f_min), min(f[k] + bw, 0.45 * fs)))
    return best[1]


def cpw(x):
    X = np.fft.fft(x)
    return np.real(np.fft.ifft(X / np.maximum(np.abs(X), 1e-12)))


def method_spectrum(x, fs, method, band, fd):
    if method == "M0":
        return env_spectrum(bandpass(x, fs, *band), squared=False)
    if method == "M1":
        return env_spectrum(bandpass(x, fs, *band), squared=True)
    if method == "M2":
        b = kurtogram_band(x, fs, f_min=max(10 * fd, 200)) or band
        return env_spectrum(bandpass(x, fs, *b), squared=True)
    if method == "M3":
        return env_spectrum(bandpass(cpw(x), fs, 0.02 * fs, 0.45 * fs), squared=True)
    raise ValueError(method)


def fault_snr_db(a, fs, n, fd):
    f = np.arange(a.size) * fs / n
    sig = 0.0
    for k in (1, 2, 3):
        m = np.abs(f - k * fd) <= max(0.015 * k * fd, 1.5 * fs / n)
        sig += np.sum(a[m] ** 2)
    ref = (f > 0.3 * fd) & (f < 4 * fd)
    noise = np.median(a[ref] ** 2) * max(1, np.count_nonzero(np.abs(f - fd) <= max(0.015 * fd, 1.5 * fs / n))) * 3
    return 10 * np.log10(sig / max(noise, 1e-300))


def averaged(x, fs, method, band, fd, nseg):
    seg = x.size // nseg
    acc = None
    for i in range(nseg):
        a = method_spectrum(x[i * seg:(i + 1) * seg], fs, method, band, fd)
        acc = a ** 2 if acc is None else acc + a ** 2
    return np.sqrt(acc / nseg), seg


# --- CWRU --------------------------------------------------------------------------------

CWRU = {"97": ("normal", None), "105": ("inner 0.007", "BPFI"), "209": ("inner 0.021", "BPFI"),
        "118": ("ball 0.007", "BSF2"), "222": ("ball 0.021", "BSF2"),
        "130": ("outer 0.007", "BPFO"), "234": ("outer 0.021", "BPFO")}
RATIO = {"BPFI": 5.4152, "BPFO": 3.5848, "BSF2": 2 * 2.3335}


def run_cwru(folder: Path) -> dict:
    fs = 12000.0
    out = {}
    for fid, (label, kind) in CWRU.items():
        m = scipy.io.loadmat(folder / f"{fid}.mat")
        de = [k for k in m if k.endswith("DE_time")][0]
        x = m[de].ravel()[:120000]
        rpm = float(np.ravel([m[k] for k in m if k.endswith("RPM")][0])[0]) if any(k.endswith("RPM") for k in m) else 1797
        fr = rpm / 60
        row = {"label": label}
        kinds = [kind] if kind else ["BPFI", "BPFO", "BSF2"]
        for kd in kinds:
            fd = RATIO[kd] * fr
            band = (2000.0, 5000.0)  # a typical hand-chosen resonance band for this rig
            for meth in ("M0", "M1", "M2", "M3"):
                n = 8192
                a1 = method_spectrum(x[:n], fs, meth, band, fd)
                aa, seg = averaged(x[:8 * n], fs, meth, band, fd, 8)
                row[f"{kd}_{meth}_1frame_db"] = round(float(fault_snr_db(a1, fs, n, fd)), 1)
                row[f"{kd}_{meth}_avg8_db"] = round(float(fault_snr_db(aa, fs, seg, fd)), 1)
        if kind:
            row["kurtogram_band_hz"] = [round(v) for v in kurtogram_band(x[:8192], fs, max(10 * RATIO[kind] * fr, 200))]
        out[fid] = row
        print("CWRU", fid, json.dumps(row))
    return out


# --- IMS ---------------------------------------------------------------------------------

def run_ims(folder: Path, excerpt: int) -> dict:
    fs, fd = 20000.0, 236.4
    files = sorted(p for p in folder.iterdir() if p.is_file())
    series = {m: [] for m in ("M0", "M1", "M2", "M3")}
    for p in files:
        x = np.loadtxt(p, usecols=0)[:excerpt]
        for meth in series:
            a = method_spectrum(x, fs, meth, (2000.0, 8000.0), fd)
            series[meth].append(fault_snr_db(a, fs, x.size, fd))
    res = {"files": len(files), "excerpt": excerpt}
    for meth, s in series.items():
        s = np.array(s)
        h = s[:200]
        thr = h.mean() + 3 * h.std()
        above = s > thr
        first = next((i for i in range(200, len(s) - 2) if above[i] and above[i + 1] and above[i + 2]), None)
        false = int(np.sum(above[:200]))
        res[meth] = {"healthy_mean_db": round(float(h.mean()), 2), "healthy_std_db": round(float(h.std()), 2),
                     "late_mean_db": round(float(s[-50:].mean()), 2),
                     "first_alarm_index": first,
                     "lead_time_h": None if first is None else round((len(s) - 1 - first) * 10 / 60, 1),
                     "healthy_exceedances": false}
        print("IMS", excerpt, meth, json.dumps(res[meth]))
    return res


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--cwru", default=r"D:\datasets\cwru")
    ap.add_argument("--ims", default=r"D:\datasets\ims\2nd_test")
    ap.add_argument("--out", default="wp5_bearing.json")
    a = ap.parse_args()
    res = {"cwru": run_cwru(Path(a.cwru)),
           "ims_2048": run_ims(Path(a.ims), 2048),
           "ims_20480": run_ims(Path(a.ims), 20480)}
    Path(a.out).write_text(json.dumps(res, indent=1))


if __name__ == "__main__":
    main()
