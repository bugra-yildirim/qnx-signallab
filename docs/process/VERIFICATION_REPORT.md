# Verification completion report

Phase: verification of `v1.12.0` (commit `d41b8d5`), 23–24 November 2026, before the fix phase
(7–9 December) and the release candidate (10–11 December). Plan:
[VERIFICATION_PLAN.md](VERIFICATION_PLAN.md); every result and finding in detail:
the findings log (not part of the public repository: it records QNX timings). Structure after ISO/IEC/IEEE 29119-3 (test
completion report).

## 1. Summary

SignalLab does what it claims in its core. On a clean clone it builds without a warning in
all four presets and the CI configuration; every automated suite passed three times out of
three on Windows and on a QNX VM rebuilt from scratch; the blocks agree with independent
NumPy/SciPy/scikit-learn references to 1e-12 or better and with themselves across Windows and
QNX to the last bits; the four real-data projects reproduce their published numbers from
freshly downloaded data, with the retrained ONNX models byte-identical to the shipped ones; the
official ONNX node tests show no wrong result among the 379 cases the interpreter runs; the
real-time loop went through a 10-minute timing check, five priority experiments and a 2-hour
soak test on QNX (their timing results are not published: see §3); the package runs on a
clean Windows 11 machine with bit-identical results.

The phase found **33 findings: no S1, 5 S2, 16 S3, 9 S4, 3 notes.** The five S2 findings are
the ones to fix before the release:

| ID | Finding |
|---|---|
| F-013 | Out-of-bounds reads in the ONNX interpreter on damaged models (AddressSanitizer, 5 places) |
| F-024 | A board-watchdog trip during a run is not noticed (health "normal", 0 misses) and `ack` cannot leave the resulting safe state |
| F-025 | Windows: paths with any non-ASCII character (ç ğ ı ö ş ü …) or over 260 characters cannot be opened |
| F-026 | A decimal-comma CSV (Turkish Excel format) is accepted and silently misread |
| F-029 | The speed estimate locks onto half the speed after a sequence of speed changes |

## 2. What was tested

| Phase | Content | Status |
|---|---|---|
| V−1 | Backup of the current setup (1.36 GB, SHA-256, restore note) | done |
| V0 | Clean clone; 4 presets + CI build; version; repository and history scan; non-English files | done |
| V1 | QNX VM rebuilt with the documented script; venv from the lock file; data re-downloaded; clean Windows 11 VM | done (first start without settings: V12) |
| V2 | CTest, unit tests, pytest, QNX tests, selftest with QNX — 3 runs each; long fuzzing on Windows and QNX; allocation test | done |
| V3 | clang-tidy, cppcheck, GCC `-fanalyzer` (QNX); AddressSanitizer; line coverage | done (use-after-return not covered: compiler false positive) |
| V4 | 35 blocks: 618 parameter-limit checks, bad data, 32 reference and metamorphic checks, detectors incl. MCD vs scikit-learn, 1,884 official ONNX node tests, Windows = QNX traces | done |
| V5 | Runtime command line (56 cases), `live` options on QNX, TCP protocol (25 checks), `/dev/signallab` and `signallab-ctl`, UDP from Windows to QNX, virtual board commands | done |
| V6 | Studio: selftest coverage mapped, command-line switches, 36 screenshots reviewed | partly — hand-driven UI walk-through open (§4) |
| V7 | Examples vs their descriptions; 4 real-data projects from fresh data; example models retrained; leakage review | done |
| V8 | 10-minute timing; priority experiment ×5; 10 kinds of fault injection; least privilege; UDP; soak | done (soak 2 h instead of 4, by decision) |
| V9 | Damaged pipelines and recordings; paths; a 1.16 GB recording | done at runtime level; Studio-only cases on the clean VM (V12) |
| V10 | Axe.Windows scans of 9 pages × 2 themes; contrast of the theme tokens | partly — NVDA, keyboard-only, high contrast open |
| V11 | FFT, ONNX and pipeline timings on Windows and QNX | done (the QNX results are not published) |
| V12 | Package from the untouched tag; clean Windows 11 VM: runtime and Studio, first start, Turkish format, leftovers; the package's QNX programs on QNX | done (deploy from inside the VM not done: no SSH key there) |
| V13 | Commands as written; 23 claims traced; links (75 relative, 51 external); codelabs; screenshots | done |
| V14 | Network exposure, Studio data, privileges, dependencies | done (no automated CVE scan) |
| V15 | Exploratory sessions | 3 of 10 charters (the others need the screen) |

## 3. Results completed on 24 November

- **Soak test:** run for 2 hours instead of 4 (the owner's decision): no safe-state event,
  runtime and board memory unchanged at every 10-minute sample. Pass. Its timing figures are
  not published (see below).
- **Package (V12):** built from the untouched tag (137 files, 57 MB, no personal paths, licences
  complete). On a clean Windows 11 VM without developer tools or the VC++ redistributable the
  runtime and Studio start and work; a `fan_monitor` trace there is bit-identical to the
  development PC's; the Turkish regional format does not change the runtime's results; after
  use only the window layout in the registry and one log file remain. The package's QNX
  programs are byte-identical to the build and run on QNX. Findings F-031 to F-033.
- **QNX timings (V11):** the block, model and pipeline benchmarks ran on the target with 0
  allocations per step. QNX timing results are not published in this repository: the QNX non-commercial licence does not allow publishing performance evaluations of QNX without BlackBerry's approval.

## 4. Not tested, and why

- **Hand-driven Studio checks** (need a person at the screen): the 8 tutorials walked by hand,
  New / Open / Save as and recent projects, copy / paste / duplicate, View → reset layout, the
  file association by double-click, Target page Start/Stop VM, persistence of every
  Preferences setting, display scaling other than 125 %, NVDA, keyboard-only use, Windows
  high-contrast mode, 7 of the 10 exploratory charters. Most of these functions are exercised
  by the 217-check selftest; what is missing is a person's judgement of them.
- **Linux build** of the portable core in the user's Ubuntu VM (optional; not started without
  permission).
- **Automated vulnerability scan** of the Python packages and Qt (`pip-audit` not installed).
- **Use-after-return** detection (MSVC 14.51 reports false positives in this mode).

## 5. Findings by area

| Area | S2 | S3 | S4 / note |
|---|---|---|---|
| ONNX interpreter, AI blocks | F-013 | F-015 | F-014 |
| Real-time loop and safety | F-024 | F-018, F-019, F-020 | — |
| Files, paths, data import | F-025, F-026 | F-012, F-031 | F-011 |
| Algorithms | F-029 | F-016, F-030 | — |
| Command line | — | F-017 | F-003, F-004 |
| Setup and environment | — | F-008, F-009, F-010 | F-005, F-006 |
| Studio UI and accessibility | — | F-002 (debug selftest), F-021, F-033 | F-027, F-032 |
| Security | — | F-023 | — |
| Repository and documentation | — | — | F-001, F-007, F-022, F-028 |

## 6. Recommendation for the fix phase (7–9 December)

1. **S2 first, each with a regression test:** F-024 (watchdog state read every step, re-arm on
   `ack`, count starvation as misses), F-025 (`u8path`/wide paths, `wmain`, manifest with
   `longPathAware` and the UTF-8 code page; a CI test in a non-ASCII folder), F-026 (field count
   check), F-013 (length checks when kernels are shaped and tensors loaded; fuzz under ASan),
   F-029 (sub-harmonic check, the failing sequence as a test).
2. **Safety-related S3:** F-018 (range checks; refuse to run without the requested real-time
   priority), F-017 (signed parsing, unknown user before threads start), F-015 (unready blocks
   refused by `validate`/`run`), F-019/F-020 (runtime exit after `stop`; accepting clients after
   a second connection), F-023 (bind address option or documented exposure), F-031 (output
   folders, `summary.json` write checked).
3. **Setup S3** (quick): F-008 (restart once or keys before sshd), F-009/F-010 (one install
   path, fix the stray carriage return), F-012.
4. **Data and UI:** F-016, F-030, F-021, F-033 (after a check by hand), F-002 (test waits for the
   refresh), F-032.
5. **Documentation (RC):** F-001, F-007, F-022, F-028, the claims table of V13, the Turkish
   files, F-006 (commit identity).

## 7. Fix phase result (24 November, branch `verification-fixes`)

All findings were worked through in severity order, each severity reviewed and re-verified
before the next (findings log, sections "Fix phase — S2", "— S3",
"— S4 and notes"):

| Severity | Fixed | Left |
|---|---|---|
| S2 (5) | all: F-013, F-024, F-025, F-026, F-029 | — |
| S3 (16) | 15 fixed, F-008 documented (a fresh VM needs one restart; a change to the image would need a new VM build) | — |
| S4 (9) and notes (3) | F-003, F-004, F-005, F-007, F-011, F-014, F-022, F-027, F-028, F-032 | F-001 (removing the root CSVs is a deletion: the owner decides), F-006 (commit identity: decided at the RC) |

Final regression with every fix: Windows CTest 5/5 (release and debug), `--selftest --qnx`
221/221, `qnx-test.cmd` all ok, AddressSanitizer fuzzing 0 reports, ONNX node tests 379 / 0,
the correctness and detector harnesses unchanged or better.

Still open after the fix phase: the hand-driven checks of section 4 (now also F-033's menus
and F-032's number format at the screen, in the Turkish-format test VM), and the RC items
(Turkish planning files, history clean-up of a personal path, F-001, F-006).

## 8. Changes made to this computer

Listed with how to undo them in [VERIFICATION_PLAN.md §9](VERIFICATION_PLAN.md). Nothing of
the previous setup was deleted; the backup of 23 November is in `D:\SignalLab_Backup\2026-11-23\`.
