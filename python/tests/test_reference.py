"""Analytic checks of the Python reference: expectations come from mathematics."""

import sys
from pathlib import Path

import numpy as np
import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from signallab_ref import FEATURE_NAMES, process_frame  # noqa: E402
from signallab_ref.dsp import ContractError  # noqa: E402

IDX = {name: i for i, name in enumerate(FEATURE_NAMES)}


def test_rejects_bad_frames():
    with pytest.raises(ContractError):
        process_frame(np.zeros(63), [1.0], 100.0)
    with pytest.raises(ContractError):
        process_frame(np.zeros(65), [1.0], 100.0)
    x = np.zeros(64)
    x[3] = np.nan
    with pytest.raises(ContractError):
        process_frame(x, [1.0], 100.0)
    with pytest.raises(ContractError):
        process_frame(np.zeros(64), [], 100.0)


def test_fir_impulse_and_transient():
    x = np.zeros(64)
    x[0] = 1.0
    r = process_frame(x, [0.25, 0.5, 0.25], 100.0)
    assert r.fir[:4].tolist() == [0.25, 0.5, 0.25, 0.0]
    c = process_frame(np.full(64, 2.0), [0.25, 0.5, 0.25], 100.0)
    assert c.fir[:3] == pytest.approx([0.5, 1.5, 2.0])


def test_periodic_not_symmetric_hann():
    n = 8
    r = process_frame(np.ones(n * 8), [1.0], 1.0)
    w = r.windowed  # input is all ones -> windowed == window
    assert w[0] == 0.0
    assert w[n * 4] == pytest.approx(1.0)  # periodic Hann peaks exactly at N/2
    assert np.sum(w) == pytest.approx(n * 8 / 2)


def test_bin_centred_sine_amplitude_and_features():
    n, fs, k, a = 1024, 12000.0, 37, 3.0
    t = np.arange(n) / fs
    r = process_frame(a * np.sin(2 * np.pi * k * fs / n * t), [1.0], fs)
    assert r.amplitude[k] == pytest.approx(a, rel=1e-12)
    f = r.features
    assert f[IDX["dominant_frequency_hz"]] == pytest.approx(k * fs / n)
    assert f[IDX["rms"]] == pytest.approx(a / np.sqrt(2), rel=1e-12)
    assert f[IDX["kurtosis"]] == pytest.approx(-1.5, rel=1e-9)


def test_dc_and_nyquist_not_doubled():
    dc = process_frame(np.full(256, 2.0), [1.0], 1000.0)
    assert dc.amplitude[0] == pytest.approx(2.0)
    assert dc.features[IDX["kurtosis"]] == 0.0
    ny = process_frame(np.tile([1.0, -1.0], 128), [1.0], 1000.0)
    assert ny.amplitude[-1] == pytest.approx(1.0)
    # Hann leakage makes bin N/2-1 (doubled) exactly as large as Nyquist (not doubled):
    # a genuine tie, resolved to the smaller bin by the contract's tie tolerance.
    assert ny.amplitude[-2] == pytest.approx(ny.amplitude[-1], rel=1e-12)
    assert ny.features[IDX["dominant_frequency_hz"]] == pytest.approx(127 * 1000.0 / 256)


def test_zero_frame():
    r = process_frame(np.zeros(128), [0.5, 0.5], 100.0)
    assert np.all(r.features == 0.0)
