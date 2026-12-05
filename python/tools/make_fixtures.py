"""Generate golden vectors for C++ parity tests from the Python reference.

Usage (from the repository root):
    .venv/Scripts/python python/tools/make_fixtures.py

Writes tests/fixtures/dsp_cases.json. Every case is deterministic (fixed seeds).
"""

from __future__ import annotations

import json
import platform
import sys
from pathlib import Path

import numpy as np
import scipy
from scipy import signal

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "python"))

from signallab_ref import CONTRACT_VERSION, FEATURE_NAMES, process_frame  # noqa: E402


def cases():
    yield "impulse_fir5", 1000.0, signal.firwin(5, 0.3), np.eye(1, 256)[0]

    yield "dc_constant", 1000.0, [1.0], np.full(256, 2.0)

    n, fs = 1024, 12000.0
    t = np.arange(n) / fs
    yield (
        "bin_centred_sine_lowpass",
        fs,
        signal.firwin(31, 2000.0, fs=fs),
        3.0 * np.sin(2 * np.pi * (37 * fs / n) * t),
    )

    yield "nyquist_alternating", 1000.0, [1.0], np.tile([1.0, -1.0], 128)

    yield "zero_frame", 100.0, [0.5, 0.5], np.zeros(128)

    rng = np.random.default_rng(42)
    n, fs = 2048, 12000.0
    t = np.arange(n) / fs
    x = (
        0.8 * np.sin(2 * np.pi * 157.0 * t)
        + 0.3 * np.sin(2 * np.pi * 3000.0 * t + 0.4)
        + 0.1 * rng.standard_normal(n)
    )
    yield "tones_noise_bandpass", fs, signal.firwin(63, [500.0, 4000.0], pass_zero=False, fs=fs), x

    # Bearing-like: periodic decaying resonance bursts on noise (high kurtosis).
    rng = np.random.default_rng(7)
    n, fs = 4096, 12000.0
    t = np.arange(n) / fs
    x = 0.05 * rng.standard_normal(n)
    period = int(fs / 107.0)  # ~107 Hz fault rate
    burst_t = np.arange(120) / fs
    burst = np.exp(-burst_t * 900.0) * np.sin(2 * np.pi * 3100.0 * burst_t)
    for start in range(10, n - burst.size, period):
        x[start : start + burst.size] += burst
    yield "bearing_bursts_highpass", fs, signal.firwin(101, 1000.0, pass_zero=False, fs=fs), x

    rng = np.random.default_rng(3)
    yield "min_frame_long_fir", 500.0, rng.standard_normal(80) / 10.0, rng.standard_normal(64)


def main() -> None:
    out_cases = []
    for name, fs, b, x in cases():
        r = process_frame(x, b, fs)
        out_cases.append(
            {
                "name": name,
                "fs": float(fs),
                "fir": [float(v) for v in np.asarray(b, dtype=np.float64)],
                "x": [float(v) for v in np.asarray(x, dtype=np.float64)],
                "expected": {
                    "fir": r.fir.tolist(),
                    "windowed": r.windowed.tolist(),
                    "fft_re": r.fft.real.tolist(),
                    "fft_im": r.fft.imag.tolist(),
                    "amplitude": r.amplitude.tolist(),
                    "features": r.features.tolist(),
                },
            }
        )

    doc = {
        "contract_version": CONTRACT_VERSION,
        "feature_names": list(FEATURE_NAMES),
        "generator": {
            "script": "python/tools/make_fixtures.py",
            "python": platform.python_version(),
            "numpy": np.__version__,
            "scipy": scipy.__version__,
        },
        "cases": out_cases,
    }
    path = ROOT / "tests" / "fixtures" / "dsp_cases.json"
    path.parent.mkdir(parents=True, exist_ok=True)
    # repr-based float formatting round-trips float64 exactly.
    path.write_text(json.dumps(doc, separators=(",", ":")) + "\n", encoding="utf-8")
    print(f"wrote {path} ({len(out_cases)} cases, {path.stat().st_size} bytes)")


if __name__ == "__main__":
    main()
