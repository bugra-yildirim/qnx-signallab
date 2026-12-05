# Professional-tool gap analysis (v1.8.0, 2026-11-22)

What SignalLab needs before it can stand next to the tools engineers already use, and what the
stable release must contain. Based on the v1.8.0 build, its 17 page screenshots, a run of the
release ZIP in a stripped environment, a code audit, and the public documentation of comparable
products.

## 1. Summary

- **Ahead already:** design → real-time deployment on QNX in one tool, Windows = QNX
  verification of every output, ONNX and Python-trained models in a C++ real-time loop with no
  runtime dependencies, safety (safe states, board watchdog), QNX-native service with least
  privilege, tutorials that are tested automatically.
- **Behind:** the everyday basics of a desktop engineering tool. No undo, few file formats, no
  plot cursors or measurements, no export of plots or reports, no log file or settings dialog,
  and a UI that still assumes the fan demo in places where the project has nothing to do with a
  fan.
- **Recommendation:** a *Pro Pack* phase of about 9–10 working days before v1.9 (Section 7),
  then v1.9 Coder as planned. Stable 2.0 is defined in Section 6.

## 2. Method

| Step | What was done | Limits |
|---|---|---|
| A. UI / UX | All 17 screenshots (2000×1200) reviewed against purpose, hierarchy, consistency, copy, accessibility and states; theme tokens measured for WCAG contrast | Screenshots, not a hands-on session; keyboard-only use and 125/150 % scaling not tested |
| B. Comparison | Public documentation of MATLAB Predictive Maintenance Toolbox (Diagnostic Feature Designer), Signal Analyzer, Simulink external mode, Edge Impulse, ST NanoEdge AI Studio, NI FlexLogger / DIAdem, Simcenter Testlab, Dewesoft X, PlotJuggler, QNX Momentics System Profiler | Vendor documentation, no hands-on use of those tools |
| C. Install | Release ZIP extracted to an empty folder; runtime and Studio started with only `C:\Windows` on `PATH` (no Qt, no Python) | Windows Sandbox is not installed, so the user profile (registry settings, Python venv, SSH key) was not clean |
| D. Engineering | Code size, tests, error handling, logging, file formats, repository hygiene | No profiling or fuzzing run yet |

## 3. Comparison

✓ = present, ◐ = partial, – = absent (other products: according to their documentation).

| Capability | SignalLab 1.8 | MATLAB PdM / Signal Analyzer | Edge Impulse / NanoEdge | NI FlexLogger / DIAdem | Testlab / Dewesoft | PlotJuggler |
|---|---|---|---|---|---|---|
| Import formats | ◐ CSV, JSON | ✓ many, MAT | ✓ CSV, WAV, JSON, CBOR, Parquet + CSV wizard | ✓ TDMS + DataPlugins | ✓ | ✓ CSV, rosbag, … |
| Multi-member data set, batch processing | – | ✓ ensembles, generated function | ✓ | ✓ | ✓ | – |
| Plot cursors, measurements, peaks | – | ✓ two cursors, statistics, peaks | ◐ | ✓ | ✓ | ◐ |
| Rotating machinery (orders, waterfall) | ◐ order amplitudes, envelope | ✓ | – | ◐ | ✓ order maps, waterfall | – |
| Automatic features and ranking | ◐ supervised ranking | ✓ supervised, unsupervised, prognostic | ✓ | – | – | – |
| Automatic model search under resource limits | ◐ compare 4 blocks | ◐ | ✓ EON Tuner / benchmark of many combinations | – | – | – |
| Bring your own model | ✓ ONNX, own interpreter | ✓ | ✓ | – | – | – |
| Deploy to a real-time target | ✓ QNX, SCHED_FIFO | ✓ Embedded Coder | ✓ C++ library | ◐ | – | – |
| Change parameters on the running target | – | ✓ external mode | – | ✓ | ✓ | – |
| Host = target verification, output by output | ✓ **unique** | ◐ PIL/SIL | ◐ | – | – | – |
| Safety: safe states, watchdog | ✓ | ◐ | – | ◐ | – | – |
| Reports | – | ✓ generated scripts, exports | ◐ | ✓ DIAdem reports | ✓ | – |
| Undo / redo, layouts | – | ✓ | ✓ | ✓ | ✓ | ✓ saved layouts |
| Kernel trace / timing analysis | ◐ pidin, priority experiment | – | – | – | – | – |

QNX Momentics System Profiler covers kernel event traces (`.kev`, context switches, message
passing); SignalLab could capture a `tracelogger` trace of its own loop and show it (P2).

## 4. Findings

### 4.1 UI / UX (A)

**Must fix**

1. **The status contradicts itself.** The sidebar says *Not running* while the status bar says
   *Live on QNX* (Start, Target, Learner, Compare). Users trust the status line on a monitoring
   tool; make both read from one run state.
2. **Fan-specific controls on projects without a fan.** On C-MAPSS (turbofan table data) the
   Pipeline page still offers *Run on Windows (simulated board)*, *Inject imbalance 0.50 g at
   15 s*, and the x axis says *s* for engine cycles; the Live toolstrip always shows Imbalance /
   Bearing / Wear. Show fault and board controls only when the pipeline uses the virtual board;
   take the time unit from the source.
3. **Input fields are hard to see.** Field borders against panels are 1.25:1 (`border`) and
   1.62:1 (`borderStrong`); WCAG 1.4.11 asks 3:1 for component boundaries. `faint` text is
   2.8–3.4:1 (needs 4.5:1) and is used for disabled buttons and captions. Raise `border` for
   inputs and `faint`.
4. **Truncated text.** Live KPI tiles (*anomaly score · ala…*, *inject a fault to me…*),
   data-flow nodes (*Mahalanobis ano…*, *GPIO output · GPI…*), the Learner table (*Fault
   classifier (random …*), the block inspector cut at the right edge when the Python editor is
   open, and the ONNX inspector losing its heading when scrolled. Wrap or elide with tooltips,
   widen the tiles, give the inspector a minimum width.

**Should fix**

5. **Three navigation systems and duplicate buttons.** Toolstrip tabs, the page list and the
   Browser dock together take ~340 px before any content; Live has Stop and Acknowledge both in
   the toolstrip and on the page, fault buttons in the toolstrip and in *Fault scenarios*.
   Keep one place per action; Browser closed by default on small screens.
6. **Browser clutter.** Recordings are listed by timestamp names with no search, grouping or
   rename.
7. **Plots lack engineering basics.** No y-axis titles with units (only a small unit label),
   no cursors, no export.
8. **Empty states.** The Target page shows a large empty log box when idle.
9. **Pipeline editing.** Blocks are edited in a list; the data-flow diagram is read-only. Users
   of Simulink-like tools expect to select and connect on the diagram (planned for v2.x).
10. **Inspector needs scrolling** to reach Settings on blocks with a long description.

**Nice to have**

11. Light theme (reports, printing, bright labs). 12. Accessible names on custom widgets (none
are set today). 13. Even column widths in Compare's timing table.

**Works well:** one token-based theme applied consistently; every page states its purpose in
one line; Compare's verdict banner; Learner's confusion matrix and Python = C++ column; the pin
header; the Live KPI tiles as a concept.

### 4.2 Install (C)

- The ZIP runs without Qt or Python on `PATH`: `signallab-runtime run` and all 16 Studio
  screenshots worked from the extracted folder.
- README part B tells ZIP users to run `scripts\qnx-vm.cmd build`, but the ZIP has no
  `scripts` folder; the QNX VM can only be built from a clone.
- No installer, no Start-menu entry, no file association for project files, executables are
  not code-signed (SmartScreen warns on downloaded EXEs), no About dialog listing versions and
  licences.

### 4.3 Engineering (D)

- About 30k lines (C++ core 8.3k, Studio 14.3k, runtime 1.7k, Python 3.1k). Tests: 56 doctest
  cases plus parity tests, 16 pytest tests, 143 Studio self-test checks (179 with QNX). File
  formats are versioned (`signallab.project/1`, `pipeline/1`, `model/1`, `catalog/1`).
- **No log file and no crash handler**; most errors go only to the in-app console (one
  `QMessageBox` warning in Studio). A user cannot send a log after a failure.
- **No undo/redo** anywhere (`QUndoStack` unused).
- **No CI.** Builds and tests run only on this PC. A public repository is expected to show a
  passing build.
- **Untrusted-input parsers without fuzzing:** ONNX (protobuf), JSON pipelines/models, CSV.
- No `.clang-format` / `.clang-tidy`.

## 5. Gap list

| Id | Gap | Priority | Effort (days) |
|---|---|---|---|
| G1 | Undo / redo, copy / paste / duplicate blocks | P0 | 1 |
| G2 | Import: WAV, MATLAB `.mat` (v5), drag and drop, import dialog (columns, sample rate, units, channels) | P0 | 1.5 |
| G3 | Plot tools: two cursors with Δt / Δf and statistics between them, peak and harmonic markers, export PNG / SVG / CSV, copy | P0 | 1.5 |
| G4 | Run report: self-contained HTML (print to PDF) with pipeline, plots, metrics, Windows = QNX, timing | P0 | 1 |
| G5 | Log file, crash handler, errors surfaced to the user, Preferences dialog (Python, SDP, target, SSH key) | P0 | 1 |
| G6 | Generic UI: board / fault controls only for board pipelines; time unit from the source | P0 | 0.5 |
| G7 | UI must-fix items 1, 3, 4 | P0 | 0.5 |
| G8 | Distribution: VM scripts in the ZIP, About dialog, project file association | P0 | 0.5 |
| G9 | Batch run over a folder of recordings, results table, CSV export | P1 | 1 |
| G10 | Change block parameters on the running target (command + `devctl`), without redeploying | P1 | 1 |
| G11 | Unsupervised and prognostic feature ranking (monotonicity, trendability, prognosability) | P1 | 0.5 |
| G12 | Fuzz / robustness tests for the ONNX, JSON and CSV loaders | P1 | 0.5 |
| G13 | Multi-channel recordings (x / y / z) with units | P1 | 1 |
| G14 | Generic live source: UDP stream and file replay | P1 | 1 |
| G15 | CI (GitHub Actions) for the portable core and tests | P1 | 0.5 |
| G16 | Waterfall / order map, kurtogram | P2 | 1.5 |
| G17 | Automatic model search with latency and memory limits | P2 | 2 |
| G18 | `tracelogger` capture of the loop and a timing view | P2 | 1.5 |
| G19 | Editing on the data-flow diagram; light theme; accessible names | P2 | 3+ |

## 6. Stable 2.0 definition

**Contains:** G1–G8 (P0) and G9, G10, G11, G12. About 10.5 days.

**Acceptance:**

- Every destructive edit can be undone; no action exists only in the console.
- A WAV or MAT file can be dropped on the window and analysed without editing it first.
- Every plot has units, two cursors and export; every run can produce a report.
- After a failure, a log file exists that names the cause.
- A project that does not use the virtual board shows no fan or board controls.
- All text and component boundaries meet WCAG AA contrast; no clipped labels at 1280×800.
- A new user can go from the ZIP to a running QNX target following the README alone.
- All existing gates stay green: CTest, pytest, self-test (and `--qnx`), QNX tests, Windows =
  QNX comparison.

**Not in 2.0:** G13–G19 (roadmap after submission), except G15 if the repository goes public
before the deadline.

## 7. Proposed schedule

| Phase | Dates | Content |
|---|---|---|
| Pro Pack 1: usability | 23–26 Nov | G7, G6, G1, G3 |
| Pro Pack 2: data and reports | 27–30 Nov | G2, G4, G9 |
| Pro Pack 3: reliability and live | 1–3 Dec | G5, G10, G11, G12, G8 |
| v1.9 decision | 4 Dec | as planned |
| v1.9 Coder | 5–7 Dec | as planned |
| Buffer, RC, submission | 8–14 Dec | as planned |

If time runs short, cut from the bottom of the Pro Pack: G12, G11, G10, G9.

## Sources

- [Diagnostic Feature Designer](https://www.mathworks.com/help/predmaint/ref/diagnosticfeaturedesigner-app.html),
  [ensembles and generated functions](https://www.mathworks.com/help/predmaint/ug/generate-a-matlab-function-in-diagnostic-feature-designer.html)
- [Signal Analyzer measurements](https://www.mathworks.com/help/signal/ug/measure-signals.html),
  [sharing analysis](https://www.mathworks.com/help/signal/ug/share-analysis.html)
- [Simulink external mode](https://www.mathworks.com/help/rtw/ug/external-mode-simulations-for-parameter-tuning-and-signal-monitoring.html)
- [Edge Impulse](https://docs.edgeimpulse.com/docs/concepts/edge-ai-fundamentals/what-is-edge-impulse),
  [uploader formats](https://docs.edgeimpulse.com/docs/tools/edge-impulse-cli/cli-uploader)
- [NanoEdge AI Studio](https://wiki.st.com/stm32mcu/wiki/AI:NanoEdge_AI_Studio)
- [NI FlexLogger](https://ni.com/en/shop/data-acquisition-and-control/flexlogger.html),
  [DIAdem](https://www.ni.com/en/shop/data-acquisition-and-control/application-software-for-data-acquisition-and-control-category/what-is-diadem.html)
- [Simcenter Testlab](https://plm.sw.siemens.com/en-US/simcenter/physical-testing/testlab),
  [Dewesoft order tracking](https://dewesoft.com/blog/dewesoftx-2021-5-released)
- [PlotJuggler](https://docs.ros.org/en/rolling/p/plotjuggler/)
- [QNX System Profiler](https://qnx.com/developers/docs/8.0/com.qnx.doc.ide.userguide/topic/sysprofiler_tool.html)
