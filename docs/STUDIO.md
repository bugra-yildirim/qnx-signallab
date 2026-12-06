# SignalLab Studio

SignalLab Studio is the Windows application of QNX SignalLab (Qt 6 Widgets). It uses the
same C++ blocks as the QNX runtime, so a pipeline tried on Windows is the pipeline that runs
on QNX.

```bat
scripts\build-windows.cmd windows-release
build\windows-release\signallab-studio.exe
```

Studio opens on the Start page with the `fan_monitor` example loaded. **File → Open example**
lists every pipeline in `examples/` (`fan_live` is the simpler z-score version); **File → Save**
writes a project (`*.slproj`: pipeline with its pins and safe states, learned baseline,
recording).

Pages: Start, Workspace, Pipeline, Filter design, Pins, Learner, Live, Compare, QNX, Target.

New to Studio? **Help → Tutorials** (F1) walks you through it step by step (see
[Tutorials](#tutorials)).

## Window

The layout follows engineering workbenches (`docs/adr/001-ui-shell.md`):

- **Toolstrip** (top): the File, Edit, View and Help menus and four tabs of grouped actions. The tab
  follows the page; double-click a tab (or Ctrl+F1) to collapse the toolstrip.
  - HOME: New, Open, Save · Run, Deploy, Simulate, Stop · Compare · Demo, Tutorials · Browser, Console
  - PIPELINE: Validate, Data flow, Pins · Learn · AI: Train, ONNX, Edit code, Python · Run, Deploy
  - ANALYZE: open a recording · filter design · spectrogram on or off
  - LIVE: Deploy, Simulate, Stop · Acknowledge · faults (imbalance, bearing, wear, sensor
    stall, repair) · Kill runtime · Record · QNX threads and the priority test
- **Navigation** (left): the pages grouped as Design, Run and Setup, `Ctrl+1` to `Ctrl+9`. At
  the bottom: the target's state and the run's state (running, alarm, safe state).
- **Browser** (Ctrl+B): the project, example pipelines, recordings (examples and your own),
  the block catalogue (double-click adds a block), learned models and targets.
- **Console** (Ctrl+J): the messages of every page in one list: runs, deployment, live
  events, warnings.
- On a 1280×720 screen the toolstrip starts collapsed and the Browser hidden. Your layout is
  kept between sessions.
- **Edit**: Undo (Ctrl+Z) and Redo (Ctrl+Y) of every pipeline edit (adding, removing, moving,
  renaming blocks, settings, wiring); quick successive changes of one setting are one step.
  On the Pipeline page, Copy block (Ctrl+C), Paste block (Ctrl+V, after the selected block, with
  a new id) and Duplicate block (Ctrl+D). Text fields keep their own shortcuts.
- **File → Preferences** (Ctrl+,): Python interpreter, QNX target settings, appearance (dark or
  light, applied at the next start; `--light` / `--dark` override it), the log folder, reset of
  the window layout.
- **Accessibility**: every control has an accessible name for screen readers (a buddy label,
  the label in front of it, its group, dock or tab, or a name of its own for the drawn views:
  plots, maps, the data-flow diagram, the pin header, the key-figure tiles with their value as
  the description). The selftest checks all of them (260 controls, none unnamed); the light
  theme's text colours meet WCAG AA contrast.

![The light theme](images/studio_light.png)
- **File → Export report** (Ctrl+Shift+E): an HTML (self-contained) or PDF report of the
  project: the pipeline and what was learned, the last run with its plot and alarms, the live
  run's indicators, the Windows = QNX comparison with per-block timing, the Learner's results.
- **Errors** are also counted in the status bar (✗ N errors) until the console is opened.
- **Log**: every console line and Qt warning goes to
  `%LOCALAPPDATA%\SignalLab\SignalLab Studio\logs\studio-YYYYMMDD.log` (kept 14 days). If
  Studio crashes it writes a crash dump there and says so at the next start.

The look comes from one set of tokens (colours, type, spacing) and SignalLab's own line icons
(`docs/adr/002-theme-tokens.md`).

## Pages

### Start

The examples as cards (one click opens one in the pipeline editor), the recently opened or
saved projects, the **projects on real data** (NASA IMS bearing, NASA C-MAPSS turbofan, UCI
hydraulic rig, SKAB pump rig; see [PROJECTS.md](PROJECTS.md)), the **tutorials** with your progress, the state of the QNX target, shortcuts to
the pages, and the **guided demo**:
about two minutes with captions, on QNX 8.0 or on the Windows simulator, that walks through the
recording, filter design, pipeline, a live run with faults, the safe states and the
Windows/QNX comparison, then returns to the Start page.

![Start](images/studio_start.png)

### Workspace

Open a CSV recording (a `# fs=<Hz>` comment sets the sample rate), or **File → Import recording**
(Ctrl+I, or drop a file on the window): CSV / text with any separator and an optional time
column, WAV (PCM 8–32 bit, float) and MATLAB `.mat` (v5 / `-v7`, also compressed; `-v7.3` is
HDF5 and refused with a hint). The import dialog lists the channels with their ranges; choose
channels, names, units and the sample rate. The result is a SignalLab recording in
`Documents\SignalLab\data` (`# fs=` and `# units=` lines), which the pipeline's
`source.recording` plays on Windows and QNX. **All channels** shows every channel at once; the
unit labels the axes. **Suggest bearing band** finds the band where impacts stand out (spectral
kurtosis over the whole recording, windows of 16–128 samples, scored above its median) and can
set it on the pipeline's envelope block (undoable).

**Every plot** (right-click): cursor A (Ctrl+click) and B (Shift+click) with Δx, 1/Δx and the mean,
RMS, min and max of each series between them; the five highest peaks; harmonics of cursor A;
copy the image, save it as PNG or SVG, save the data as CSV.

 At start Studio opens
`examples/recordings/fan_bearing_wear.csv`, a recording of the simulated fan in which a bearing
starts to wear. The upper plot shows the
whole signal; the **spectrogram** below it shows how the spectrum changes over time (512-sample
Hann segments, 50 % overlap, amplitude in dB) and follows the zoom of the signal plot: in the
example recording the running-speed line drops when the fan is slowed down and the bearing's
harmonics appear around the 1.2 kHz resonance as the wear grows. The lowest plot is the
amplitude spectrum (Welch, Hann, 50 % overlap) of the **visible range**, with RMS, peak, crest
factor, kurtosis and dominant frequency below. Mouse wheel zooms, drag pans, double-click
resets, hovering reads values.

![Workspace](images/studio_workspace.png)

### Pipeline

- **Block catalogue** (left): every block grouped by category; double-click adds it after the
  selected block, inputs are wired automatically to the latest compatible output.
- **Blocks** (middle): run order; up/down/remove.
- **Settings** (right): generated from the block's parameter description (ranges, units,
  options, help text). Changed settings are applied with **Save** (and when another block is
  selected, a run starts, the page is left or the project is saved), not at every keystroke.
  Inputs are chosen from compatible outputs of the other blocks; choosing the output of a block
  further down moves the block below it (with the blocks that depend on it), and outputs that
  would make a loop are not offered.
- The pipeline is validated after every change, with the same engine that runs on QNX.
- **Learn baseline** learns the fittable blocks (e.g. z-score) from healthy data on the
  simulated board. **Run on Windows** runs the pipeline on the simulated board, optionally
  injecting an imbalance at a chosen time, and plots any output with alarm intervals shaded
  (**Last run** tab). Spectrum outputs are kept too and shown as a **waterfall** (amplitude in dB
  over time and frequency); the spectrum of an order-tracked signal is an **order map**, whose
  axis is in orders of the shaft speed, so a line that follows the speed stays straight.
- **Threshold from healthy data**: with a threshold block selected after a run, Studio takes
  the block's monitored value in the healthy part of the run (before the injected fault and
  before any alarm) and suggests 1.5 × its largest value, rounded to two digits; **Apply
  suggestion** writes it into the block. For `fan_monitor` it suggests about 6 for the
  Mahalanobis score (the example uses 8).
- **Data flow** tab: the pipeline as a diagram, blocks in columns by their distance from the
  sources, coloured by category, with the pin of each hardware block; the wires of the
  selected block are highlighted, and clicking a block selects it. **Editing on the diagram**:
  drag from one block onto another to connect them (the compatible output and input are
  matched; with several, a menu asks which; if the target runs earlier, it moves below the source;
  a connection that would make a loop is refused); the context menu disconnects an input,
  duplicates or removes a block; Delete removes the selected one. Every change can be undone.

![Order map of the simulated fan through the protective slow-down](images/studio_orders.png)

- **AI blocks in Python** (catalogue group AI): ready-made anomaly detectors (Isolation Forest,
  PCA monitor, k-NN distance) and a fault classifier, each with a trained model. **Train**
  collects frames of the block's input on the simulated board, trains the block's Python code
  in a separate Python process, and checks the model in the C++ engine against Python
  (`Python = C++ ✓`). **Edit code** opens the Python editor; **Copy to my blocks** makes your
  own version. Python only runs here; the model runs in C++ on QNX. See
  [PYTHON_BLOCKS.md](PYTHON_BLOCKS.md).

![AI blocks in Python](images/studio_ai.png)

- **ONNX models** (PIPELINE → **ONNX**, or **BLOCKS → AI** in the Browser for the shipped
  examples): a model trained anywhere (PyTorch, Keras, scikit-learn, MATLAB) becomes an
  `ml.onnx` block after the selected block. Studio reads every operator and shape on import
  and refuses what SignalLab cannot run, with the node and the reason. The **ONNX model**
  panel shows the model; **Check against ONNX Runtime** runs it on frames of its input from
  the simulated board, in SignalLab's C++ interpreter and in ONNX Runtime, and shows
  `ONNX Runtime = SignalLab C++` with the largest difference and the time per frame. The model
  travels inside the pipeline to QNX. See [ONNX.md](ONNX.md).

![ONNX model: a PyTorch 1-D CNN on raw vibration frames](images/studio_onnx.png)

Pipelines fed by a recording (e.g. `ims_bearing`) play the whole file when run. Snapshot
recordings (`frame_interval_s`) are plotted in hours.

![Real data: NASA IMS bearing, alarm 67 hours before the failure](images/studio_ims.png)

![Pipeline](images/studio_pipeline.png)

![Data flow](images/studio_flow.png)

**Batch run…** (Pipeline page): the pipeline over every recording in a folder. Its file
source (`source.recording`, `source.table` or `source.rows`) reads each file in turn; optionally
the baseline is learned from the first frames of each file. One row per file: steps, alarms, the
first alarm, the last remaining useful life and the largest value of each scalar output; export
as CSV. **Learn RUL prior** uses the folder as a fleet of run-to-failure recordings: it fits the
degradation of every file from its onset and sets `prognosis.rul` to `method = bayesian` with
that prior, so the remaining life of a new machine is sound from its first degraded points.

### Learner

Compares AI blocks on labelled data and puts the best one into the pipeline:

- **Data**: labelled segments, either simulator scenarios (board commands, fan duty) or time
  ranges of recordings, which then replace the pipeline's sensor. Presets: *Simulated fan
  faults* (healthy, imbalance, bearing at 83 % and 40 % duty) and *IMS bearing* (real data,
  healthy 0–80 h vs outer race 100–160 h; see [REAL_DATA.md](REAL_DATA.md)).
- **Features from**: the pipeline output the models learn from (e.g. `features.out`).
- **Train and compare**: test data are either **unseen segments** (the last segment of each
  label is held out whole: another recording, bearing or unit) or **the last 30 % of each
  segment**, in time order. *Automatic* uses unseen segments for recordings with two or more
  segments per label, because neighbouring frames of one recording are similar and a split
  inside it is optimistic ([ALGORITHM_ANALYSIS.md](ALGORITHM_ANALYSIS.md) §6.4). The status
  line says which was used. Every ticked AI block is trained in Python and tested in the C++
  engine that runs on QNX. The results table shows accuracy, F1, AUC (anomaly detectors), µs per frame, model size
  and the Python = C++ check.
- **Tabs**: the confusion matrix, the two best features against each other (training filled,
  test hollow), and a ranking of the features. **Rank by** chooses how: *separates the labels*
  (Fisher score), *health indicator* (for run-to-failure segments: monotonicity, trendability
  and prognosability of Coble and Hines, which features make a good degradation trend) or
  *without labels* (Laplacian score: features that keep the local structure of the data).
- **Use in pipeline** adds the selected block, with the model trained here, after the block
  its features come from.
- **Search models**: every ticked AI block with its default settings and with each numeric
  setting halved and doubled (within its range), at most five variants per block, each trained
  and tested like the others. A result fits when its C++ time per frame and its model size are
  within the limits next to the button; the best that fits is selected (classifiers by F1,
  detectors by AUC, then the faster), results outside the limits are greyed. **Use in pipeline**
  keeps the settings the model was trained with.
- **Thresholds**: anomaly detectors use the model's own decision threshold when it has one
  (scikit-learn's for an isolation forest). Otherwise the threshold is the largest normal
  training score plus half its distance from the median.

![Learner](images/studio_learner.png)

### Filter design

Butterworth (IIR, order 1–8) or window-method FIR (Hamming, 3–4095 taps), low-, high- or
band-pass. Shows the magnitude and phase response, the -3 dB frequencies and the delay in the
pass band, and applies the filter to the Workspace recording (before / after in time and as a
Welch spectrum). **Add to pipeline** inserts the filter after the block selected on the
Pipeline page; **Edit / Update selected filter** load and write back a filter block. The
designer calls the same `signallab::dsp` code as the filter blocks, so the response shown is
the response that runs on QNX.

![Filter design](images/studio_filters.png)

### Pins

The Raspberry Pi header with every pin the pipeline uses (accelerometer on I²C GPIO2/3, fan
tach GPIO23, fan PWM GPIO18, the GPIO outputs) and a table in which the GPIO of each output
and its **safe state** ("on loss of control") are chosen. Conflicts (two blocks driving one
pin, or an output on a pin another block reads) are listed; the engine refuses such a
pipeline, on Windows and on QNX.

![Pins](images/studio_pins.png)

### Live

**Run on** chooses the QNX 8.0 target (VirtualBox) or the Windows simulator.
**Deploy and run**:

1. writes the pipeline (with the learned baseline) to a file,
2. QNX: installs the programs if they are missing, restarts the virtual board, copies the
   pipeline and the files it reads (the recordings and tables of `source.recording`,
   `source.table` and `source.rows`, to `/data/signallab/data`; a file already there with the
   same size is not copied again) and starts `signallab-runtime live` at the configured
   `SCHED_FIFO` priority (learning the baseline on the target first if the project has none),
3. connects to the runtime on TCP 5170 and shows:
   - the last vibration frame and its spectrum,
   - the anomaly score with the alarm threshold, or, in a pipeline with learned limits
     (`detect.limit`), the monitored value with every limit on it (e.g. warning and critical);
     the fan speed and the remaining useful life when the pipeline has them; alarm intervals
     shaded,
   - processing time per frame, frame timing deviation, deadline misses, the alarm reaction
     time measured on the board's clock,
   - six **key figures**: health (the anomaly score against the alarm threshold; with learned
     limits the monitored value as a multiple of the lowest limit, 1.00× = at the limit), remaining
     useful life with its range, alarm reaction time measured on the board's clock, safety
     state (normal, **SAFE STATE** with its cause, or the board watchdog), loop time and
     deadline misses, timing deviation,
   - an **event timeline** under the plots: faults, each alarm raised and cleared (by block,
     e.g. `ALARM raised: warning`), safe states, maintenance due, watchdog, all with their time;
     the same events go to the Console. **Export events…** saves every event of the run (not
     only those still on the timeline) as CSV: `t_s` (run time), `time` (wall clock), `kind`
     (info, fault, alarm, safe, good) and `event`,
   - the connection: Studio, the runtime (QNX 8.0 or Windows) and the board, with the links
     moving while frames arrive and the frame rate,
   - the **Virtual Industrial I/O Board** (`signallab-vboard`) with live pin states on its
     Raspberry Pi pin header (alarm LED GPIO17, buzzer GPIO27, fan PWM GPIO18, tach GPIO23,
     accelerometer on I²C GPIO2/3).

**Fault scenarios** (only for a pipeline with the simulated fan, an accelerometer or
tachometer source; otherwise the box is **Safety test** with the watchdog test alone) change
the simulated plant: imbalance, bearing defect, wear rate and wear
growth (exponential degradation for the RUL demo), **sensor stall** (the accelerometer stops
delivering data: the runtime's sensor timeout puts the outputs into their safe state), fan
duty, repair. **Kill runtime (watchdog test)** kills `signallab-runtime` on QNX with SIGKILL and
shows the board's watchdog bringing the outputs into their safe state on its own.
**Acknowledge** releases a latched alarm and leaves the safe state. **Record sensor** saves the
full-resolution accelerometer stream to `Documents\SignalLab\recordings` and opens it in the
workspace.

**Data feed** appears for a pipeline with a `source.udp_rows` block: it plays the sender
side, the rows of a recorded table sent over UDP with sequence numbers (docs/PROTOCOL.md), to
the target the pipeline runs on, at the block's rate. The table comes from the pipeline's
`replay` section (`{"table": "skab/valve1/1.csv", "speedup": 10}`, looked up like a recording)
or **Table…**; its columns are matched to the block's channels by name. **Start feed**,
**Stop sending** (the sensor goes silent: sensor timeout), **Inject NaN** (the next row carries
a NaN in its first channel: bad data) and **Loop**; every action is an event on the timeline.
Start the run first: `start_timeout_s` lets the runtime wait for the first row.

**Tune while running** lists the tunable parameters of the running pipeline (alarm thresholds,
hysteresis and delays, learned-limit factors, chart limits, RUL warning). **Apply** changes one
on the target between two steps, without a redeploy, and keeps the new value in the project;
the runtime refuses parameters that are not tunable and says why.

![Live on QNX](images/studio_live_qnx.png)

### Compare

Runs the project's pipeline on the Windows build and on QNX with the same simulated board and
fault scenario (`signallab-runtime run --board sim --trace`), in simulated time, so both
process exactly the same samples, and compares every output step by step: values compared,
largest difference, difference relative to the output's range, and a verdict (bit-identical,
agree within rounding, different). The plot overlays the two platforms for any output, and a
second table lists the processing time of each block on both. Before running, Studio checks
that the target runs exactly the local QNX build (`bin/build.id`) and installs it otherwise.

A banner states the verdict ("WINDOWS = QNX · 13 of 13 outputs agree").

![Compare](images/studio_compare.png)

### QNX

What runs on the target: the SignalLab threads with their scheduling policy and priority
(`pidin`; `rt-loop` runs the pipeline, `telemetry` and `control` below it, `dev-signallab` serves
`/dev/signallab`, `resmgr` is the virtual board); **the runtime as a QNX service**: its
`/dev/signallab/health` line, `signallab-ctl status` (a `devctl()` on the runtime) and
`pidin users` / `abilities` showing that it runs as `qnxuser` with only the priority ability
(**Acknowledge via devctl** acknowledges a latched alarm through that path, without Studio's
connection; [ADR-009](adr/009-qnx-device-and-privileges.md)); and the system log of the SignalLab programs (`slog2info`: start, board
commands, alarms, safe-state transitions, watchdog). **Priority under load** runs the project's
pipeline twice on the target while busy threads at a fixed `SCHED_FIFO` priority load the CPU:
once with the loop above the load (no deadline is missed) and once below it (the loop gets no
CPU for the length of the load, and the board watchdog puts the outputs into their safe state).
With the simulated fan (an accelerometer source) a rotor imbalance is injected too and the
alarm reaction is measured; a pipeline on recorded data (a recording or table source, e.g.
`plant07_m01_bearing`) runs with its learned values and its files copied to the target, and
nothing is injected.

**Timing trace** (tab next to the experiment): **Capture 2 s** runs QNX's system profiler
(`tracelogger`, kernel calls and interrupts filtered out) on the target while a run is live,
copies the trace back and reads it in Studio, without the SDP's trace library. The runtime marks
each step of its loop with two user events (codes 100 and 101), so the view shows one step on
the CPUs: when `rt-loop` became ready (its sensor data arrived), when it ran, when the step was
done, and which other threads had each CPU. The summary gives the wake-up latency (ready →
running), the work after the wake-up, the loop's CPU time per step, preemptions and CPU
changes; **Slowest step** jumps to the worst one. **Open .kev…** reads a saved trace
(a `.kev` file captured before).

![QNX](images/studio_qnx.png)

### Target

A chain of status lights shows each link from this PC to the program on the target (Windows,
VirtualBox, QNX over SSH, virtual board, runtime version); if the VM runs but SSH does not
answer, it points at the Windows hypervisor. Address, SSH key, VirtualBox VM name, `VBoxManage.exe`, folder of the QNX builds, runtime
priority and baseline length. **Start VM / Stop VM** use VirtualBox; **Check** shows the VM
state, QNX version and installed SignalLab version; **Install / update programs** copies the
QNX builds of `signallab-runtime`, `signallab-vboard` and `signallab-load`. Settings are stored
per machine.

**Create QNX target…** builds a new target from the QNX SDP on this PC. It first lists what is
needed, each with what was found or what to do: VirtualBox, its host-only adapter (the address
must be in its network), the Windows hypervisor off, QNX SDP 8.0 with `mkqnximage`, the QNX
builds of the SignalLab programs, the OpenSSH client, the SSH key (**Create key** makes one
with `ssh-keygen -t ed25519`), a VM name VirtualBox does not have yet, an address nothing answers
on, and an empty VM folder without spaces (`Documents\SignalLab\qnx_vm\<name>`). **Create
target** then runs `mkqnximage` (2 CPUs by default: on VirtualBox more virtual CPUs make the
loop's timing worse; 1 GB; 512 MB for `/data`, room for recordings and runs), removes an old SSH
host key of the address from `known_hosts`, starts the VM, restarts it once if sshd lets nobody
in on the first boot, installs the programs and makes the new VM the target of this page. The
log shows every step. `signallab-studio --create-target NAME [--target-ip IP] [--data-mb MB]
[--vm-folder DIR]` does the same without the window.

![Target](images/studio_target.png)

## Tutorials

Studio teaches itself. A tutorial runs in the **Tutorial** panel next to the page: each step
explains what to do, the part of the window to use is highlighted (the rest is dimmed), and the
step completes by itself once you did it. **Do it for me** performs the step; **Back** and
**Next** move freely. Progress is kept per tutorial.

| Tutorial | You will | Needs |
|---|---|---|
| Your first pipeline | open fan_live, learn the baseline, catch an injected fault, run it live | – |
| Design a filter on a recording | find the bearing band in a recording, design a band-pass, add it | – |
| An AI block written in Python | add an Isolation Forest block, read its code, retrain it, run it in C++ | Python |
| Compare AI blocks with the Learner | train three AI blocks on labelled faults, compare, use the best | Python |
| Bring your own ONNX model | import a PyTorch 1-D CNN, check it against ONNX Runtime, run it | Python |
| Turbofan remaining life with an LSTM | the C-MAPSS project: table source, window, LSTM, check, run | Python, C-MAPSS data |
| Anomalies in time with a Conv autoencoder | SKAB pump rig: 60 s windows, a PyTorch Conv-AE, learned limit, run | Python, SKAB data |
| Deploy to QNX and catch a fault | run on QNX 8.0, inject a fault, look at the threads | QNX target |

Open them from the Start page (*Learn*), **Help → Tutorials** or the HOME toolstrip.

![A tutorial step: the Learn baseline button highlighted](images/studio_tutorial.png)

Each tutorial is one Markdown file in `examples/tutorials/` (format in
[ADR-007](adr/007-tutorials.md)). The same text, without the step settings, is in
[docs/tutorials](tutorials/index.md) for reading outside Studio. The selftest runs every tutorial
with **Do it for me** and checks that each step completes, so a tutorial cannot silently drift
from the user interface.

## Command-line switches

| Switch | Use |
|---|---|
| `--smoke` | load the example, validate, run briefly on the simulated board, exit (CTest `studio_smoke`) |
| `--screenshots DIR [--qnx]` | drive every page through a real scenario and save PNGs (documentation) |
| `--selftest [--qnx]` | automated UI test: every page used as a user would, checks printed, exit code 1 on failure (CTest `studio_selftest` without `--qnx`) |
| `--make-example-models` | retrain the shipped AI blocks (`examples/blocks/*.model.json`) on `fan_monitor`'s features |
| `--make-example-onnx` | train the example ONNX models (`examples/models/*.onnx`) with PyTorch on data from the simulated board (needs `python/requirements-examples.txt`) |
| `--demo [--qnx] [--demo-grab DIR]` | the guided demo (as on the Start page), exits at the end; `--demo-grab` saves a frame every 10 s |
| `--export-codelabs DIR` | write the tutorials as Markdown codelabs (`docs/tutorials` is generated this way) |
| `--qnx-experiment` | run only the QNX page's priority experiment with `fan_monitor` and print both runs (development) |
| `--light` / `--dark` | the light or dark theme, whatever the preference |

A `.slproj` project or a `.slpipe.json` pipeline given on the command line opens at start.
**Help → Open .slproj files with SignalLab Studio** associates projects with this Studio for
the Windows user (no administrator rights), so a double-click opens them. **Help → About**
lists the versions (Studio and runtime, Qt, pipeline format, ONNX opsets) and the licences.

Screenshots and self-tests run without dialogs and leave the recent-projects list alone.
