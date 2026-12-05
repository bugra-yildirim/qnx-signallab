"""Reference implementation of DSP contract v1 using NumPy/SciPy.

Written from docs/DSP_CONTRACT.md, deliberately with library routines (lfilter,
get_window, numpy.fft, scipy.stats) rather than a port of the C++ code, so that a
mistake in one implementation is not silently repeated in the other.
"""

from __future__ import annotations

from dataclasses import dataclass

import numpy as np
from scipy import signal, stats

CONTRACT_VERSION = 1
MIN_FRAME = 64
MAX_FRAME = 65536
MAX_FIR_TAPS = 4096
DOMINANT_TIE_RTOL = 1e-12

FEATURE_NAMES = (
    "mean",
    "rms",
    "std",
    "abs_peak",
    "crest_factor",
    "kurtosis",
    "dominant_frequency_hz",
)


class ContractError(ValueError):
    """Input rejected by the DSP contract."""


@dataclass
class FrameResult:
    fir: np.ndarray
    windowed: np.ndarray
    fft: np.ndarray  # complex, N/2 + 1 bins
    amplitude: np.ndarray
    frequency: np.ndarray
    features: np.ndarray  # order = FEATURE_NAMES


def _validate(x: np.ndarray, b: np.ndarray, fs: float) -> None:
    n = x.size
    if x.ndim != 1 or n < MIN_FRAME or n > MAX_FRAME or n % 2:
        raise ContractError(f"frame size must be even and in [{MIN_FRAME}, {MAX_FRAME}], got {n}")
    if not np.all(np.isfinite(x)):
        raise ContractError("frame contains NaN or Inf")
    if b.ndim != 1 or not 1 <= b.size <= MAX_FIR_TAPS:
        raise ContractError(f"FIR must have 1..{MAX_FIR_TAPS} taps, got {b.size}")
    if not np.all(np.isfinite(b)):
        raise ContractError("FIR coefficients contain NaN or Inf")
    if not (np.isfinite(fs) and fs > 0):
        raise ContractError("sample rate must be positive and finite")


def features(y: np.ndarray, amplitude: np.ndarray, frequency: np.ndarray) -> np.ndarray:
    mean = float(np.mean(y))
    rms = float(np.sqrt(np.mean(np.square(y))))
    std = float(np.std(y, ddof=0))  # population
    peak = float(np.max(np.abs(y)))
    crest = 0.0 if rms == 0.0 else peak / rms
    if np.var(y) == 0.0:
        kurt = 0.0
    else:
        kurt = float(stats.kurtosis(y, fisher=True, bias=True))  # excess, population moments
    tail = amplitude[1:]
    a_max = float(np.max(tail))
    if a_max == 0.0:
        dominant = 0.0
    else:
        # Contract: smallest k >= 1 within a relative tolerance of the maximum.
        candidates = np.flatnonzero(tail >= (1.0 - DOMINANT_TIE_RTOL) * a_max)
        dominant = float(frequency[1 + int(candidates[0])])
    return np.array([mean, rms, std, peak, crest, kurt, dominant], dtype=np.float64)


def process_frame(x, fir_taps, fs: float) -> FrameResult:
    x = np.asarray(x, dtype=np.float64)
    b = np.asarray(fir_taps, dtype=np.float64)
    _validate(x, b, fs)
    n = x.size

    y = signal.lfilter(b, [1.0], x)  # zero initial state
    w = signal.get_window("hann", n, fftbins=True)  # periodic Hann
    v = y * w
    spectrum = np.fft.rfft(v)

    scale = np.full(spectrum.size, 2.0)
    scale[0] = 1.0
    scale[-1] = 1.0  # Nyquist bin (N even)
    amplitude = scale * np.abs(spectrum) / np.sum(w)
    frequency = np.fft.rfftfreq(n, d=1.0 / fs)

    return FrameResult(
        fir=y,
        windowed=v,
        fft=spectrum,
        amplitude=amplitude,
        frequency=frequency,
        features=features(y, amplitude, frequency),
    )
