# Projects on real data

SignalLab's fan and board are simulated. These projects run SignalLab on public data from real
machines and real test rigs, with the protocol of each data set and the numbers next to
published ones. In every project:

- the data is downloaded by `python/tools/get_project_data.py` (or `get_ims_data.py`) to
  `Documents\SignalLab\data` (the Documents folder Windows reports, also a redirected one, as
  in Studio; another folder with the environment variable `SIGNALLAB_DATA`, which the
  `project_*.py` scripts read as well, or with `--out DIR` for `get_project_data.py` and
  `--csv-dir DIR` for `get_ims_data.py`); it is not part of the repository. The downloaded
  archives are kept in `D:\datasets\<project>`: on a PC without a D: drive, set
  `SIGNALLAB_DATASETS` to another folder (`get_ims_data.py`: `--dir DIR`);
- the features, scores and predictions are computed by SignalLab's C++ engine
  (`signallab-runtime`), the same code that runs on QNX 8.0; Python trains the models and
  computes the metric with its published definition (`python/tools/project_*.py`);
- the result is in `docs/projects/<project>.json`, and Studio's selftest computes it again
  inside Studio from the data and checks that it is the same; with `--qnx` it also compares
  the model outputs of Windows and QNX;
- the example pipeline opens from the Start page (*Projects on real data*).

| Project | Data | Model in the pipeline | Result |
|---|---|---|---|
| Bearing run to failure | NASA IMS test 2 | Mahalanobis on envelope and time features | alarm 67 h before the failure ([REAL_DATA.md](REAL_DATA.md)) |
| Turbofan remaining life | NASA C-MAPSS FD001 | LSTM (PyTorch → ONNX) | RMSE **14.7** cycles on the 100 test engines |
| Hydraulic test rig | UCI #447 | GBM / LDA per component (ONNX) | cooler, valve, pump **100 %**, accumulator **80.8 %** on held-out blocks of cycles |
| Water-pump test rig | SKAB v0.9 | T² with a learned limit | **33 of 34** anomalies found; see the caveats |
| Water-pump test rig, in time | SKAB v0.9 | 1-D conv autoencoder (PyTorch → ONNX) on 60 s windows | F1 **0.77**, 33 of 34 found, misses 6.9 % of the anomalous seconds |

## Turbofan remaining life (NASA C-MAPSS FD001)

**Data.** A. Saxena, K. Goebel, D. Simon, N. Eklund, *Damage Propagation Modeling for Aircraft
Engine Run-to-Failure Simulation*, PHM08, Denver, 2008; NASA Prognostics Data Repository
([data.nasa.gov](https://data.nasa.gov/dataset/cmapss-jet-engine-simulated-data), U.S.
Government Works). FD001 is 100 training engines run to failure and 100 test engines whose
record stops before the failure, with their true remaining useful life (RUL).

**Pipeline** `examples/cmapss_rul.slpipe.json`: `source.table` plays one engine's cycles
(one step = one flight; **Group** = the engine), `features.window` keeps the last 30 cycles of
14 sensors, `ml.onnx` runs the LSTM, `detect.threshold` raises *maintenance due* below 30 cycles.

![Turbofan remaining life: the LSTM's prediction falling as engine 31 wears](images/studio_cmapss.png)

**Protocol** (the usual one for FD001): the 14 sensors that change (s2, s3, s4, s7, s8, s9, s11,
s12, s13, s14, s15, s17, s20, s21); min-max scaling from the training data, inside the model;
training targets capped at 125 cycles; windows of 30 cycles; each test engine scored at its last
recorded cycle. LSTM with 64 units and a small dense head, 35 epochs, seed 0.

| Model | RMSE | RMSE, true RUL capped at 125 | PHM08 score |
|---|---|---|---|
| LSTM (ONNX) | **14.74** | 13.51 | 375 |
| Ridge regression on the same window (ONNX) | 17.17 | 15.95 | 457 |

Published FD001 results are about 13–19 RMSE depending on the model and on the preprocessing
(e.g. an LSTM at 14.9, the deep LSTM of Zheng et al. at 16.1, 1-D CNNs at 17–19; see the
comparative study [arXiv:2604.27234](https://arxiv.org/abs/2604.27234)). They are not directly
comparable unless the protocol matches; ours is stated above. SignalLab's interpreter and ONNX
Runtime agree to 5e-6 (relative) on the 100 last windows.

## Hydraulic test rig (UCI)

**Data.** N. Helwig, E. Pignanelli, A. Schütze, *Condition monitoring of a complex hydraulic
system using multivariate statistics*, I2MTC 2015; UCI Machine Learning Repository #447
([doi:10.24432/C5CW21](https://doi.org/10.24432/C5CW21), CC BY 4.0). 2205 load cycles of 60 s;
the states of the cooler (3), valve (4), internal pump leakage (3) and hydraulic accumulator (4)
are varied over the cycles.

**Pipeline** `examples/hydraulic.slpipe.json`: 11 sensors (pressures PS1–3, motor power EPS1,
flows FS1–2, temperature TS1, vibration VS1, cooling efficiency and power CE, CP, system
efficiency SE), each read with `source.rows` (one line = one cycle), five time-domain features
each (`features.time`), merged into 55 features, one `ml.onnx` classifier per component. The
100 Hz sensors are averaged to 10 Hz when the data is prepared, to keep them small.

**Protocol.** The rig repeats each combination of states for a median of 10 consecutive
cycles, and neighbouring cycles are nearly identical. A random split therefore puts near-copies
of the test cycles into training and overstates accuracy. Held out are whole **blocks of 50
consecutive cycles**: every block whose index ends in 2, 5 or 8, which is 30 % of the cycles
(650), spread over the whole run. Per component a gradient-boosting classifier and an LDA (the
method of the original paper) are trained. The one with the better 5-fold cross-validation
**over training blocks** goes into the pipeline. Both are reported on the held-out blocks.

| Component | In the pipeline | Accuracy | GBM | LDA |
|---|---|---|---|---|
| Cooler | LDA | **100 %** | 100 % | 100 % |
| Valve | LDA | **100 %** | 99.5 % | 100 % |
| Pump leakage | LDA | **100 %** | 88.8 % | 100 % |
| Accumulator | GBM | **80.8 %** (125 of 650 wrong) | 80.8 % | 86.0 % |

On held-out blocks the accumulator is the hard part, and LDA generalises better than gradient
boosting (86.0 % against 80.8 %). Cross-validation on the training blocks chose GBM, and the
choice is not changed after looking at the test blocks.

**Earlier protocol.** Up to v1.8 the cycles were split at random. With that split the
accumulator reached 98.2 %; that figure was optimistic for the reason above
([ALGORITHM_ANALYSIS.md](ALGORITHM_ANALYSIS.md) §6.5).

The C++ classifiers give exactly ONNX Runtime's labels on all 2205 cycles.

## Water-pump test rig (SKAB)

**Data.** I. Katser, V. Kozitsin, *Skoltech Anomaly Benchmark (SKAB)*, Kaggle 2020
([doi:10.34740/KAGGLE/DSV/1693952](https://doi.org/10.34740/KAGGLE/DSV/1693952),
[github.com/waico/SKAB](https://github.com/waico/SKAB)). A water circulation rig with a pump:
vibration, current, voltage, pressure, temperatures and flow at 1 Hz; 34 experiments with a
labelled anomaly each (valve closures, leaks, rotor imbalance, cavitation, …). GPL-3.0: the projects use
the files from your disk; the full data set is not distributed. The Windows installer carries one
experiment of it (`valve1/1.csv`) for the P-01 demo, with its licence and notice
([THIRD_PARTY_NOTICES.md](../THIRD_PARTY_NOTICES.md)).

**Pipeline** `examples/skab_pump.slpipe.json`: `source.table` (one row = one second), Hotelling's
T² (`detect.mahalanobis`) of the 8 sensors, and on the score: `detect.limit`, a limit learned
from the baseline (4/3 × the 99.9 % quantile, the rule of SKAB's own notebooks), the same limit
with a 5 s alarm delay, and EWMA and CUSUM charts. Everything learns from the first 400 s of each
experiment (`--fit 400`; the blocks behind T² learn in a second stage).

**Protocol** (SKAB's): in each experiment the first 400 rows train, the rest test; TP, FP, TN,
FN are summed over the test rows of all experiments.

| Detector | F1 | FAR | MAR | Anomalies found | Median delay | False-alarm episodes |
|---|---|---|---|---|---|---|
| T² + learned limit | 0.70 | 26.5 % | 33.4 % | 33 / 34 | 22 s | 243 |
| same, 5 s alarm delay | 0.70 | 26.0 % | 33.5 % | 29 / 34 | 57 s | 19 |
| EWMA of T² | 0.75 | 68.2 % | 4.4 % | 34 / 34 | 0 s | 207 |
| CUSUM of T² | 0.72 | 86.9 % | 0.8 % | 34 / 34 | 0 s | 65 |
| every point an anomaly | 0.70 | 100 % | 0 % | 34 / 34 | 0 s | 33 |

SKAB's leaderboard (outlier detection, F1): Conv-AE 0.78, T²+Q 0.76, T² 0.66, Isolation Forest
0.29.

**Caveats, stated plainly.** About 54 % of SKAB's test rows are labelled anomalous, so a detector
that flags everything already reaches F1 0.70. Point-wise F1 alone says little here; FAR and
the event columns matter. The rig drifts (it warms up) after the 400 training seconds, so charts
that learn the score's spread from them (EWMA, CUSUM) alarm almost all the time. T² with the
learned limit finds 33 of the 34 anomalies, a median 22 s after they start, but flickers around
its limit. A 5 s alarm delay, a standard alarm-management setting chosen before looking at the
results, cuts the false-alarm episodes from 243 to 19 and misses 5 anomalies. Nothing was tuned
on the test rows.

### Temporal anomalies: a 1-D convolutional autoencoder

**Pipeline** `examples/skab_convae.slpipe.json`: `source.table`, `features.window` (the last 60
seconds of the 8 sensors), `ml.onnx` running a convolutional autoencoder, and `detect.limit` on
its reconstruction error (the same 4/3 × 99.9 % rule), also with a 5 s delay. The architecture
follows SKAB's own Conv-AE notebook: two strided `Conv1d` layers (32 and 16 channels), three
`ConvTranspose1d` layers back. `python/tools/project_skab_convae.py` trains one model per
experiment on its first 400 seconds (standardisation inside the model, 10 % of the training
windows for early stopping, fixed seeds), exports it to ONNX, runs the pipeline in
`signallab-runtime` and checks that the C++ scores equal PyTorch's (largest relative difference
3.5e-7 over all experiments). The score is causal: the window that ends at the current second.

| Detector | F1 | FAR | MAR | Anomalies found | Median delay | False-alarm episodes |
|---|---|---|---|---|---|---|
| Conv-AE + learned limit | 0.77 | 54.9 % | 6.9 % | 33 / 34 | 0 s | 158 |
| same, 5 s alarm delay | 0.77 | 54.2 % | 7.5 % | 33 / 34 | 4 s | 25 |

It reaches the F1 of SKAB's leaderboard Conv-AE (0.78) and misses far fewer anomalous seconds
than T² (6.9 % against 33 %). Its false alarm rate is twice T²'s: the windows of the drifting rig
after the training seconds look new to a model that saw only 400 of them. The leaderboard's
Conv-AE marks a point anomalous only when all the windows that contain it are, which uses up
to a minute of future data; the causal score here cannot. Inference: 220 µs per step on
Windows, for a step of one second.

## Plant 07: the live demos

Two assets of a fictional plant ("Plant 07") on the real data above, built for the tutorials
"Before the Breakdown" and "The Silent Sensor" (`python/tools/make_plant07.py` writes them;
each has a completed pipeline and a starter with the signal path only).

**M-01, motor bearing** (`examples/plant07_m01_bearing.slpipe.json`, no machine learning). The
NASA IMS bearing replayed live at its recorded 20 kHz from `ims_m01_scenario.csv`
(`get_ims_data.py --scenario`): 30 snapshots of the healthy start (hours 5-10), 20 of early
damage (hours 96-99) and 20 of advanced damage (hours 157-160), 71.7 s. Envelope (2-8 kHz) and
the energy in the BPFO band (225-245 Hz); two `detect.limit` blocks learned from the 290 healthy
frames: early warning at 2× (yellow LED, GPIO22) and critical at 6× (red LED GPIO17, buzzer
GPIO27, motor drive PWM from 83.3 % to 40 %), each raised after 3 frames. On the whole run, with
limits learned causally from the first 3 hours, the early warning comes 68.3 h and the critical
level 57.8 h before the end of the test, without a false alarm before hour 85, for any factor
from 1.5 to 12 (measured 2026-11-25 by running the same blocks with the runtime over the
whole test, `ims_test2_bearing1.csv`).

**P-01, water pump** (`examples/plant07_p01_pump.slpipe.json`, machine learning). SKAB valve1/1
streamed row by row over UDP (`source.udp_rows`, Studio's data feed) at 10 rows/s, 10× the
recorded rate; the 1-D conv autoencoder above scores the last 60 rows. The advisory limit is 4/3
× the 0.999 quantile of the first 400 rows, raised after 5 rows over it: over the 34 experiments
it keeps F1 0.77 and cuts the false-alarm episodes from 158 (raised at once) to 25. It is an
experimental maintenance advisory (yellow LED) and does not change the pump. The safe state
comes only from the runtime's rules: one row with a NaN (`"runtime": {"safe_bad_data": 1}`) and
a sender silent for 1 s (`timeout_s`). On the QNX target the advisory, the bad data and the
sensor timeout come as on Windows, and the decisions are the same, step by step.

**Licences.** NASA IMS: U.S. Government work, from the NASA Prognostics Data Repository. SKAB:
GPL-3.0. SignalLab downloads both to your disk (Documents\SignalLab\data); the full data
sets are not distributed. The Windows installer carries the two excerpts the demos replay (the
M-01 scenario from IMS test 2 and SKAB `valve1/1.csv`), with their notices
([THIRD_PARTY_NOTICES.md](../THIRD_PARTY_NOTICES.md)).

## Reproducing

```bat
.venv\Scripts\python python\tools\get_project_data.py          :: C-MAPSS, SKAB, UCI hydraulic
.venv\Scripts\python python\tools\get_ims_data.py              :: NASA IMS (1 GB download); the run: docs/REAL_DATA.md
.venv\Scripts\python python\tools\get_ims_data.py --scenario   :: the M-01 live replay of Plant 07
.venv\Scripts\python python\tools\make_plant07.py               :: the Plant 07 pipelines
.venv\Scripts\pip install -r python\requirements-examples.txt --index-url https://download.pytorch.org/whl/cpu
.venv\Scripts\python python\tools\project_cmapss.py            :: trains, runs signallab-runtime, writes docs/projects
.venv\Scripts\python python\tools\project_hydraulic.py
.venv\Scripts\python python\tools\project_skab.py
.venv\Scripts\python python\tools\project_skab_convae.py      :: the 1-D conv autoencoder (PyTorch)
build\windows-release\signallab-studio.exe --selftest --qnx    :: the same numbers inside Studio, and Windows = QNX
```
