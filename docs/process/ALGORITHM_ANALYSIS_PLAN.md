# Algorithm analysis plan (2026-11-22)

A deep check of SignalLab's algorithms against the tools and literature engineers rely on:
what is missing, what is inefficient, and what is not proven well enough. This document is the
plan; the analysis itself produces `docs/ALGORITHM_ANALYSIS.md`, and its findings are added to
the Pro Pack work (`docs/process/PRO_GAP_ANALYSIS.md`).

## 1. Questions

1. **Coverage:** which algorithms do reference tools and the literature use for vibration-based
   diagnostics, anomaly detection and prognostics that SignalLab lacks?
2. **Correctness:** does each implementation match a reference implementation (SciPy,
   scikit-learn, PyOD, ONNX Runtime, published formulas) within a stated tolerance?
3. **Efficiency:** cost per frame (µs), memory, allocations in the real-time loop, complexity,
   on Windows and on QNX; where a cheaper algorithm gives the same answer.
4. **Real-time suitability:** bounded time, no allocation after warm-up, deterministic
   Windows = QNX, behaviour on NaN / stalls / speed changes.
5. **Evidence:** are our results on IMS, C-MAPSS, hydraulic and SKAB measured with the
   protocols others use, and how do they compare with published numbers?

## 2. What we have (baseline inventory)

| Family | SignalLab today | Implementation notes |
|---|---|---|
| Filters | Butterworth IIR (bilinear, SOS, TDF-II), window-method FIR (Hamming) | Checked against `scipy.signal.butter` / `firwin`; FIR is direct convolution, O(N·taps) |
| Spectrum | Single-sided amplitude spectrum per frame, Hann / rectangular | pocketfft r2c; one periodogram per frame (Welch averaging only in Studio); the code notes that pocketfft allocates scratch per call |
| Envelope | Band-pass, Hilbert by FFT, envelope spectrum | Complex c2c forward + inverse on real data plus an r2c: three transforms per frame; non-overlapping frames; band chosen by hand |
| Orders | Amplitude at multiples of shaft speed, peak search ± width in the spectrum | Frequency-domain search, no angle-domain resampling; speed from tach pulses only |
| Time features | mean, RMS, std, peak, crest, kurtosis, dominant frequency; band power | Two-pass moments per frame |
| Detectors | threshold (hysteresis, debounce), z-score, Mahalanobis (regularised sample covariance), learned limit (quantile × factor), EWMA, CUSUM | Baseline learned once from healthy frames |
| AI (Python → C++) | scalers, PCA (T² / SPE), logistic, decision trees, random forest, gradient-boosting regressor, Isolation Forest, k-NN, MLP classifier | sklearn export to `signallab.model/1`; Python = C++ checked |
| ONNX | ~90 ops incl. Conv, LSTM, GRU, Gemm, LayerNormalization, `ai.onnx.ml` trees / SVM / linear / scaler / LabelEncoder | float32 storage, double accumulation, single thread; no QuantizeLinear / DequantizeLinear |
| Prognosis | RUL from exponential or linear trend fitted by least squares over a window above onset; confidence from slope error | Re-fit over the window every step |
| Learner | train / test split per segment, accuracy, F1, AUC, time per frame, size, supervised feature ranking | |

## 3. What the scan found (hypotheses to verify)

Each item is a hypothesis until the analysis measures it.

**Signal processing**

- **H1 — FFT allocates in the loop.** Our own comment says pocketfft allocates scratch per
  call; reference practice for real time is to plan and allocate before the loop (PFFFT takes a
  caller-supplied work buffer). Measure allocations per frame; candidates: pocketfft plan
  objects with a pre-allocated buffer, PFFFT (float32), or a fixed radix-2/4 FFT.
- **H2 — Envelope costs about twice what it needs.** A real signal's analytic signal can be
  built from an r2c transform (half spectrum) instead of a complex c2c pair. Bearing practice
  also uses the *squared* envelope spectrum, and chooses the band automatically with spectral
  kurtosis / the fast kurtogram (Antoni, O(N log N)); cepstrum pre-whitening (CPW) is a
  benchmark-proven alternative on IMS data. We have none of these.
- **H3 — One periodogram per frame is noisy.** Runtime spectra have no averaging or overlap;
  streaming Welch (overlapped, averaged) or exponential averaging would lower variance at the
  same cost. For a few lines (1×, 2×, BPFO) Goertzel / sliding DFT is cheaper than a full FFT.
- **H4 — No standard severity measure.** ISO 20816 judges machines by broadband velocity RMS
  (10–1000 Hz, mm/s); we report acceleration only. Frequency-domain integration to velocity is
  missing.
- **H5 — Orders smear when speed changes.** Computed order tracking (angle-domain resampling)
  and time-synchronous averaging (TSA, needed for gear metrics FM4 / NA4 / sideband energy) are
  standard; we search peaks in a fixed-frequency spectrum. Tacho-less speed estimation from the
  vibration spectrum (Peeters et al. 2019 review) is also missing.
- **H6 — Feature set is small.** MATLAB's Diagnostic Feature Designer offers signal statistics,
  spectral and rotating-machinery sets; compact sets such as catch22 are cheap (~0.1 ms per
  feature). Missing at least: skewness, peak-to-peak, shape / impulse / clearance factors,
  spectral centroid / spread / entropy / kurtosis, band ratios, sideband indices.

**Detection**

- **H7 — Baselines are not robust.** The sample covariance behind Mahalanobis is sensitive to
  outliers and to few healthy frames; robust (MCD) or shrinkage (Ledoit–Wolf) covariance is the
  usual answer. Learned baselines never adapt; exponentially-forgetting statistics (weighted
  Welford) are standard.
- **H8 — Missing detector families.** Change detection: Page–Hinkley (cheap), BOCPD (strongest
  in recent comparisons, costlier). Streaming trees: Half-Space Trees, Robust Random Cut Forest.
  Cheap parameter-free detectors in ADBench: ECOD, COPOD. ADBench also reports that no
  unsupervised detector wins everywhere, so a Learner that compares several is the right design.
- **H9 — SKAB comparison.** Leaderboard: Conv-AE F1 0.79, MSET 0.73, LSTM-AE 0.68, T² + Q
  0.67; ours 0.70 (learned limit). Check our protocol matches theirs (train / test split,
  windowing, NAB score) before claiming anything.

**Prognosis**

- **H10 — RUL model is basic.** MATLAB uses Bayesian degradation models (exponential / linear
  with priors updated online, as in Gebraeel's work), similarity models and survival models,
  and selects health indicators by monotonicity, trendability and prognosability (Coble &
  Hines). We have a least-squares trend refit every step, no priors from a fleet, no
  health-indicator metrics, and no prognostic metrics (α–λ, prognostic horizon, NASA score).
- **H11 — C-MAPSS position.** Our LSTM RMSE 14.74 on FD001; recent papers report about 11–15
  (best hybrids ~11), plain LSTMs ~14.9. Check that the protocol (last-cycle test, RUL cap 125)
  matches before comparing.

**AI runtime**

- **H12 — Exporter gaps.** No gradient-boosting classifier, random-forest regressor, one-class
  SVM, LOF, ECOD / COPOD, or autoencoder template (the best SKAB methods are autoencoders; they
  would arrive as ONNX).
- **H13 — ONNX kernels.** Single-threaded reference loops; no int8 (QDQ). Published results
  show int8 helps only on CPUs with dot-product instructions and can be slower on x86, so
  measure before adding it. Check Conv / MatMul / LSTM cost against ONNX Runtime per model.

**Evaluation**

- **H14 — Leakage and protocols.** Bearing benchmarks are known to leak (CWRU: the same
  bearings at several loads; 6 of 55 papers split correctly). Our IMS, hydraulic and SKAB
  splits need a written leakage check; a bearing-wise split must be the rule for any new
  bearing data set.

## 4. Method

Six work packages. Each produces a table in `docs/ALGORITHM_ANALYSIS.md`.

| WP | Content | How | Output |
|---|---|---|---|
| WP1 Reference catalogue | For each family, the algorithms reference tools and papers use | MathWorks PdM / Signal docs, Antoni / Randall, ISO 20816, ADBench, SKAB, Coble & Hines, Peeters, PyOD, River | Coverage matrix: algorithm × (SignalLab, MATLAB, Python ecosystem, literature) with *have / partial / missing* |
| WP2 Correctness | Every block against a reference | Python scripts: random and edge-case inputs (DC, Nyquist, short frames, NaN, constant) through C++ (runtime `run --trace`) and SciPy / sklearn / ONNX Runtime | Max error per block, pass / fail against a stated tolerance |
| WP3 Efficiency | µs per frame, allocations, memory, complexity | New benchmark program (`tests/bench`): every block at frame sizes 256…16384, 1000 runs, median / p99, allocation counter (`operator new` hook) on Windows and QNX | Cost table; blocks that allocate in the loop; Big-O vs measured |
| WP4 Real-time behaviour | Bounded time and safety | Worst case over 10⁵ frames on QNX under load; NaN / stall / speed-step inputs | p99.9 / max per block; failures listed |
| WP5 Effectiveness | Detection and prognosis quality | Re-run IMS, C-MAPSS, hydraulic, SKAB with the published protocols; prototype the strongest candidates (SES + kurtogram band, robust Mahalanobis, Page–Hinkley, ECOD, Bayesian exponential RUL, extra features) in Python first and measure the gain | Table: current vs candidate vs published, with protocol notes |
| WP6 Synthesis | Decide what to build | Score each gap: impact (coverage, accuracy, cost) × effort; mark *must for 2.0* / *later* | Ranked list A1…An, merged into the Pro Pack schedule |

**Tolerances:** filters and spectra relative 1e-9 vs SciPy (double); ML models as today (Python
= C++ to 1e-9, ONNX relative 1e-4 vs ONNX Runtime); detectors exact on the same inputs.

**Scoring (WP6):**
- *Impact* 1–3: a standard practitioners expect (3), a measurable accuracy or cost gain (2),
  nice to have (1).
- *Effort* in days.
- *Real-time risk:* allocates or unbounded time = must fix regardless of impact.

## 5. Data sets

| Set | Use | Status |
|---|---|---|
| NASA IMS bearings | Envelope / SES / kurtogram / CPW comparison, alarm lead time | Downloaded |
| NASA C-MAPSS FD001 | RUL models and health-indicator metrics | Downloaded |
| UCI hydraulic | Features, classifiers | Downloaded |
| SKAB | Detectors, NAB score | Downloaded |
| CWRU bearings (optional) | Most-used bearing benchmark, with a bearing-wise split | Needs download approval |
| XJTU-SY or FEMTO (optional) | Run-to-failure bearings for RUL | Needs download approval |

## 6. Tools

- Already installed: Python 3.11 venv with NumPy, SciPy, scikit-learn, ONNX, ONNX Runtime,
  PyTorch; the SignalLab runtime (`run --trace`) on Windows and QNX.
- New code (in the repository): `tests/bench` benchmark program and `scripts/analysis/*.py`
  reference and prototype scripts.
- Needs approval to download: `pyod` (ECOD, COPOD, LOF, autoencoder references) and, if wanted,
  CWRU and XJTU-SY / FEMTO.

## 7. Schedule

| Day | Work |
|---|---|
| 1 | WP1 catalogue; WP3 benchmark program; WP2 correctness scripts |
| 2 | WP3 / WP4 runs on Windows and QNX; WP5 prototypes for signal processing (H2–H6) |
| 3 | WP5 prototypes for detection and prognosis (H7–H12); WP6 synthesis; report; merged Pro Pack list |

Pro Pack 1 then starts on day 4. The plan in `PRO_GAP_ANALYSIS.md` moves by three days and still
ends before the v1.9 decision on 4 December if the algorithm additions are kept to what WP6 marks
*must for 2.0*.

## 8. Sources

- MathWorks: [Predictive Maintenance Toolbox](https://www.mathworks.com/products/predictive-maintenance.html),
  [Diagnostic Feature Designer](https://www.mathworks.com/help/predmaint/ref/diagnosticfeaturedesigner-app.html),
  [exponential degradation model](https://www.mathworks.com/help/predmaint/ref/exponentialdegradationmodel.html),
  [feature selection for RUL](https://ch.mathworks.com/help/predmaint/ug/feature-selection-for-remaining-useful-life-prediction.html),
  [gear condition metrics](https://www.mathworks.com/help/predmaint/ref/gearconditionmetrics.html),
  [kurtogram](https://la.mathworks.com/help/signal/ref/kurtogram.html),
  [fast kurtogram (Antoni)](https://www.mathworks.com/matlabcentral/fileexchange/48912-fast-kurtogram)
- Bearing diagnostics: [cepstrum pre-whitening under variable speed](https://pmu.edu.sa/Attachments/Research/PDF/2013/Application%20of%20cepstrum%20pre-whitening%20for%20the%20diagnosis%20of%20bearing%20faults%20under%20variable%20speed%20conditions.pdf),
  [CPW + high-pass hybrid](https://www.ncbi.nlm.nih.gov/pmc/articles/PMC10674700/),
  [order tracking overview](https://en.wikipedia.org/wiki/Order_tracking_(signal_processing)),
  [tacholess speed estimation review](https://hal.archives-ouvertes.fr/hal-02120946),
  [NASA gear diagnostics (FM4, NA4)](https://ntrs.nasa.gov/api/citations/19940020010/downloads/19940020010.pdf)
- Standards: [ISO 10816-3 / 20816 severity overview](https://www.fabrico.io/blog/iso-10816-3-vibration-severity/),
  [Beckhoff vibration assessment](https://infosys.beckhoff.com/content/1033/tf3600_tc3_condition_monitoring/2708344331.html)
- Anomaly and change detection: [ADBench](https://arxiv.org/pdf/2206.09426),
  [SKAB](https://github.com/waico/SKAB),
  [change-point methods compared](https://arxiv.org/pdf/2606.18377),
  [Half-Space Trees](https://ijcai.org/proceedings/2011/254),
  [Robust Random Cut Forest](https://proceedings.mlr.press/v48/guha16.html),
  [PySAD](https://arxiv.org/html/2009.02572v2),
  [robust covariance and Mahalanobis](https://scikit-learn.org/stable/auto_examples/covariance/plot_mahalanobis_distances.html)
- Prognostics: [Coble & Hines, degradation parameters](https://www.pnnl.gov/publications/identifying-suitable-degradation-parameters-individual-based-prognostics),
  [C-MAPSS results 2025](https://www.mdpi.com/1424-8220/25/2/432),
  [LSTM vs CNN on C-MAPSS](https://arxiv.org/pdf/2604.27234)
- Features: [time-series feature sets compared](https://arxiv.org/abs/2110.10914)
- Evaluation: [leakage in bearing benchmarks](https://arxiv.org/pdf/2509.22267),
  [leakage-safe benchmarking](https://papers.phmsociety.org/index.php/phme/article/view/4924)
- Implementation: [PFFFT](https://github.com/unevens/pffft),
  [SciPy pocketfft plan cache](https://github.com/scipy/scipy/pull/12307),
  [streaming covariance (Schubert & Gertz)](https://doi.org/10.1145/3221269.3223036),
  [ONNX Runtime quantization](https://onnxruntime.ai/docs/performance/model-optimizations/quantization.html),
  [INT8 portability study](https://arxiv.org/pdf/2609.16085)
