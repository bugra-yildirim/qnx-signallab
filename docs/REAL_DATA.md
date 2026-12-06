# Real data: a bearing run to failure (NASA IMS)

SignalLab's fan, faults and board are simulated. To show that the same pipeline works on a
real machine, this page runs it on a public run-to-failure recording.

**Data.** J. Lee, H. Qiu, G. Yu, J. Lin and Rexnord Technical Services (2007). IMS, University
of Cincinnati. *Bearing Data Set*, NASA Prognostics Data Repository, NASA Ames Research Center
([data.nasa.gov/dataset/ims-bearings](https://data.nasa.gov/dataset/ims-bearings), U.S.
Government Works).

**The test.** Four Rexnord ZA-2115 bearings on a shaft at 2000 rpm under a radial load,
accelerometers sampled at 20 kHz. Test 2 recorded one second every 10 minutes, from
2004-02-12 10:32 to 2004-02-19 06:22: 984 snapshots, 164 hours. It ended with an **outer race
failure of bearing 1**.

The data is not in the repository. Prepare it with:

```bat
.venv\Scripts\python python\tools\get_ims_data.py --dir "%USERPROFILE%\datasets\ims"
```

- downloads `IMS.zip` (1.06 GB) to the `--dir` folder (without `--dir`: `D:\datasets\ims`)
- extracts test 2
- writes `Documents\SignalLab\data\ims_test2_bearing1.csv` (16 MB): the first 2048 samples
  (0.1 s) of every snapshot of bearing 1

Studio finds the file by its name, wherever it is listed in the data folders.

## The pipeline: `examples/ims_bearing.slpipe.json`

```
rec (Recording, 2048 samples, one frame every 600 s)
 ├─ env (Envelope spectrum, band 2–8 kHz) ── bpfo (Band power 225–245 Hz) ─┬─ features ── anomaly (Mahalanobis) ── alarm (threshold 8)
 └─ stats (RMS, peak, crest, kurtosis, std) ──────────────────────────────┘
                                             bpfo ── rul (exponential trend, failure at 0.005)
```

- **Snapshot recordings.** `frame_interval_s = 600` tells the engine that one frame stands for
  10 minutes. Trends and the remaining useful life are therefore in real hours, and Studio
  plots the run in hours.
- **Baseline.** Only the first frames are used: 20 by default, i.e. the first 3 hours of the
  test. Nothing in the pipeline was tuned on the failure: the alarm threshold (8) is the one
  of the simulated example, and the BPFO band follows from the bearing geometry.

## What it shows

Measured with SignalLab (Studio's selftest checks the first two lines on every run):

| | |
|---|---|
| Anomaly alarm (Mahalanobis on BPFO band power, RMS, kurtosis) | **97.0 h**, i.e. **67 h before the end of the test**. No alarm in the healthy part: the largest score before 85 h is 6.4, the threshold 8. With a 100-frame baseline: 95.8 h. |
| Envelope spectrum | a line at 234 Hz (BPFO about 236 Hz) appears at about 95–100 h and stays; before that only noise |
| RMS of the raw signal | 0.07–0.08 g until 90 h, about 0.11 g from 105 h, 0.18 g at 158 h. It moves later and less than the envelope line, which grows about 10-fold at the defect frequency. |
| Learner, healthy (0–80 h) vs outer race (100–160 h) | Isolation Forest, k-NN distance and PCA monitor all separate the two perfectly on the test frames: AUC = 1.000 |
| Remaining useful life | maintenance due from 97 h. The estimate is **conservative**: at 100 h it predicts 34 h when 64 h were left, and after about 120 h the defect amplitude already crosses the failure level at times, so RUL drops to 0 long before the end. |

### Why the RUL is conservative, and why it stays that way

On this bearing the defect amplitude does not grow smoothly. It jumps when the spall forms, then
rises and falls by a factor of 3–6 between snapshots (1e-3 to 6e-3). An exponential trend fitted
over a day of such data extrapolates too steeply.

We report this instead of tuning the failure level to the known end of the test. A level picked
that way would only fit this one recording.

For maintenance the conservative direction is the safe one: the warning comes early, not late.
Better prognosis on real data (smoothed health indicators, models learned from several
run-to-failure tests) is on the roadmap.

## Limits

One bearing and one test. The Learner's labels (healthy before 80 h, defect after 100 h) are
chosen knowing the outcome; they show that the features separate the states, not that a
detector would have been set up that way in advance. Only the 0.1 s excerpt of each 1 s
snapshot is used, to keep the recording small.
