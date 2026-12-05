"""Golden vectors for filter design parity (SciPy is the reference).

Usage (from the repository root):
    .venv/Scripts/python python/tools/make_filter_fixtures.py

Writes tests/fixtures/filter_cases.json:
  - Butterworth: scipy.signal.butter(output="sos") + sosfilt output + |H(f)| at test frequencies
  - FIR window method: scipy.signal.firwin(window="hamming") taps + lfilter output
"""

from __future__ import annotations

import json
import platform
from pathlib import Path

import numpy as np
import scipy
from scipy import signal

ROOT = Path(__file__).resolve().parents[2]


def test_signal(fs: float, n: int, seed: int) -> np.ndarray:
    rng = np.random.default_rng(seed)
    t = np.arange(n) / fs
    return (
        np.sin(2 * np.pi * 41.7 * t)
        + 0.5 * np.sin(2 * np.pi * 147.0 * t + 0.3)
        + 0.3 * np.sin(2 * np.pi * 1200.0 * t + 1.1)
        + 0.2 * rng.standard_normal(n)
    )


def butter_cases():
    yield "lp4_200", "lowpass", 4, 200.0, 0.0, 3200.0
    yield "lp1_500", "lowpass", 1, 500.0, 0.0, 3200.0
    yield "lp7_300", "lowpass", 7, 300.0, 0.0, 3200.0
    yield "hp4_100", "highpass", 4, 100.0, 0.0, 3200.0
    yield "hp3_20", "highpass", 3, 20.0, 0.0, 3200.0
    yield "bp4_20_400", "bandpass", 4, 20.0, 400.0, 3200.0
    yield "bp3_900_1500", "bandpass", 3, 900.0, 1500.0, 3200.0
    yield "bp8_100_200", "bandpass", 8, 100.0, 200.0, 12000.0


def fir_cases():
    yield "lp63_200", "lowpass", 63, 200.0, 0.0, 3200.0
    yield "hp101_500", "highpass", 101, 500.0, 0.0, 3200.0
    yield "bp81_20_400", "bandpass", 81, 20.0, 400.0, 3200.0
    yield "lp8_1000", "lowpass", 8, 1000.0, 0.0, 3200.0


def main() -> None:
    n = 2048
    freqs = [0.0, 10.0, 41.7, 100.0, 147.0, 200.0, 400.0, 1000.0, 1200.0, 1599.0]
    butter = []
    for i, (name, kind, order, f1, f2, fs) in enumerate(butter_cases()):
        wn = [f1, f2] if kind == "bandpass" else f1
        sos = signal.butter(order, wn, btype=kind, output="sos", fs=fs)
        x = test_signal(fs, n, seed=100 + i)
        y = signal.sosfilt(sos, x)
        f_eval = [f for f in freqs if f < fs / 2]
        _, h = signal.sosfreqz(sos, worN=np.array(f_eval), fs=fs)
        butter.append(
            {
                "name": name, "kind": kind, "order": order, "f_low": f1, "f_high": f2, "fs": fs,
                "x": x.tolist(), "y": y.tolist(),
                "freqs": f_eval, "mag": np.abs(h).tolist(),
            }
        )

    fir = []
    for i, (name, kind, taps, f1, f2, fs) in enumerate(fir_cases()):
        cutoff = [f1, f2] if kind == "bandpass" else f1
        pass_zero = {"lowpass": True, "highpass": False, "bandpass": False}[kind]
        h = signal.firwin(taps, cutoff, window="hamming", pass_zero=pass_zero, scale=True, fs=fs)
        x = test_signal(fs, n, seed=200 + i)
        y = signal.lfilter(h, [1.0], x)
        fir.append(
            {
                "name": name, "kind": kind, "taps": taps, "f_low": f1, "f_high": f2, "fs": fs,
                "h": h.tolist(), "x": x.tolist(), "y": y.tolist(),
            }
        )

    doc = {
        "generator": {
            "script": "python/tools/make_filter_fixtures.py",
            "python": platform.python_version(),
            "numpy": np.__version__,
            "scipy": scipy.__version__,
        },
        "butterworth": butter,
        "fir": fir,
    }
    path = ROOT / "tests" / "fixtures" / "filter_cases.json"
    path.write_text(json.dumps(doc, separators=(",", ":")) + "\n", encoding="utf-8")
    print(f"wrote {path} ({len(butter)} Butterworth, {len(fir)} FIR cases, {path.stat().st_size} bytes)")


if __name__ == "__main__":
    main()
