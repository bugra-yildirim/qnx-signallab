# Update Pack: plan to Stable 2.0 (2026-11-22)

One plan for everything the two analyses asked for:
- the three Pro Packs, items G1–G19 ([PRO_GAP_ANALYSIS.md](process/PRO_GAP_ANALYSIS.md));
- the algorithm actions A1–A17 ([ALGORITHM_ANALYSIS.md](ALGORITHM_ANALYSIS.md)).

Section 1 is the final analysis that turns them into one list. Sections 2–5 are the
implementation plan.

## 1. Final analysis

### 1.1 Consolidation

36 source items become **30 work items (U01–U30)**. Overlapping items are merged:

| Merged | Into | Reason |
|---|---|---|
| G11 + A7 | U20 health-indicator and unsupervised / prognostic ranking | Same Learner view and metrics |
| G16 + A14 | U26 rotating machinery (computed order tracking, TSA, waterfall / order map, gear metrics) | Same angle-domain resampling underneath |
| G12 + A2 | U02 bad-data guard with fuzz tests | The fuzz tests are the guard's tests |
| A3 + A4 + A16 | U03 real-time FFT core (allocation-free plans, envelope via real FFT, spectrum averaging) | One change to the FFT path |
| G9 + A5 | stay separate, U07 uses U14's batch runner | Batch runs and honest splits share the multi-recording data set model |

### 1.2 The list

**Correctness and safety**

| Id | Item | From | Plan-days |
|---|---|---|---|
| U01 | Welford update for learned mean / spread (z-score, EWMA, CUSUM, RUL); offset tests | A1 | 0.25 |
| U02 | Bad-data guard: engine checks source / model / detector outputs for NaN / Inf each step, safe-state cause *bad data*, detectors hold their last valid state; fuzz tests for the ONNX, JSON and CSV loaders | A2, G12 | 1 |
| U03 | Real-time FFT core: plans and scratch built in `prepare()`, pocketfft patched to take a caller buffer (same arithmetic, so Windows = QNX stays bit-identical); envelope's analytic signal from the real FFT; optional exponential spectrum averaging | A3, A4, A16 | 1.75 |
| U04 | No-allocation gate: a CTest that runs every built-in block in `signallab-bench` and fails on any allocation after warm-up | new | 0.25 |
| U05 | Log file with rotation, crash handler, errors shown to the user, Preferences dialog (Python, SDP, target, SSH key) | G5 | 1 |

**Honest results**

| Id | Item | From | Plan-days |
|---|---|---|---|
| U06 | Hydraulic project re-scored with held-out time blocks; PROJECTS.md, REAL_DATA.md, Studio cards and selftest numbers updated; protocol stated for every project | A5 | 0.25 |
| U07 | Learner splits by recording / unit / time block (default when the data has more than one), random split labelled *optimistic* | A5 | 0.5 |

**Usability (P0 of the Pro gap analysis)**

| Id | Item | From | Plan-days |
|---|---|---|---|
| U08 | UI must-fix: one run state for sidebar and status bar; no clipped labels (Live tiles, data-flow nodes, Learner table, inspector minimum width); WCAG contrast for input borders and faint text | G7 | 0.5 |
| U09 | Generic UI: board and fault controls only for pipelines that use the virtual board; time axis unit from the source (s, cycles, rows) | G6 | 0.5 |
| U10 | Undo / redo, copy / paste / duplicate blocks (QUndoStack over pipeline edits) | G1 | 1 |
| U11 | Plot tools: two cursors with Δt / Δf and statistics between them, peak and harmonic markers, axis titles with units, export PNG / SVG / CSV, copy | G3 | 1.5 |

**Data in and out**

| Id | Item | From | Plan-days |
|---|---|---|---|
| U12 | Import: WAV, MATLAB `.mat` (v5), drag and drop, import dialog (columns, sample rate, units) | G2 | 1.5 |
| U13 | Multi-channel recordings (x / y / z) with units | G13 | 1 |
| U14 | Batch run over a folder of recordings, results table, CSV export | G9 | 1 |
| U15 | Run report: self-contained HTML, print to PDF (pipeline, plots, metrics, Windows = QNX, timing) | G4 | 1 |

**Algorithms**

| Id | Item | From | Plan-days |
|---|---|---|---|
| U16 | Extended features option in `features.time` and a spectral-shape option (skewness, peak-to-peak, shape / impulse / clearance, centroid / spread / entropy, envelope and band kurtosis) | A8 | 0.5 |
| U17 | `features.velocity`: ISO 20816 velocity RMS (10–1000 Hz, mm/s) with zone limits | A9 | 0.5 |
| U18 | FIR by overlap-save FFT for ≥ 64 taps (on top of U03) | A11 | 0.5 |
| U19 | Bayesian degradation model in `prognosis.rul` (exponential / linear, prior from a fleet via U14 or diffuse, O(1) update), calibrated band; least squares kept as an option | A6 | 1 |
| U20 | Health-indicator metrics (trend, monotonicity, prognosability), unsupervised and prognostic feature ranking in the Learner | G11, A7 | 0.75 |
| U21 | ONNX kernels: raw pointers, contiguous inner loops, vectorisable accumulation, Conv as im2col + blocked GEMM; target ≤ 3× ONNX Runtime | A10 | 1.25 |
| U22 | Robust covariance (MCD) option in `detect.mahalanobis` | A12 | 0.5 |
| U23 | Band suggestion in Studio: spectral kurtosis averaged over a recording | A13 | 0.5 |
| U24 | Temporal anomaly recipe: Conv autoencoder trained in PyTorch, exported to ONNX, tutorial on SKAB | A17 | 1 |

**Live and QNX**

| Id | Item | From | Plan-days |
|---|---|---|---|
| U25 | Change block parameters on the running target without redeploying: `set` command on TCP and `devctl`, only parameters marked tunable, logged | G10 | 1 |
| U26 | Rotating machinery: computed order tracking (angle resampling), TSA, waterfall / order map, gear metrics (FM4, NA4) | G16, A14 | 2.5 |
| U27 | Generic live source: UDP stream and file replay at real time | G14 | 1 |
| U28 | `tracelogger` capture of the loop and a timing view | G18 | 1.5 |

**Distribution and engineering**

| Id | Item | From | Plan-days |
|---|---|---|---|
| U29 | Distribution: VM scripts in the ZIP, About dialog with versions and licences, project file association; CI (GitHub Actions) for the portable core and tests | G8, G15 | 1 |
| U30 | Stretch: tacho-less speed estimate, automatic model search with latency / memory limits, light theme and accessible names, editing on the data-flow diagram | A15, G17, G19 | 6+ |

### 1.3 Dependencies

- U03 → U18 (overlap-save uses the FFT core), U26, U23.
- U01 → U19: the Bayesian model learns its prior with the same statistics.
- U14 → U07, U19 (fleet prior from batch runs), U20 (prognosability needs several runs).
- U12 → U13 → U14: import, then channels, then folders of them.
- U11 → U15: the report reuses plot export.
- U05 first: the log helps every later item.
- U02 → U27: an external source is where bad data arrives.
- U25 touches `live.cpp`, `device.cpp`, the protocol and Studio's Live page; it comes after U02,
  which also changes the loop.

### 1.4 Where the changes land (conflict risk)

| File | Size (lines) | Items | Risk |
|---|---|---|---|
| `apps/studio/pipelinepage.cpp` | 1182 | U08, U09, U10 | High: do these three in one sequence |
| `apps/studio/learnerpage.cpp`, `learner.cpp` | 881 | U07, U16, U20 | Medium |
| `apps/runtime/live.cpp` | 808 | U02, U25, U27 | Medium |
| `src/engine/engine.cpp` | 413 | U02 | Medium: every pipeline runs through it |
| `src/blocks/analysis.cpp`, `src/dsp/*` | 643 | U03, U18 | Medium: parity tests at 1e-12 guard it |
| `src/ml/onnx_ops.cpp` | 1511 | U21 | Medium: 90 ops, ONNX Runtime fixtures guard it |
| `apps/studio/plotwidget.cpp` | 395 | U11, U13 | Low |
| New files | — | U05, U12, U15, U17, U26, U27, U28 | Low |

### 1.5 Compatibility

- Pipeline format stays `signallab.pipeline/1`. New parameters have defaults that reproduce
  today's behaviour, so every existing pipeline and project still loads.
- U01 changes learned baselines in the last digits (and for large offsets, a lot). Projects and
  the selftest's expected numbers are regenerated once, in Wave 1.
- U03 keeps pocketfft's arithmetic, so the Windows = QNX bit-identical outputs and the parity
  fixtures do not change.
- U06 changes published numbers (hydraulic accumulator 98.2 % → about 79 % with time blocks).
  This is intended.

### 1.6 Effort and capacity

- **Effort:** Waves 1–3 (U01–U25, U27, U29) add up to 22.5 plan-days. U26 and U28 add 4; U30 adds 6+.
- **Velocity so far:** v1.6–v1.8 (13 planned days, scheduled up to 4 December) were finished by
  22 November; the analysis was planned at 3 days and done in 1. Assume 1.5–2 plan-days per
  calendar day.
- **Capacity:** 23 November to 8 December is 16 calendar days, about 24–32 plan-days. Waves 1–3
  fit with margin; U26, U28 and U30 are stretch (Wave 4).
- **Decision:** v1.9 Coder (3 plan-days) does not fit as well. Recommended: move Coder after the
  submission, next to the in-Studio AI assistant. The plan below assumes this.

### 1.7 Risks

| Risk | Mitigation |
|---|---|
| U03 patch to pocketfft breaks parity | Same algorithm, only buffer ownership changes; parity fixtures at 1e-12 and the Windows = QNX compare must stay green |
| U10 undo touches every edit path on the Pipeline page | Edits go through one command class; selftest gets an undo / redo round trip for every edit kind |
| U21 changes 90 ONNX ops | Only Conv, MatMul / Gemm, LSTM / GRU kernels; ONNX Runtime fixtures at 1e-4 |
| Wave slippage | Each wave ends with a tagged, tested version; the cut order (Section 4) is decided now |
| VirtualBox timing noise | Real-time gates use allocation counts and means, not VM worst cases |

## 2. Waves

Every wave ends with the full gate (Section 3), a local commit and a tag. Nothing is pushed.

| Wave | Dates | Version | Items | Plan-days |
|---|---|---|---|---|
| **W1: correct and safe core** | 23–26 Nov | v1.9.0 | U05, U01, U02, U03, U04, U06, U07, U08, U09, U10 | 7.0 |
| **W2: data and analysis** | 27 Nov – 1 Dec | v1.10.0 | U11, U12, U13, U14, U15, U16, U17, U18, U23 | 8.0 |
| **W3: prognosis, AI, live** | 2–5 Dec | v1.11.0 | U19, U20, U21, U22, U24, U25, U27, U29 | 7.5 |
| **W4: stretch** | 6–8 Dec | v1.12.0 | U26, U28, then U30 parts in this order: light theme + accessible names, tacho-less speed, model search, diagram editing | as time allows |
| Buffer | 9 Dec | — | fixes only | — |
| RC | 10–11 Dec | v2.0.0-rc | freeze, full regression, clean clone, English-only docs (Turkish files removed or translated), git history cleaned | — |
| Submission | 12–14 Dec | v2.0.0 | video, public repository, Devpost | — |

### Order inside the waves

- **W1:**
  1. U05: log first.
  2. U01, U02, U04, U03: core, each with its tests.
  3. U06, U07: honest numbers.
  4. U08, U09, U10: the Pipeline page in one sequence.
- **W2:**
  1. U12 → U13 → U14.
  2. U11 → U15.
  3. U16, U17, U18, U23: independent blocks.
- **W3:**
  1. U19 and U20: they use U14's runs.
  2. U21.
  3. U25 → U27.
  4. U22, U24, U29.

## 3. Gates

**After every item:**
- Windows build without warnings.
- CTest (unit, parity, studio smoke).
- New tests for the item.

**At the end of every wave (full gate):**
- Windows and QNX builds without warnings.
- CTest; pytest; Studio selftest and `--selftest --qnx`; `scripts\qnx-test.cmd`.
- Windows = QNX comparison on the example pipelines.
- The algorithm regression: `wp2_correctness.py` and `wp3_bench.py`, compared with the
  previous wave.
- Screenshots regenerated; package built.
- Docs updated (README, STUDIO, PROTOCOL, BLOCK_SDK, PROJECTS, ENVIRONMENT, and the planning notes).

**Test additions:**

| Test | Where | Checks |
|---|---|---|
| Baseline offsets | CTest | z-score / EWMA / CUSUM / RUL learn 1e8 ± 1e-3 to 1e-9 relative |
| Bad data | CTest + fuzz corpus | NaN / Inf in a sensor frame and a model output raise *bad data*, no alarm is lost after recovery; truncated / random ONNX, JSON, CSV never crash |
| No allocation | CTest (U04) | Every built-in block: 0 allocations per step after warm-up, Windows and QNX |
| Reference parity | pytest | `wp2_correctness.py` cases as tests (envelope, band, orders, detectors, RUL coverage ≥ 85 %) |
| Performance budget | `wp3_bench.py` | FFT with reused plans; envelope ≤ 2× spectrum; ONNX Conv / LSTM ≤ 3× ONNX Runtime (W3) |
| Honest splits | pytest | Hydraulic and Learner use time / group splits; numbers match the docs |
| UI | selftest | Undo / redo round trip per edit kind; cursors and export; import of WAV / MAT; batch; report file written; no fan controls on C-MAPSS |
| Live | selftest `--qnx` | `set` changes a threshold on the target without a redeploy; bad data on the target raises the safe state |

## 4. Cut order

If a wave runs late, cut from the end of this list first. Everything above U19 stays.

U30 → U28 → U26 → U24 → U22 → U27 → U23 → U13 → U21 → U25 → U20 → U19

## 5. Definition of done: Stable 2.0

The acceptance list of [PRO_GAP_ANALYSIS.md](process/PRO_GAP_ANALYSIS.md) Section 6, and:

- No allocation in the loop for any built-in block, on Windows and QNX.
- Baselines correct for any offset; bad data never suppresses an alarm.
- Every published number states its protocol; no random split where neighbouring samples are
  near-duplicates.
- RUL band coverage ≥ 85 % on the synthetic fleet; early-life RUL error at most half of today's.
- ONNX Conv / LSTM within 3× of ONNX Runtime; trees and dense nets no slower than today.
- All gates of Section 3 green on the v2.0.0-rc tag.

## 6. Progress

### Wave 1 — v1.9.0 (done 2026-11-22)

| Item | Result |
|---|---|
| U05 | Log file with rotation, minidump on a crash and a report at the next start, error badge in the status bar, File → Preferences |
| U01 | Welford update in z-score, EWMA, CUSUM and RUL; learned spread exact at 1e8 ± 1e-3 (was 3,400× too large) |
| U02 | Engine stops non-finite outputs and counts bad steps; runtime safe-state cause *bad data* (`--safe-bad-data`); board scenario `sensor_glitch`; fuzz tests found and fixed two ONNX loader crashes |
| U03 | `dsp::RealFft` with a patched pocketfft (caller scratch); spectrum and envelope allocate nothing; spectrum 10.1 → 6.4 µs, envelope 40.8 → 24.9 µs at N = 1024; envelope via a real Hilbert pair; optional spectrum averaging |
| U04 | `tests/unit/test_alloc.cpp`: every built-in block, 0 allocations per step, on Windows and QNX |
| U06 | Hydraulic project on held-out blocks of 50 cycles: cooler, valve, pump 100 %, accumulator 80.8 % (was 98.2 % on a random split) |
| U07 | Learner tests on unseen segments (automatic for recordings with two or more segments per label) or on the last 30 % of each segment |
| U08 | One run state (status bar shows the target's connection only); KPI tiles wrap to two lines with tooltips; data-flow tooltips; inspector minimum width and scroll to top; contrast: faint text ≥ 4.9:1, input borders 3.3:1 |
| U09 | Run options and fault controls only for pipelines on the virtual board; table pipelines plot steps |
| U10 | Undo / redo through the project (quick edits of one setting are one step); copy, paste, duplicate blocks |

### Wave 2 — v1.10.0 (done 2026-11-22)

| Item | Result |
|---|---|
| U18 | FIR from 64 taps by overlap-save FFT: 129 taps on 1024 samples 79 → 17.7 µs, SciPy parity 1.5e-15, no allocation |
| U16 | `features.time` extended set (skewness, peak-to-peak, shape / impulse / clearance factors); `features.spectral` (centroid, spread, entropy, flatness, roll-off) |
| U17 | `features.velocity`: ISO 20816 velocity RMS (mm/s) from the acceleration spectrum, zones A–D and a zone-D event |
| U11 | Plot cursors with Δx, 1/Δx and statistics between them, peak and harmonic markers, PNG / SVG / CSV export, copy |
| U12, U13 | Import of CSV / text, WAV and MATLAB v5 (also compressed) with channels, units and sample rate; drag and drop; all channels on one plot; tested on generated files and a real CWRU file |
| U14 | Batch run over a folder, baseline per file, results table and CSV |
| U15 | Run report as HTML (images inline) or PDF |
| U23 | Bearing band from spectral kurtosis over the whole recording, scored above its median: CWRU inner race 4.0–5.0 kHz (score 1.43), healthy bearing 0.49; the raw maximum had picked a narrow tone of the healthy bearing, so windows are limited to 16–128 samples |

### Wave 3 — v1.11.0 (done 2026-11-22)

| Item | Result |
|---|---|
| U19 | `prognosis.rul` `method = bayesian`: conjugate linear model from the onset, a prior learned from a fleet of run-to-failure files (Batch run → **Learn RUL prior**). Fleet of 6, early estimates: median error 0.14 (least squares 0.44), p90 0.37 (2.64), 80 % band coverage 0.85 (0.75); learned rate 0.00822 for a true 0.00833 |
| U20 | Learner **Rank by**: health indicator (Coble–Hines monotonicity, Spearman trendability, prognosability) or without labels (Laplacian score) |
| U21 | ONNX kernels about 3× faster (Windows: CNN 301 → 91.5 µs, LSTM 672 → 145.5 µs); `onnx --profile` per node; loader hardened against eight more damaged-file cases found by fuzzing 324,000 models |
| U25 | Live tuning of tunable parameters between steps: Live page **Tune while running**, TCP `set`, `/dev/signallab/ctl` and `DCMD_SIGNALLAB_SET`, `signallab-ctl set`; refused with a reason when not tunable |
| U27 | `source.udp` (float32 or text, datagrams of any size, paces the loop, timeout = sensor timeout, garbage = bad data), `signallab-runtime stream` replays a recording over UDP, `live --board none`; file replay in real time by the timer |
| U22 | `detect.mahalanobis` `estimator = mcd`: FastMCD with deterministic starts, consistency correction and reweighting; with 14 % faulty frames in the baseline the mean stays within 0.15 σ (classical: 0.7 σ off) |
| U24 | ONNX `ConvTranspose`; SKAB Conv-AE recipe (`project_skab_convae.py`, tutorial 8, Start page): F1 0.77, 33 / 34 anomalies, MAR 6.9 % (T² 33 %), FAR 55 % (T² 26 %); C++ = PyTorch to 3.5e-7 |
| U29 | VM script in the package, About with versions and licences, `.slproj` association per user and projects opened from the command line, CI workflow for the portable core and the Python tests |

### Wave 4 — v1.12.0 (done 2026-11-23)

| Item | Result |
|---|---|
| U26 | `analysis.order_track` (angle resampling with the measured speed, cubic interpolation: an order holds its amplitude within 0.001 % while the speed doubles), `analysis.tsa`, `features.gear` (FM0, FM4, NA4, M6A; FM4 2.5 healthy → 43 with a cracked tooth); waterfall and order map in Last run; example `fan_orders`: the 1x line stays at order 1.000 through the protective slow-down |
| U28 | Step markers (`trace_logi` 100/101) in the QNX loop; Studio's Timing trace: `tracelogger` for 2 s, the `.kev` read without the SDP (same counts as `traceprinter`), one step on the CPUs with its wake-up latency and work |
| U30 | Light theme (tokens with WCAG AA text, Preferences, `--light`); accessible names for all 260 controls (checked by the selftest); `analysis.speed_estimate` without a tachometer (0.08 % of the plant speed, the tach 1.6 %); Learner model search within time and size limits; editing on the data-flow diagram (connect by dragging, disconnect, duplicate, remove, undo) |
