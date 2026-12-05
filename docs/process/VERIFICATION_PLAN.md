# Verification and validation phase: plan

Status: plan, revised 2026-11-23. Baseline: `v1.12.0` (commit `d41b8d5`). Window: before the
release candidate (RC, 10–11 December).

## 0. Purpose and ground rules

Every function of SignalLab is tried again, every example and project is rebuilt from its
documentation and its data, and every published number is reproduced. The phase finds defects
and gaps; it does not fix them.

- **No product code changes.** Fixes come in a separate fix phase, after this phase's report.
  Test aids (scripts, harnesses, sanitizer builds) live outside the product sources, in a
  `verification/` folder or the scratch area, and are not shipped.
- **Frozen baseline.** Tests run on a clean clone of tag `v1.12.0`, not on the working tree.
  Results that come from the working tree are marked as such.
- **Everything is recorded.** Each check produces a pass, a fail or a "blocked" entry with
  its evidence in the findings log (§5). An observation that is not a defect (an idea, an
  unclear text) is logged too, marked as a note.
- **Same conditions on both platforms.** Windows results are compared with QNX results
  wherever the feature runs on both.
- **Downloads and installs need approval first** (§3.3). Nothing is installed during
  planning.
- **The current setup is backed up first and kept** (V−1). Nothing of it is deleted; the new
  environments are created next to it. Every change to the computer is listed in §9.

## 1. Approach and sources

The structure follows the content of a software verification and validation plan (IEEE 1012)
and the test documentation of ISO/IEC/IEEE 29119-3 (test plan, test logs, a test completion
report with deviations, blockers and residual risks). The techniques are the ones that the
safety standards recommend for software of this kind (IEC 61508-3, Annex A/B: boundary values,
static analysis, error seeding, performance and stress tests) and the ones the specific parts
of SignalLab need:

| Part | Technique | Why |
|---|---|---|
| DSP, features, detectors | Reference comparison (NumPy/SciPy), metamorphic relations | Exact answers exist for DSP; for ML and detectors the oracle is often unknown, so relations between related runs replace it ([Machine learning testing survey](https://arxiv.org/pdf/1906.10742), [METTLE](https://arxiv.org/pdf/1807.10453)) |
| Parsers (ONNX, pipelines, CSV/WAV/MAT, `.kev`) | Fuzzing, boundary values | Damaged files must be refused, never crash |
| ONNX interpreter | ONNX backend node tests | The official conformance suite of each operator ([ONNX Backend Test](https://onnx.ai/onnx/repo-docs/OnnxBackendTest.html)) |
| C++ code | Static analysis, AddressSanitizer, coverage | [MSVC AddressSanitizer](https://devblogs.microsoft.com/cppblog/addresssanitizer-asan-for-windows-with-msvc/comment-page-4), clang-tidy, cppcheck, [OpenCppCoverage](https://github.com/OpenCppCoverage/OpenCppCoverage/wiki/FAQ) |
| Real-time loop on QNX | Latency and jitter from the system profiler, fault injection, soak test | Timing must be validated on the target, not only in simulation (NASA software assurance guidance, [SWEHB](https://swehb.nasa.gov/x/NAH7)); QNX's [System Profiler](https://qnx.com/developers/docs/8.0/com.qnx.doc.ide.userguide/topic/sysprofiler_analyzing_kernel.html) measures READY → RUNNING latency; [`showmem`/`pidin mem`](https://qnx.com/developers/docs/6.6.0.update/com.qnx.doc.neutrino.utilities/topic/s/showmem.html) sampled over hours find slow leaks |
| Studio (Qt Widgets) | Scripted UI walk-through, exploratory sessions, accessibility tools | [Qt accessibility testing](https://wiki.qt.io/Qt_Accessibility_Testing): Accessibility Insights and NVDA disagree at times, so both are used; [pywinauto](https://pywinauto.readthedocs.io/en/latest/contents.html) (UIA) for repeatable UI steps |
| Real-data projects | Reproduction under the published protocol, leakage review | C-MAPSS results depend on the RUL cap, normalisation, window and seed ([engrXiv preprint](https://engrxiv.org/preprint/download/8145/13229/11468)); CWRU splits leak bearings ([arXiv 2509.22267](https://arxiv.org/pdf/2509.22267)) |
| Package | Clean-machine run | Missing DLLs show only on a machine without the developer tools ([Windows Sandbox](https://learn.microsoft.com/en-us/windows/security/application-security/application-isolation/windows-sandbox/windows-sandbox-overview)) |
| Exploration | Session-based test management | Charters "explore X with Y to discover Z", 60–90 min sessions, debrief ([charter checklists](https://arxiv.org/pdf/1704.00988)) |

## 2. Scope

**In scope**: the C++ core (35 blocks, engine, SDK, DSP, ONNX and ML interpreters), the runtime
(`run`, `live`, `stream`, `onnx`, `validate`, `blocks`, `info`, `smoke`), the QNX programs
(`signallab-vboard`, `signallab-ctl`, `signallab-load`, `/dev/signallab`), Studio (10 pages, all
toolstrip actions, menus, dialogs, 8 tutorials, the demo, command-line switches), the Python SDK
and tools, the 10 example pipelines, 9 ONNX models and 4 Python blocks, the 5 real-data
projects, the scripts, the package, the documentation and its numbers.

**Out of scope**: real hardware (the target is the QNX 8.0 VM and the virtual board), the
aarch64 build beyond compiling it, the GitHub CI run (it needs the repository published, which
waits until submission; the same configuration is built locally).

## 3. Environment

### 3.1 Machines

| Environment | Use | State |
|---|---|---|
| Development PC (Windows 10 Pro, en-US, 16 GB RAM, 16 threads, 3840-pixel display at 125 %) | Builds, tests, Studio | Present |
| Clean clone of `v1.12.0` in a new folder | Every build and test of this phase | To create |
| QNX 8.0 VM, rebuilt from scratch with `scripts\qnx-vm.cmd build` in a new folder | Target tests (the current VM is kept as a fallback) | To create |
| Fresh Python venv from `python/requirements.lock.txt` | Python SDK, tools, projects | To create |
| Local standard user account `sltest` on the same PC | First start without settings, recent projects, Python or SignalLab data; Turkish regional format (decimal comma) | Not needed: both are done in the clean Windows VM (its `tester` account, Turkish format set there) |
| Clean Windows VM `signallab-wintest` in VirtualBox | Package on a machine without developer tools | Windows 11 Enterprise 26H2, 90-day evaluation (build 26300.9457, until 21 Feb 2027; local account); UEFI with Secure Boot and TPM 2.0; own folder on D:, 4 GB RAM, 4 vCPUs, 64 GB dynamic disk; NAT for the installation, host-only with the static address 192.168.56.20 to reach the QNX VM (192.168.56.10); a snapshot right after installation. Only VirtualBox Guest Additions are added (to copy files in); no Visual Studio, Qt or Python. Not run at the same time as QNX timing tests. Windows Sandbox is not used: it needs Hyper-V, which stays off for VirtualBox |
| The user's `Ubuntu-22.04-AI` VM (optional) | Linux build of the portable core (the CI job not testable so far) | Only with the user's permission; a snapshot before, packages installed only after approval |

### 3.2 Data

Re-downloaded into a new, empty data folder with the project's own scripts, checksums
recorded: C-MAPSS, SKAB, UCI hydraulic (`get_project_data.py`), NASA IMS test 2
(`get_ims_data.py`, 1 GB, overnight in the background). The current data folder stays as it is
and serves as the reference copy (and the fallback if a source is down). CWRU (a few files, for
the importer and band-suggestion checks) is downloaded again only with approval.

### 3.3 Tools to install (approval needed before each)

| Tool | Source | Size (approx.) | For |
|---|---|---|---|
| cppcheck 2.x | winget (`Cppcheck.Cppcheck`) | 30 MB | Static analysis |
| OpenCppCoverage | winget or GitHub releases | 10 MB | Line coverage of unit tests and selftest |
| Axe.Windows CLI (the rules engine of Accessibility Insights) and `inspect.exe` (Windows SDK, already present) | winget `Microsoft.AxeWindows` | 10 MB | Automated accessibility scans, the accessibility tree. Accessibility Insights itself is not in winget; its engine gives the same rule results |
| NVDA screen reader | nvaccess.org (winget) | 40 MB | Screen-reader walk-through |
| Colour Contrast Analyser | TPGi (GitHub, portable) | 90 MB | Contrast of both themes |
| `pywinauto` | pip, in the fresh venv | 1 MB | Repeatable UI steps |
| `hypothesis` | pip | 1 MB | Property-based checks of the Python SDK |
| Dependencies (lucasg) | GitHub release, portable | 5 MB | DLL dependencies of the package |
| Windows 11 Enterprise 26H2 evaluation ISO (`26300.9457.260913-1737.26h2_ge_release_svc_refresh_CLIENTENTERPRISEEVAL_OEMRET_x64FRE_en-us.iso`) | Microsoft Evaluation Center (en-US link) | 8.23 GB | The clean Windows VM. Downloaded 2026-11-23; size equals the server's; SHA-256 `BC3F2408…C10E38` (Microsoft publishes no hash for evaluation images); licensed for 90 days after installation |
| (not used) Windows 11 Enterprise LTSC 2024 evaluation ISO | Microsoft Evaluation Center | 5.11 GB | Downloaded first; its 2024 build has expired (`slmgr /dli`: 0xC004F009, grace time expired), Windows then shuts down every hour. Kept until the owner decides to delete it |

Already present: clang-tidy (Visual Studio's LLVM), MSVC AddressSanitizer, `tracelogger`
(target) and `traceprinter.exe` (SDP), Python test stack, VirtualBox, the QNX SDP. No
repositories need cloning: the installed `onnx` 1.23.2 package has the generators of the ONNX
backend node tests (197 operator files) but not their data; `backend-test-tools generate-data`
writes the cases locally into the verification folder.

## 4. Test phases

Each phase lists its checks and the pass criterion. IDs (`V3.2`, …) are used in the log.

### V−1 — Backup of the current setup (0.5 day, before anything else)

Into `D:\SignalLab_Backup\2026-11-23\`, one zip per part, with a manifest (contents, sizes,
SHA-256) and a short restore note:

1. The repository folder as it is (sources, `.git`, `.venv`, `build`, `dist`).
2. The QNX VM folder `D:\qnx_vm\signallab` (disk and VirtualBox files), with the VM shut down
   cleanly first so the disk is consistent; plus `VBoxManage showvminfo` of it.
3. The old VM folder `%USERPROFILE%\qnx_vm` (kept during the phase; deleted at the release).
4. `Documents\SignalLab` (data, projects, recordings) and `AppData\Local\SignalLab` (logs).
5. Studio's settings: an export of `HKCU\Software\SignalLab`.

Not included: the QNX SDP (`%USERPROFILE%\qnx800`, 4.6 GB, a licensed installation that is
reinstalled from QNX's Software Center). The SSH key is not copied into the backup.
Check: each zip lists and tests without errors (`Expand-Archive` to a temporary folder for the
repository and the VM), checksums recorded.

### V0 — Baseline, clean clone, repository health (0.5 day)

1. Clone `v1.12.0` into a new folder; confirm the tag, the version in CMake, Studio's About and
   `signallab-runtime --version` agree.
2. Configure and build every preset from scratch (`windows-release`, `windows-debug`,
   `qnx-x86_64-release`, `qnx-aarch64le-release`); record warnings (must be zero) and times.
3. Build the Qt-free configuration (the CI job) with MSVC.
4. Repository scan: no secrets, keys, personal names, e-mail addresses or personal paths in the
   tree **or the history** (`git log -p` search, authors list); large files; files that should
   be ignored (`__pycache__`, run outputs).
5. Remaining non-English files listed (expected today: `docs/PLAN.md`, `docs/ROADMAP.md`,
   `source/`), for the RC.

### V1 — Environment re-creation (1 day)

1. Rebuild the QNX VM from scratch with the documented commands; time it; any step that the
   docs do not mention is a finding.
2. Fresh venv from the lock file; Studio's **Set up Python** button in the fresh user account.
3. Data downloads with the scripts; sizes and checksums; behaviour when a download fails or is
   interrupted.
4. First start of Studio in the fresh account: Start page, recent projects empty, Target page
   guidance, Preferences defaults.

### V2 — Automated suites, repeated (0.5 day)

1. CTest (5 tests), `signallab_tests` (72 cases), pytest (15), `qnx-test.cmd`, `--selftest`,
   `--selftest --qnx`: each run **three times**; any result that differs between runs is a
   flakiness finding with its timing.
2. Long fuzzing: ONNX models (12,000 mutations per model), pipelines and recordings
   (`SIGNALLAB_FUZZ_ROUNDS`), in release and in an AddressSanitizer build.
3. Allocation test (no allocation per step) on Windows and QNX.

### V3 — Static analysis, sanitizers, coverage (1 day)

1. clang-tidy (bugprone, performance, concurrency, cert, clang-analyzer checks) on `src/`,
   `apps/`; MSVC `/analyze`; cppcheck (warning, style, performance, portability). Findings are
   triaged: defect, risk, or false positive.
2. AddressSanitizer build (MSVC `/fsanitize=address`, also use-after-return) of the unit tests,
   the runtime and Studio; run the unit tests, every example with `run`, the fuzzers and a
   selftest.
3. Line coverage (OpenCppCoverage) of the unit tests and of the selftest; list untested files
   and functions, especially error paths of the runtime and the importer.
4. QNX: GCC `-fanalyzer` build of the core (if supported by the SDP's GCC 12), warnings only.

### V4 — Blocks, one by one (2 days)

For each of the 35 blocks:

- **Parameters**: every parameter at its minimum, maximum, just outside (must be refused with a
  clear message), the default; choices and lists including empty lists.
- **Inputs**: every accepted port type; frames of 16 samples and of the largest size; constant,
  zero, very large and very small signals; NaN and Inf (must be stopped by the bad-data guard).
- **Reference**: against NumPy/SciPy where an exact answer exists (filters, spectrum, envelope,
  time and spectral features, band power, velocity, order tracking on a synthetic shaft,
  Mahalanobis and MCD against scikit-learn's `MinCovDet`, chi-square quantiles against SciPy).
- **Metamorphic relations** where there is no exact answer: scaling the input scales amplitude
  outputs; a time shift does not change a spectrum's magnitude; an order spectrum does not change
  with speed; a constant offset does not move a z-score after learning; adding healthy frames to
  a baseline does not raise false alarms; RUL shortens as degradation grows; the speed estimate
  follows a known ramp; a detector's score ordering does not change with feature units.
- **State**: `reset()` restores the first-step behaviour; learned values survive save/load;
  tunable parameters change while running without losing what was learned.
- **Real time**: no allocation per step; time per step within the budget (`signallab-bench`).
- **Parity**: Windows and QNX outputs identical within 1e-12 (bit-identical where so documented).

Block groups and their specific checks:

| Group | Blocks | Specific checks |
|---|---|---|
| Sources | `source.accel`, `.tach`, `.udp`, `.generator`, `.recording`, `.table`, `.rows`, `.constant` | Sample rate and pacing; end of file and `loop`; header/column selection; UDP float32/text, datagram sizes, packet loss, garbage, timeout, port in use; tach quantisation |
| Filters | `filter.butterworth`, `filter.fir` | Response vs SciPy; order/cutoff limits; overlap-save path from 64 taps vs direct |
| Analysis | `analysis.spectrum`, `.envelope`, `.order_track`, `.tsa`, `.speed_estimate` | Windows, averaging, amplitude accuracy on and between bins; envelope band; angle resampling through a ramp; TSA noise reduction √N; speed estimate vs plant and tach, octave errors with a weak 1x |
| Features | `features.time`, `.spectral`, `.velocity`, `.band`, `.order`, `.merge`, `.window`, `.gear` | Every feature vs a reference; ISO 20816 zones; order search and normalisation; window warm-up; FM0/FM4/NA4/M6A against a reference implementation |
| Detect | `detect.threshold`, `.zscore`, `.mahalanobis` (classic, MCD), `.limit`, `.ewma`, `.cusum` | Hysteresis/debounce/latch timing; learned limits vs quantiles; MCD against scikit-learn on contaminated data; staged fitting behind a learning block |
| Prognosis | `prognosis.rul` | Least squares and Bayesian; onset detection; band coverage; prior learned from a fleet |
| AI | `ml.model`, `ml.onnx` | All model families of `signallab.model/1` vs scikit-learn; ONNX: the official backend node tests for each supported operator, the 9 example models vs ONNX Runtime, `--profile` |
| Outputs | `output.gpio`, `.pwm`, `.recorder` | Safe states, pin conflicts, recorder files and headers |

### V5 — Runtime and QNX programs (1 day)

1. Every command and option of `signallab-runtime` with valid, missing, wrong and extreme
   values; exit codes (0/2/3/4) and messages as documented in `docs/PROTOCOL.md`.
2. `live`: all boards (`vboard`, `sim`, `none`), `--fit`, `--duration`, `--prio`,
   `--telemetry-prio`, `--sensor-timeout`, `--safe-misses`, `--safe-bad-data`,
   `--watchdog-ms`, `--user`, `--no-device`, `--port 0`.
3. TCP protocol: every command, malformed JSON, unknown commands, a second client, client
   disconnect during a run, very long lines.
4. `/dev/signallab`: read/write permissions per user, `devctl` STATUS/ACK/STOP/SET with valid and
   invalid structures, several readers at once; `signallab-ctl` every command.
5. `stream`: every option, cross-machine (Windows host → VM), packet rates, NaN injection.
6. `signallab-vboard` scenario commands (each one), watchdog, status fields.

### V6 — Studio, every function (3 days)

A scripted walk-through (pywinauto where repeatable, by hand otherwise), page by page. For each
control: it does what its label and tooltip say, it is disabled when it cannot act, its errors
are clear, undo works where documented.

| Page / area | Functions |
|---|---|
| Window, menus, toolstrip | New/Open/Save/Save as, recent projects, examples menu, Edit (undo, redo, copy, paste, duplicate), View (browser, console, collapse, reset layout), Help (tutorials, demo, file association, About), all toolstrip tabs and buttons, Ctrl shortcuts, error badge and log |
| Start | Example and project tiles (with and without data), recent projects, Learn section |
| Workspace | Import CSV/text/WAV/MAT (v5, compressed), drag and drop, channels and units, all channels, zoom/pan, cursors and statistics, peaks and harmonics, export PNG/SVG/CSV/copy, spectrogram, bearing band suggestion |
| Pipeline | Catalogue add, every block's settings form, validation messages, move/rename/remove, copy/paste/duplicate, undo/redo, Learn baseline (frame counts), Run with and without fault injection, Last run (every output type, waterfall and order map), threshold suggestion, data-flow view and editing (drag connect, disconnect, duplicate, remove, Delete key), Batch run and Learn RUL prior, run report HTML/PDF |
| AI | Python blocks (add, Train, Edit code, errors in user code), ONNX import, check against ONNX Runtime, profile |
| Filter design | Both families, every type, limits, add/update in pipeline, before/after plots |
| Pins | Pin table, safe states, conflicts |
| Learner | Presets, scenario and recording segments, frames per segment, split modes, Train and compare, Search models with limits, rankings (three modes), confusion, scatter, Use in pipeline |
| Live | Deploy to QNX and simulator, all fault scenarios, sensor stall, safe states and acknowledge, kill runtime, record, Tune while running (every tunable parameter, refused ones), plots, KPI tiles, timeline, pin header, connection view |
| Compare | Windows vs QNX for every example that runs on both |
| QNX | Threads, log, service text, Acknowledge via devctl, priority experiment (5 runs), Timing trace capture and `.kev` open, slowest step |
| Target | VM start/stop/status, checks, settings, unreachable target |
| Preferences, About | Every setting persists; appearance; About text and licence link |
| Projects | Save/load round trip of everything (pipeline, learned values, recording, settings), opening a project from the command line and by double-click after association |
| Tutorials and demo | All 8 tutorials walked **by hand** (not only "Do it for me"), the demo on QNX and on the simulator |
| Command-line switches | `--smoke`, `--selftest [--qnx]`, `--screenshots`, `--demo`, `--export-codelabs`, `--make-example-models`, `--make-example-onnx`, `--qnx-experiment`, `--light`/`--dark` |
| Presentation | Light and dark theme on every page; window sizes 1280×720 to 3840×2160; display scaling 100–200 %; long names and values (elision) |

### V7 — Examples and projects rebuilt from their documentation (2 days)

1. **Each of the 10 example pipelines is rebuilt by hand in Studio** from its description in the
   docs, without opening the shipped file; the result is saved, compared with the shipped JSON
   (differences listed and judged) and run: its outputs must equal the shipped pipeline's
   (`run --trace`, compared with `compare_runs.py`).
2. **The real-data projects are reproduced from fresh data** with the published scripts:
   C-MAPSS LSTM (RMSE 14.74, with the RUL cap, window and seed checked against the paper
   protocol; the PHM08 score added), UCI hydraulic (100/100/100/80.8 % on held-out blocks), SKAB
   T² and Conv-AE (F1 0.70 / 0.77 and the event columns), NASA IMS (alarm 67 h before the
   failure). Each number in `docs/projects/*.json` must come out again, or the difference is a
   finding.
3. **The example models are retrained** in the clean clone (`--make-example-models`,
   `--make-example-onnx`, `make_onnx_examples.py`, `project_skab_convae.py`): metrics within the
   documented ranges; the retrained models replace nothing in the repository.
4. **Leakage review** of every evaluation: test data never seen in training (hydraulic blocks,
   SKAB first 400 rows, C-MAPSS engines, Learner splits, CWRU bearing identity).
5. Tutorials' expected results (numbers in their texts) reproduced.

### V8 — Real time and the QNX target (2 days, plus the soak run)

1. **Timing**: `fan_monitor` live for 10 minutes at 20: loop time, period deviation p50/p99/max,
   deadline misses; a `tracelogger` capture checked against `traceprinter.exe` and the
   README's numbers.
2. **Priority experiment** five times (the run above the load must react within 1 s with no
   misses; the run below must starve and trip the watchdog), with a capture during each.
3. **Fault injection**: sensor stall (several lengths), bad data, killing the runtime (SIGKILL,
   SIGTERM), killing the virtual board, filling the CPU with higher-priority load, network loss
   between Studio and target, VM pause/resume.
4. **Least privilege**: abilities, uid, `setuid(0)` refused, `/dev/signallab/ctl` writes by
   other users refused.
5. **UDP** from the Windows host across the host-only network, at the nominal rate and at 2×,
   with packet loss (dropped datagrams counted).
6. **Soak test** (run for 2 hours on 23–24 November by decision): `fan_monitor` live for 4 hours on QNX with Studio connected (12 hours later,
   if needed); every 10 minutes `pidin mem`/`showmem` of runtime and board, loop-time
   statistics, telemetry drops; Studio's memory on Windows; log sizes. Pass: no growth trend in
   memory, no deadline misses beyond the documented VM jitter, Studio still responsive. The PC
   must not sleep during the run (the app's keep-awake setting, with approval); the Windows test
   VM stays off.

### V9 — Robustness and unusual conditions (1 day)

1. Damaged and unusual inputs: pipelines (wrong types, cycles, missing ids), projects, CSV with
   empty lines and odd separators, WAV/MAT variants, 1 GB recordings, empty files, wrong file
   extensions; `.kev` traces that are truncated or from another QNX version.
2. Paths: spaces, non-ASCII (Turkish characters), long paths, read-only folders, network drive.
3. Turkish regional format (decimal comma) in the test account: CSV import/export, settings
   forms, reports, Learner numbers.
4. Python missing, wrong version, broken package; VirtualBox missing; VM powered off; SSH key
   missing; target unreachable during Deploy, Compare, Timing trace.
5. Concurrent actions: Run while Live is running, Batch run while Learner trains, closing Studio
   during a run (no orphaned processes on Windows or QNX).

### V10 — Accessibility and usability (1 day)

1. Axe.Windows scans (the Accessibility Insights rules) and the UIA tree (`inspect.exe`) on every
   page, in both themes.
2. NVDA: the first tutorial's flow and the Live page, by screen reader only.
3. Keyboard only: every page reachable, focus order, visible focus, shortcuts.
4. Contrast (Colour Contrast Analyser) of text, inputs and plot elements, both themes; Windows
   high-contrast mode.
5. Wording: English only, consistent terms, tooltips, error messages that say what to do.

### V11 — Performance (0.5 day)

`signallab-bench` per block and per example, ONNX model times (Windows and QNX), Studio timings
(open a 1 GB recording, batch of 34 SKAB files, Learner search), memory of Studio; compared with
the numbers in `docs/ALGORITHM_ANALYSIS.md`, `docs/ENVIRONMENT.md` and the README; regressions
from v1.9.0 noted.

### V12 — Package and installation (0.5 day)

1. Package contents against `scripts/package.cmd` and the docs; licences and third-party notices
   complete; no build or personal files.
2. On the clean machine (§3.1): unzip, start, every page once, deploy to the VM from the
   package's own QNX programs; DLL dependencies listed (Dependencies tool).
3. File association, uninstall by deleting the folder: what remains (settings, logs, registry
   entries) is documented.

### V13 — Documentation and claims audit (1 day)

1. Every command in README, docs and tutorials is run exactly as written (copy and paste).
2. Every number in README, `docs/PROJECTS.md`, `docs/DEVPOST.md`, `docs/ENVIRONMENT.md` and
   `docs/UPDATE_PACK.md` is traced to the run that produced it in this phase (table: claim,
   source, value now, verdict).
3. Screenshots match the current UI; codelabs match the tutorials; links work; versions
   consistent; ADRs still describe the code.

### V14 — Security and privacy review (0.5 day)

1. Network exposure: the runtime's TCP port and `source.udp` listen on all interfaces without
   authentication; the documented risk and the recommended use (host-only network).
2. Studio's handling of the SSH key, passwords (none stored), settings, logs and crash dumps
   (what they contain).
3. Privileges on the target; files written as root.
4. Dependencies: versions of Qt, Python packages, vendored libraries; known issues.

### V15 — Exploratory sessions (2 days)

Ten sessions of 90 minutes, each with a charter and a session sheet (notes, bugs, issues,
time on test / setup / investigation), and a debrief:

1. Explore pipeline building with unusual wiring and settings to discover validation gaps.
2. Explore the Workspace with real-world recordings to discover import and analysis errors.
3. Explore the Live page while the target misbehaves to discover wrong or stale displays.
4. Explore the Learner with poor, unbalanced or tiny data to discover misleading results.
5. Explore projects and files across save, load, rename and move to discover lost state.
6. Explore order tracking and gear metrics with changing speed to discover wrong physics.
7. Explore the QNX page and the timing trace under load to discover misreadings.
8. Explore Studio at small window sizes and high scaling to discover layout breaks.
9. Explore the runtime command line as a first-time user to discover unclear messages.
10. Explore the tutorials as a newcomer to discover steps that do not work as written.

## 5. Recording and reporting

- **Findings log** (kept outside the public repository: it records QNX timings): ID, phase/check, title, steps, expected,
  actual, severity, evidence (file, screenshot, run output), platform, status.
- **Severity**: S1 blocker (wrong result, crash, data loss, a safety function that fails),
  S2 major (a function fails, no workaround), S3 minor (a workaround exists), S4 cosmetic or
  documentation; plus *note* for observations.
- **Evidence** in `verification/` (outputs, captures, coverage reports), referenced from the log.
- **Traceability**: a table from each feature (Update Pack items U01–U30, the original
  features, the documented claims) to the checks that cover it; uncovered features are findings.
- **Test completion report** at the end (following ISO/IEC/IEEE 29119-3): summary of testing,
  deviations from this plan, completion evaluation against §6, factors that blocked progress,
  residual risks, the list of findings by severity, and the proposal for the fix phase.

## 6. Entry and exit criteria

**Entry**: `v1.12.0` tagged; tools of §3.3 approved and installed; data downloaded; fresh VM.

**Exit**: every check of §4 run or recorded as blocked with a reason; every S1/S2 finding
analysed (cause known or bounded); the claims table complete; the completion report written.
The phase does not require zero findings; it requires that they are known.

## 7. Schedule

About 18 working days of effort at one tester; parallel runs (the soak test, fuzzing, data
downloads) overlap with manual phases. With the pace so far, 23 November – 6 December, leaving
the fix phase 7–9 December before the RC.

| Days | Phases |
|---|---|
| 23 Nov | V−1 backup; tool installs; Windows ISO download in the background |
| 23–24 Nov | V0, V1 (QNX VM rebuild, Windows test VM, data downloads in the background), V2 |
| 25 Nov | V3 |
| 26–27 Nov | V4 |
| 28 Nov | V5; 4-hour soak test in the evening (V8.6) |
| 29 Nov – 1 Dec | V6 |
| 2 Dec | V7 (projects running in the background), V8 |
| 3 Dec | V7, V9 |
| 4 Dec | V10, V11, V12 |
| 5 Dec | V13, V14 |
| 5–6 Dec | V15, completion report |

## 8. Risks

| Risk | Effect | Handling |
|---|---|---|
| VM timing varies between sessions | Timing checks flaky | Repeat runs, report distributions, separate VM effects from defects |
| Windows evaluation image unavailable | Package check without a clean machine | Test account and the Dependencies analysis; a second PC if one is available |
| The Windows VM and the QNX VM share the CPU | Timing results disturbed | Never run them together during timing tests |
| Data sources unavailable | Projects not reproducible | Keep the current data copy; record the outage |
| Time | Not every exploratory session | Sessions are last and can be shortened; V4–V7 are not |
| Retraining changes models | Repository altered | Retraining only in the clean clone; nothing copied back in this phase |

## 9. Changes to this computer

Everything this phase adds or changes on the development PC, so it can be reviewed and undone.
Nothing of the current setup is deleted.

| Step | Change | Undo |
|---|---|---|
| V−1 | Done 2026-11-23: folder `D:\SignalLab_Backup\2026-11-23\` (7 files, 1.36 GB, manifest with SHA-256 and a restore note); the QNX VM was shut down for the copy and started again | Delete the folder |
| §3.3 | Installed 2026-11-23 with winget: Cppcheck 2.22.0, OpenCppCoverage 0.9.9.0, NVDA 2026.3 (not started, no autostart), Colour Contrast Analyser 3.5.5, Axe.Windows CLI 2.4.2, Dependencies 2.4.2; still to come: `pywinauto` and `hypothesis` in the new venv (V1) | `winget uninstall --id <id>` or Windows settings; delete the venv |
| §3.3 | Done 2026-11-23: two Windows 11 evaluation ISOs in the new folder `D:\SignalLab_Downloads\`: 26H2 (8.23 GB, used) and LTSC 2024 (5.11 GB, expired, deletion awaits the owner's decision) | Delete the files or the folder |
| §3.1 | Done 2026-11-23: new VirtualBox VM `signallab-wintest` in the new folder `D:\SignalLab_VMs\signallab-wintest\` (23 GB now, disk grows up to 64 GB); Windows 11 Enterprise 26H2 evaluation, unattended install (the first install from the expired LTSC image was discarded with its disk); NAT plus the existing host-only network with the static address 192.168.56.20; local account `tester` without a password that logs on by itself; sleep off; snapshot `clean-install`. The one-time installer password and the installer files were deleted. The QNX VM and the host-only network settings are unchanged | `VBoxManage unregistervm signallab-wintest --delete`, then delete the folder |
| §3.1 | New local user account `sltest` with Turkish regional format (created by the user) | Remove the account |
| V0 | Done 2026-11-23: folder `D:\SignalLab_Verify\` with the clean clone (`clean\`, its builds in `clean\build\`), the build and test outputs and the helper `tools\v0_ci.cmd`; 1.4 GB | Delete the folder |
| V1 | Done 2026-11-23: new QNX VM `signallab-qnx-v` (192.168.56.11) in `D:\SignalLab_VMs\qnx-verify\` (the development VM `signallab-qnx` is kept and unchanged); its host key added to `%USERPROFILE%\.ssh\known_hosts`; a venv in the clean clone (`clean\.venv`, with PyTorch, pywinauto, hypothesis); fresh data in `D:\SignalLab_Verify\datasets\` (archives) and `D:\SignalLab_Verify\profile\` (prepared data) | Delete the folders; `VBoxManage unregistervm signallab-qnx-v --delete`; remove the 192.168.56.11 line from `known_hosts` |
| V2 | Studio's target settings (`HKCU\Software\SignalLab\SignalLab Studio\target`: `host` = 192.168.56.11, `vm` = signallab-qnx-v) so `--selftest --qnx` uses the rebuilt VM; the key was empty before | Delete the `target` key at the end of the phase |
| V3 | Additional build folders (AddressSanitizer, coverage) in the clean clone | Delete the folders |
| V6, V12 | Folder `D:\SignalLab_Verify\v12\share\` (the package) shared read-only into the test VM as `slshare`; inside the VM (24 November): the package unpacked in `C:\SL`, Studio's window layout and log, the regional format set to Turkish; a temporary writable share `slout` → `D:\SignalLab_Verify\v12\out\` existed only while the VM ran | `VBoxManage sharedfolder remove signallab-wintest --name slshare`; restore the VM snapshot `clean-install` |
| V8.6 | Done 2026-11-23/24: the Claude app kept the PC awake during the soak (no Windows setting changed); the soak ran 2 h 8 min (shortened by decision) | Ends by itself when the session goes idle |
| Optional | Packages in the user's Ubuntu VM, only with permission, after a snapshot | Restore the snapshot |
