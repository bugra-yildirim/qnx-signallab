# Changelog

## 2.0.0 — hackathon update (6 December 2026)

The same version number; the GitHub release v2.0.0 contains these changes.

**Plant 07 demos** ([PROJECTS.md](docs/PROJECTS.md#plant-07-the-live-demos))
- Two assets on real data for the tutorials "Before the Breakdown" (M-01, NASA IMS bearing,
  envelope and BPFO energy with a warning and a critical limit, no machine learning) and "The
  Silent Sensor" (P-01, SKAB pump over UDP, Conv-AE advisory; bad data and a silent sender bring
  the safe state): `examples/plant07_*.slpipe.json`, completed and starter, written by
  `python/tools/make_plant07.py`; `get_ims_data.py --scenario` writes the M-01 replay.

**Runtime**
- `source.udp_rows`: rows of several channels over UDP with sequence numbers (duplicates, late
  and malformed datagrams rejected, gaps counted as lost rows); `start_timeout_s` lets the
  runtime start before the sender; `stream --rows` is the sender.
- Pipeline-level safety settings: a top-level `runtime` object (`safe_bad_data`, `safe_misses`,
  `sensor_timeout_s`, `watchdog_ms`); the command line wins.
- `live` resolves relative paths as `run` does (files next to the pipeline).
- A step that comes late counts every release it skipped as a deadline miss.
- A pipeline fed by a stream arms the board watchdog with its first step.
- `detect.limit` can latch (`latch`): once raised it stays raised until acknowledged.

**Formula block**
- `features.formula`: a value computed with a formula over the input's values (feature names,
  `[names with spaces]`, `x`, `x0`, `x1`, ...): arithmetic, comparisons, `and`/`or`/`not`, `abs`, `sqrt`, `exp`, `log`,
  `min`, `max`, `clamp`, `if` and more; parsed once with errors that say where, evaluated without
  allocating; the same on Windows and on QNX. Its `alarm` output is active while the value is
  not 0.

**Studio: findings of a user trial**
- Pipeline page: block settings are applied with **Save** (or when another block is selected, a
  run starts, the page is left or the project saved), not at every change, which re-checked the
  whole pipeline and re-read its recordings each time.
- An input can take the output of a block further down: the block moves below it (with the blocks
  that depend on it); on the data-flow diagram a connection can be dragged either way; a loop is
  refused.
- Target page: **Start VM** says when the Windows hypervisor is on (QNX hangs at boot then) and
  offers to discard a saved state VirtualBox refuses to resume; the status says it too.
- Live page: the project that **Deploy and run** sends is shown next to it.
- Pipeline page: the up/down buttons do not move a block above a block it takes data from.
- Live page: the fan's fault scenarios show only for a pipeline on the simulated fan, also before
  a run.
- Data feed: **Start feed** always starts at the first row of the table; without a run waiting for
  the rows it does not start and says why (and the runtime's wait for the first row).

**Studio**
- Live page: a **Data feed** for `source.udp_rows` pipelines (start, stop sending, inject NaN,
  loop); **Export events…** as CSV; alarm events by block; learned limits drawn on the plot;
  plots the pipeline has nothing for are hidden.
- Deploy to QNX copies the recordings and tables the pipeline reads (once).
- Target page: **Create QNX target…** builds the QNX 8.0 VirtualBox target with the QNX SDP on
  this PC (checks what is needed, `mkqnximage` with 2 CPUs and 512 MB for `/data`, first boot,
  programs installed) and makes it the target; `--create-target` does it without the window.

**Documentation**
- Codelab *From Desktop to Edge* (`docs/codelab`): a QNX 8.0 target with `mkqnximage`, the bearing
  and pump demos live on QNX, the watchdog and priority, a rule of your own with the Formula block,
  and a QNX program of your own built with `qcc` that talks to the running loop through
  `devctl()` (`examples/qnx/plant_watch.c`), with its connection and the runtime's channels in
  `pidin`; a troubleshooting page, a clean-up section and links to the QNX documentation.
- The Studio tutorials as pages moved from `docs/codelabs` to `docs/tutorials`, so that
  `docs/codelab` is the one codelab.
- README: what SignalLab is in its first lines, a section for the judges (video, codelab, QNX
  code, how to try it) and the submission video.
- Devpost text, gallery and architecture image (`docs/devpost`), the video script; Studio's
  `--story` mode (maintainer tool) plays the codelab for its pictures and the video.
- Installer: the licence page adds the terms of the QNX components (`installer/QNX_EULA.txt`).
- QNX timing results are no longer published in the repository (the QNX non-commercial licence
  does not allow publishing performance evaluations of QNX without BlackBerry's approval): the
  README says what to check on your own target; the measurement logs, the timing values in the
  screenshots and the example QNX trace are out. The README states the QNX version, target and
  toolchain at a glance and lists the Plant 07 demos; THIRD_PARTY_NOTICES lists the demo data
  the installer carries.

**Installer**
- `scripts\installer.cmd` builds `SignalLab-<version>-setup.exe` (Inno Setup 6): per user
  without administrator rights (or for all users), Start menu entries, uninstaller, and the
  Plant 07 demo data (NASA IMS excerpt, SKAB valve1/1 with its licence) in `examples\data`.
- Studio started from its own folder (Start menu) works in `Documents\SignalLab`, so runs can
  write their files also when SignalLab is installed for all users.
- QNX page: the priority experiment runs pipelines on recorded data too (M-01).
- Live page: the health figure of a pipeline with learned limits is the monitored value as a
  multiple of its lowest limit; the fan's fault scenarios appear only with the simulated fan
  (otherwise a **Safety test** box with the watchdog test); the board is named **Virtual
  Industrial I/O Board**.
- Plant 07 examples: M-01's limits latch; P-01's board watchdog is 1.5 s, so a silent sender
  is the runtime's sensor timeout (1 s) first.

## 2.0.0 — Stable (25 November 2026)

The first stable release: everything of 1.x, checked end to end by an independent
verification phase and with every finding fixed
([VERIFICATION_REPORT.md](docs/process/VERIFICATION_REPORT.md)).

**Safety and the real-time loop**
- A board-watchdog trip during a run is a safe state of its own ("board watchdog tripped");
  `ack` re-arms the watchdog and leaves it; a step that comes more than a period late counts as
  a deadline miss.
- `live` checks every option (port, priorities against the system's `SCHED_FIFO` range,
  timeouts, watchdog longer than the frame period, the user to run as) before anything starts,
  and refuses to run a loop without its real-time priority.
- Control port: a second client is told the port is busy; `stop` ends the run at once on
  Windows; `--bind` limits the port to one interface; the missing authentication is documented.
- `run` and `validate` refuse unready blocks (an AI block without its model, an unfitted
  detector) as `live` does.

**Correct results**
- Mahalanobis distance independent of feature units; a baseline with fewer frames than
  features is refused.
- The shaft-speed estimate no longer locks onto half the speed after speed changes.
- Decimal-comma recordings are read (`;` or tab separated) or refused with a hint, never
  misread.
- The ONNX interpreter checks every kernel and tensor shape (0 AddressSanitizer reports over
  324,000 damaged models).

**Windows and Studio**
- Paths with any letters (ç ğ ı ö ş ü …) and long paths work (UTF-8 manifest).
- Workspace and Learner fit 1280×720; Alt+F/E/V/H and F10 open the menus; numbers use a
  decimal point in every regional format; an opened example is not marked as changed.
- Accessibility: every Live button and every pin-table cell has its own name; the light
  theme's status colours reach 4.6:1.
- `signallab-studio --version / --help`, `signallab-runtime --help`.

**Setup**
- One install path for the Python tools, PyTorch included; the data scripts use the same
  Documents folder as Studio (`SIGNALLAB_DATA`, `--out`) and recover from interrupted downloads.

## 1.x (20–23 November 2026)

| Version | Contents |
|---|---|
| 1.12.0 | Rotating machinery (order tracking, TSA, gear metrics), QNX timing trace, light theme, tacho-less speed, model search, diagram editing |
| 1.11.0 | Bayesian RUL with a fleet prior, health-indicator ranking, fast ONNX kernels, live tuning, UDP source, robust Mahalanobis (MCD), Conv autoencoder recipe |
| 1.10.0 | Plot cursors and export, WAV / MAT import, multi-channel recordings, batch runs, HTML report, extended features, ISO 20816 velocity, FFT-based FIR |
| 1.9.0 | Exact baselines, bad-data safe state, allocation-free FFT core, crash log and preferences, honest data splits, undo / redo |
| 1.8 | The runtime as a QNX service (`/dev/signallab`), least privilege |
| 1.7 | Projects on real data: NASA C-MAPSS, UCI hydraulic, SKAB |
| 1.6 | ONNX models in the real-time loop, control charts |
| 1.5 | Tutorials in Studio and as codelabs |
| 1.4 | Learner (compare AI blocks), NASA IMS bearing run to failure |
| 1.3 | Python and AI blocks: design in Python, run in C++ on QNX |
| 1.2 | Workbench shell: toolstrip, navigation, browser, console |
| 1.1 | README, Windows package, guided demo |
| 1.0 | Predictive-maintenance blocks, safety, filter design, pins, Windows / QNX comparison |
| 0.2–0.5 | Engine and block SDK, virtual board and real-time loop, Studio |
