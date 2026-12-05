# Algorithm analysis (v1.8.0, 2026-11-22)

Result of the plan in [ALGORITHM_ANALYSIS_PLAN.md](process/ALGORITHM_ANALYSIS_PLAN.md). Every number
below was measured; the scripts are in `scripts/analysis/` and `tests/bench/` and rerun with the
commands at the end.

> **Status:** this is the analysis of v1.8.0, **before** the fixes it led to. The allocation
> counts, the ONNX times (CNN 301 µs, LSTM 672 µs) and the learned-spread errors in the tables
> are those of v1.8.0; the fixed values are in [UPDATE_PACK.md](UPDATE_PACK.md) §6 (no
> allocation in any block, faster ONNX kernels, exact baselines). Times are Windows times:
> QNX timing results are not published in this repository: the QNX non-commercial licence does not allow publishing performance evaluations of QNX without BlackBerry's approval.

## 1. Summary

**Correct and competitive:**
- Filters, spectra, envelope, band power, time features, Mahalanobis, quantile limit, EWMA and
  CUSUM match SciPy / NumPy to 1e-12.
- The order block reads off-bin tones to 2e-4.
- On SKAB our T² detector is as good as anything tried (robust covariance, PCA T² + Q, LOF,
  k-NN, ECOD, COPOD, Isolation Forest).
- On CWRU and IMS our plain envelope with a sensible band is as good as or better than the
  squared envelope, a spectral-kurtosis band choice or cepstrum pre-whitening.

**Must be fixed:**
1. **Baseline statistics are numerically unstable.** z-score, EWMA, CUSUM and the RUL baseline
   use Σx² − n·mean² for the variance. For a feature at 1e4 ± 1e-3 the learned spread is 6 %
   wrong; at 1e8 ± 1e-3 it is 3,400× too large, so the detector never alarms.
2. **The FFT allocates and re-plans on every call.** pocketfft is built with its plan cache off,
   so every transform builds its plan. Allocations per frame: spectrum 15, envelope 41–44, on
   Windows and QNX. The same FFT with a reused plan is 1.3–3.7× faster (about 2× at N = 1024).
3. **Non-finite values are not caught in the loop.** File sources reject NaN / Inf; sensor
   inputs, model outputs and detectors do not. A NaN makes every comparison false, so an alarm
   silently never fires.
4. **One published result is optimistic.** The hydraulic project splits cycles at random.
   Neighbouring cycles of the same condition are near-duplicates. With time blocks held out,
   accumulator accuracy falls from 97.9 % to 79.2 % and pump from 99.5 % to 94.2 %.
   Paderborn shows the same effect for bearings: 97.6 % with a random split, 50.1 % on bearings
   never seen in training.
5. **RUL is unreliable early in degradation and its band is too narrow.** In the first 30 % of
   degradation the least-squares trend has a median error of 61 % of the life (p90: 10×). A
   Bayesian exponential model with a fleet prior has 14 %. The 90 % band covers the truth 72 %
   of the time (Bayesian: 90 %).

**Inefficient:**
- FIR filters run as direct convolution: 129 taps on 1024 samples take 79 µs.
- The ONNX interpreter is 10–12× slower than ONNX Runtime on Conv and LSTM. It is faster than
  ONNX Runtime on trees and small dense nets.

**Missing and worth adding:**
- ISO 20816 velocity RMS.
- Extended time / spectral features: +8.6 points on unseen bearings.
- Health-indicator metrics for choosing an RUL feature.
- A leakage-safe evaluation in the Learner.

**Not worth adding now:**
- ECOD, COPOD, Isolation Forest for this kind of data.
- A real-time kurtogram.
- int8 ONNX.

## 2. Hypotheses and verdicts

| # | Hypothesis | Verdict | Evidence |
|---|---|---|---|
| H1 | FFT allocates in the loop | **Confirmed** | §4: 15 / 41 allocations per frame; plan cache off (`POCKETFFT_CACHE_SIZE 0`); reused plan 1.3–3.7× faster (2× at N = 1024) |
| H2 | Envelope is costly and lacks SES / kurtogram / CPW | **Cost confirmed, methods refuted** | Envelope 4× a spectrum; SES, kurtogram and CPW did not beat our envelope (§6.1) |
| H3 | Single-frame spectra are too noisy | Not shown | On IMS one 2048-sample frame per snapshot gave the earliest alarm; averaging left as an option |
| H4 | No ISO 20816 velocity | **Confirmed** (missing) | Standard practitioners expect; no measurement needed |
| H5 | Orders smear when speed changes | **Mostly refuted** | Exact for off-bin tones; −2 % at order 5 and −16 % at order 10 only when speed changes 20 % within one frame (§3) |
| H6 | Feature set is small | **Confirmed, modest gain** | +8.6 points accuracy on unseen bearings (§6.4) |
| H7 | Baselines not robust | **Partly** | Real problem is numeric (§3); MCD lowers false alarms 32 → 23 % on SKAB but finds fewer anomalies (§6.2) |
| H8 | Missing detector families help | **Refuted for this data** | ECOD / COPOD find 0 of 34 SKAB anomalies (they score marginals, the faults change correlations); Isolation Forest 13 / 34 |
| H9 | SKAB comparison | Checked | Same protocol as the leaderboard; our T² 0.73 (4/3 rule) – 0.76 (1×) vs leaderboard T² + Q 0.67, Conv-AE 0.79 |
| H10 | RUL model basic | **Confirmed** | §6.3 |
| H11 | C-MAPSS position | Checked | Protocol is the standard one (last cycle, window 30, cap 125); RMSE 14.74 vs plain LSTMs ~14.9 and best hybrids ~11 |
| H12 | Exporter gaps | Minor | Gradient boosting and others already reach the runtime through ONNX (the hydraulic models do) |
| H13 | ONNX kernels slow | **Confirmed** | 10–12× ONNX Runtime on Conv / LSTM (§4); int8 not pursued (no gain on x86 per published results) |
| H14 | Leakage | **Confirmed** | Hydraulic and Paderborn (§6.4, §6.5) |

## 3. Correctness (WP2)

`scripts/analysis/wp2_correctness.py`. Each case runs the C++ runtime (`run --trace`) and
compares every step with a reference computed in Python.

| Block / property | Reference | Result |
|---|---|---|
| features.time | NumPy / SciPy moments | 1.5e-15 |
| analysis.spectrum, features.band | NumPy rFFT, ENBW-corrected band power | 6e-16, 9e-16 |
| analysis.envelope | `scipy.signal.sosfilt` (continuous state) + `hilbert` | 1.7e-15; defect line at 146.9 Hz (true 147) |
| features.order, off-bin tones | known amplitude | ≤ 1.8e-4 |
| features.order, speed changing within a frame | angle-domain truth | 20 % change: order 1 exact, order 5 −2.3 %, order 10 −15.7 % |
| detect.mahalanobis | NumPy covariance + regularisation | 1.7e-12 |
| detect.limit | `numpy.quantile` | exact |
| detect.ewma, detect.cusum (recursions) | Python | 3e-16, 1.3e-15 |
| **Learned spread (z-score, EWMA, CUSUM, RUL)** | `numpy.std(ddof=1)` | **1e4 ± 1e-3: 5.9 % error; 1e8 ± 1e-3: 3.47 instead of 0.0010** |
| prognosis.rul, 90 % band | known failure time | **covers the truth 68 %** of the time (synthetic exponential case) |

The Mahalanobis block already shifts its sums by the first frame and is correct. The four
others need the same fix (Welford's update).

## 4. Cost and allocations (WP3)

`tests/bench/bench_blocks.cpp` (`signallab-bench`) runs each block for 3000 steps after 50
warm-up steps. It reports time per `process()` and operator-new allocations per step.
Windows: the development laptop. The same benchmark runs on the QNX target (`signallab-bench`); its times are not published here (QNX licence).

**FFT, µs per transform (p50):**

| N | Windows: as the blocks call it | Windows: plan reused |
|---|---|---|
| 256 | 2.6 | 0.7 |
| 1024 | 6.6 | 3.0 |
| 4096 | 33.8 | 15.6 |
| 16384 | 133.6 | 75.4 |

**Blocks, mean µs per frame on Windows, allocations per step:**

| Block | N = 256 | N = 1024 | N = 4096 | N = 16384 | Allocations |
|---|---|---|---|---|---|
| Butterworth band-pass, order 4 | 1.6 | 6.4 | 25.5 | 104 | 0 |
| FIR, 129 taps (direct) | 19.7 | 79.0 | 321 | 1403 | 0 |
| Spectrum | 3.4 | 10.1 | 58.8 | 226 | **15–17** |
| Envelope | 11.9 | 40.8 | 170 | 756 | **40–47** |
| Time features | 0.5 | 1.9 | 7.6 | 30.8 | 0 |

Band, order, detectors and RUL each take ≤ 1.2 µs with 0 allocations of their own. The 15
counted in the band and order pipelines come from the spectrum block in front of them.

**ONNX models, µs per inference:**

| Model | SignalLab, Windows | ONNX Runtime, 1 thread, Windows |
|---|---|---|
| 1-D CNN, input 1×512 (fan fault) | 301 | 31 |
| LSTM 64, input 30×14 (C-MAPSS) | 672 | 56 |
| Dense autoencoder, 8 inputs | 0.97 | 15 |
| Gradient-boosted trees, 55 inputs (hydraulic) | 0.31 | 12 |

The Conv and LSTM inner loops index through bounds-checked accessors and convert every float
product to double, which blocks vectorisation.

## 5. Real-time behaviour (WP4)

- **Priority and tails:** measured on the QNX target under a SCHED_FIFO load (not published
  here, QNX licence). In a VM the worst case of every block is set by virtualisation, so the
  allocation effect on tails cannot be separated there. A loop without allocation is still the
  rule on real hardware, where `malloc` can block.
- **Non-finite data:** `source.recording` / `source.table` refuse NaN and Inf. Sensor sources,
  model outputs, the engine and the detectors do not check; a NaN suppresses alarms.

## 6. Effectiveness (WP5)

### 6.1 Bearings: envelope methods (`wp5_bearing.py`)

Fault SNR in dB: energy at the first three harmonics of the defect frequency over the
envelope-spectrum median. Methods:
- M0: our envelope, fixed band (CWRU 2–5 kHz, IMS 2–8 kHz).
- M1: squared envelope.
- M2: band from STFT spectral kurtosis.
- M3: cepstrum pre-whitening.

**CWRU, one frame of 8192 samples:**

| Fault | M0 | M1 | M2 | M3 |
|---|---|---|---|---|
| Inner 0.007" | **27.0** | 27.0 | 19.6 | 16.9 |
| Inner 0.021" | **24.7** | 24.2 | 16.9 | 16.8 |
| Outer 0.007" | **33.6** | 30.0 | 21.3 | 17.6 |
| Outer 0.021" | **22.0** | 15.3 | 12.1 | 14.5 |
| Ball 0.007" / 0.021" | 5.2 / 3.6 | 5.7 / 4.0 | 24.9 / 22.0 | 3.5 / 4.8 |
| Normal bearing, at BPFO (should be low) | 4.2 | 4.1 | **31.3** | 6.5 |

M2's high values for ball faults are not trustworthy: it shows the same values on the healthy
bearing. Spectral kurtosis on one short frame picks noise bands.

**IMS test 2 bearing 1, alarm when the indicator exceeds healthy mean + 3σ for 3 snapshots:**

| Method | Alarm before failure | False alarms in the healthy part |
|---|---|---|
| M0 | 71.0 h | 0 |
| M1 | 71.2 h | 0 |
| M2 | none (healthy spread too large) | 0 |
| M3 | 46.8 h | 0 |

Conclusion: keep the envelope. Add a band suggestion that averages spectral kurtosis over a
recording offline in Studio, not in the loop.

### 6.2 Detectors on SKAB (`wp5_detect.py`)

Our protocol, which is also the leaderboard's: first 400 rows train, the rest test, 5 s alarm
delay.

| Detector | F1 (4/3 rule) | False alarm % | Missed % | Anomalies found | F1 (1× rule) |
|---|---|---|---|---|---|
| T², sample covariance (SignalLab) | **0.727** | 32.0 | 27.2 | 30 / 34 | **0.760** |
| T², Ledoit–Wolf | 0.727 | 31.1 | 27.5 | 30 / 34 | 0.759 |
| T², MCD (robust) | 0.722 | **23.1** | 32.3 | 28 / 34 | 0.743 |
| PCA T² or Q | 0.722 | 32.5 | 27.7 | 30 / 34 | 0.755 |
| k-NN | 0.704 | 24.8 | 34.1 | 31 / 34 | 0.754 |
| LOF | 0.674 | 25.4 | 38.0 | 28 / 34 | 0.744 |
| Isolation Forest | 0.043 | 0.0 | 97.8 | 1 / 34 | 0.248 |
| ECOD / COPOD | 0.0 | 0.0 | 100 | 0 / 34 | 0.0 |

This Python run gives T² 0.727; the C++ pipeline reports 0.70. The difference comes from
standardisation and the alarm-delay implementation; both runs use the same rule.

### 6.3 Remaining useful life (`wp5_rul.py`)

Fleet of 60 simulated exponential degradations (30 learn the prior, 30 are tested).

| Model | Median error, first 30 % of degradation (share of life) | p90 | After 30 % | α–λ (20 %) at 50 % / 75 % | 90 % band covers truth |
|---|---|---|---|---|---|
| Least squares, sliding window (SignalLab) | 61 % | 992 % | 0.8 % | 1.00 / 1.00 | 72 % |
| Bayesian exponential, fleet prior | **14 %** | **35 %** | 1.0 % | 0.97 / 1.00 | **90 %** |

**Health-indicator metrics on IMS test 2 bearing 1** (Spearman trend with time; Coble–Hines
monotonicity is near 0 for all raw signals, as expected for single noisy snapshots):

| Indicator | RMS | BPFO band | Kurtosis | Crest |
|---|---|---|---|---|
| Trend | 0.81 | 0.79 | 0.57 | 0.07 |

The metric tells the user that crest factor is useless as an RUL indicator here.

### 6.4 Features and leakage on Paderborn (`wp5_features.py`)

17 real-damage bearings (6 healthy, 5 outer, 6 inner), 5106 frames of 0.26 s, random forest.

| Features | Random split (frames shuffled) | Bearing-wise split (unseen bearings) |
|---|---|---|
| Ours (time + envelope bands) | 97.6 % | 50.1 % (worst fold 5 %) |
| Extended (+ skewness, peak-to-peak, shape / impulse / clearance, spectral centroid / spread / entropy, envelope and band kurtosis) | 99.0 % | **58.7 %** (worst fold 33 %) |

### 6.5 Our hydraulic project

GBM, 5-fold, same 55 features as the published project:

| Component | Random cycles (as published) | Time blocks of 50 cycles held out |
|---|---|---|
| Cooler | 99.9 % | 99.9 % |
| Valve | 99.1 % | 98.9 % |
| Pump | 99.5 % | **94.2 %** |
| Accumulator | 97.9 % | **79.2 %** |

Condition runs last a median of 10 cycles, so a random split puts near-identical cycles into
train and test. `docs/PROJECTS.md` and the Studio card must report the time-blocked numbers, or
both.

## 7. Actions

**P0:** correctness, safety or honesty; must go into 2.0. **P1:** clear measured gain or an
expected standard. **P2:** later.

| Id | Action | Priority | Effort (days) | Expected effect |
|---|---|---|---|---|
| A1 | Welford update for learned mean / spread in z-score, EWMA, CUSUM, RUL; tests with offsets 1e4 and 1e8 | P0 | 0.25 | Correct baselines for any offset |
| A2 | Non-finite guard: the engine checks source, model and detector outputs each step; bad data counts as a sensor fault (safe-state cause *bad data*), detectors hold their last valid state | P0 | 0.5 | No silent missed alarms |
| A3 | Allocation-free FFT: plans and scratch created in `prepare()`; pocketfft's per-call `arr` replaced by a caller-supplied buffer (BSD licence allows the patch) or a fixed real FFT | P0 | 1–1.5 | 0 allocations; FFT 1.3–3.7× faster |
| A4 | Envelope: analytic signal from the real FFT (half spectrum) and reused plans | P0 (with A3) | 0.25 | Envelope about 2–3× faster (estimate) |
| A5 | Evaluation without leakage: Learner splits by recording / unit / time block; hydraulic and Paderborn-style numbers corrected in docs and Studio | P0 | 0.5 | Honest results |
| A6 | Bayesian degradation model in `prognosis.rul` (exponential / linear, prior from a fleet or diffuse, O(1) update per step), calibrated band; least squares stays as an option | P1 | 1 | Early RUL error 61 % → 14 %; band coverage 72 % → 90 % |
| A7 | Health-indicator metrics (trend, monotonicity, prognosability) in the Learner; merges with Pro Pack G11 | P1 | 0.5 (in G11) | Choosing the RUL feature is measurable |
| A8 | Extended features (block option): skewness, peak-to-peak, shape / impulse / clearance factors, spectral centroid / spread / entropy, envelope and band kurtosis | P1 | 0.5 | +8.6 points on unseen bearings |
| A9 | ISO 20816 velocity RMS (10–1000 Hz, mm/s, frequency-domain integration) with zone limits as parameters | P1 | 0.5 | Industry-standard severity |
| A10 | ONNX kernels: raw pointers, contiguous inner loops, vectorisable accumulation, Conv as im2col + blocked GEMM | P1 | 1–1.5 | Target ≤ 3× ONNX Runtime |
| A11 | FIR by overlap-save FFT for ≥ 64 taps | P1 | 0.5 | ~5× at 129 taps (estimate) |
| A12 | Robust covariance (MCD) option in `detect.mahalanobis` | P2 | 0.5 | False alarms 32 → 23 % on SKAB, more misses |
| A13 | Studio band suggestion: spectral kurtosis averaged over a recording | P2 | 0.5 | Helps the one manual choice the envelope needs |
| A14 | Computed order tracking / TSA, gear metrics (FM4, NA4) | P2 | 1.5 | Run-ups and gearboxes |
| A15 | Tacho-less speed estimate from the spectrum | P2 | 1 | Orders without a tach |
| A16 | Exponential spectrum averaging option | P2 | 0.25 | Lower variance where needed |
| A17 | Temporal anomaly model recipe (Conv autoencoder via ONNX) | P2 | 1 | Leaderboard Conv-AE: 0.79 on SKAB |

**Not recommended now:**
- ECOD, COPOD, Isolation Forest as built-ins: they failed on correlation faults.
- A real-time kurtogram: unstable on single frames.
- int8 ONNX: no gain expected on x86, and accuracy risk.

## 8. Merged plan

| Package | Pro Pack items | Algorithm items | Days |
|---|---|---|---|
| Pro Pack 1: correctness and usability | G7, G6, G1, G3 | A1, A2, A5 | 4.5 + 1.25 |
| Pro Pack 2: data, reports, real-time core | G2, G4, G9 | A3, A4, A11 | 3.5 + 2.25 |
| Pro Pack 3: reliability, live, prognosis | G5, G10, G11 + A7, G12, G8 | A6, A8, A9, A10 | 3 + 3.5 |

Together about 18 working days from 23 November. That runs past the v1.9 decision on 4 December
and into the 8–9 December buffer. **Decision needed:** keep all of it and move v1.9 Coder to
after the submission, or keep v1.9 and move the P1 algorithm items (A6, A8–A11) after it.

## 9. Reproduce

```bat
.venv\Scripts\python -I scripts\analysis\wp2_correctness.py
.venv\Scripts\python -I scripts\analysis\wp3_bench.py
.venv\Scripts\python -I scripts\analysis\wp5_bearing.py
.venv\Scripts\python -I scripts\analysis\wp5_detect.py
.venv\Scripts\python -I scripts\analysis\wp5_rul.py
.venv\Scripts\python -I scripts\analysis\wp5_features.py
```

Data: CWRU (7 files, 12 kHz drive end, 0 hp) in `D:\datasets\cwru`. NASA IMS, SKAB, UCI
hydraulic and Paderborn as already downloaded. `pyod` 3.6.9 was added to the venv for the
detector comparison.
