# Submission video (under 3 minutes)

One video, 1920 × 1080, 2:19, public on YouTube, with a 1280 × 720 thumbnail (the cover). English
narration (a synthetic voice, Kokoro `af_bella`, speed 0.95), small subtitles at the bottom, no
music. It shows the project working on the QNX 8.0 target; it does not walk through the codelab.

**Rules.** Say why it matters, not what is on the screen. No zooms: every app shot is the whole
window, and focus is a red frame that appears when the thing it marks happens (an alarm, a safe
state) and goes when it ends. Subtitles about 34 px, one line of at most 58 characters, at the
bottom. A small tag top right. QNX timing values (loop time, jitter, the priority experiment's
numbers) are hidden: the QNX licence does not allow publishing them.

**How it is made.** `signallab-studio --story all --story-out DIR` plays the codelab's chapters on
the target while the screen is recorded; `DIR/events.jsonl` gives each step's time and the
widgets' rectangles. The opening chart is computed from the full NASA IMS test with the M-01
pipeline's blocks (envelope 2–8 kHz, energy 225–245 Hz, limit = 2 × the 99.9 % quantile of the
first 3 hours, 3 frames to raise).

| Time | Picture | Narration |
|---|---|---|
| 0:00 – 0:03 | Cover: QNX SignalLab, the promise, the live QNX view (also the YouTube thumbnail) | (no narration) |
| 0:03 – 0:16 | The whole NASA IMS test 2, bearing 1 (real data, computed with SignalLab's pipeline): 164 hours of BPFO envelope energy, the failure, the early warning 68 hours before it | This is a real bearing from a NASA test rig. It ran for seven days, then failed. The warning signs were in its vibration almost three days earlier. |
| 0:16 – 0:29 | Side by side, revealed with the narration: design on a PC, protection on a controller, "rewritten by hand", then "the same code, deployed in one step" | Seeing that is one job. Acting on it in time, on a controller, and staying safe when something breaks, is another. These are usually two separate projects. SignalLab makes them one. |
| 0:29 – 0:43 | Pipeline page (design), the last run (test on recorded data), the Live page starting on QNX | You design the monitoring on your PC, test it on recorded data, and the same code runs on QNX 8.0 as a real-time loop that drives the machine's outputs. |
| 0:43 – 1:04 | The bearing live on QNX: healthy, early warning, critical, each shown as the narration names it (frames on the alarm and the board's pins) | Here is that bearing, replayed in real time on a QNX target. Early damage raises a maintenance warning. Advanced damage triggers the protection: alarm lights, buzzer, and the motor is slowed down. |
| 1:04 – 1:21 | The runtime killed: the board's watchdog → safe state; the priority experiment's result (numbers hidden) | A protection has to survive failures. Kill the monitoring process, and a watchdog still puts every output into a safe state. Give it the wrong priority under load, and the tool shows you what happens. |
| 1:21 – 1:44 | The pump over UDP: the AI's false alarm and its advisory, bad data → safe state, silent sensor → safe state | The second example adds AI. On a water pump, a model trained in PyTorch warns of a valve fault, but it also raises a false alarm. So in SignalLab, AI advises and rules decide: bad or missing sensor data put the pump into a safe state. |
| 1:44 – 2:06 | Scope: the block library, the Formula block, the Create QNX target wizard, Windows = QNX, the QNX page (pidin, slog2, /dev/signallab) | Around this: a library of signal-processing and AI blocks, a formula block for your own rules, a wizard that builds the QNX target, and a check that the PC and QNX make the same decisions. Under the hood: QNX real-time scheduling, resource managers and message passing. |
| 2:06 – 2:19 | End card: name, promise, open source, codelab, the repository address, data, trademark notice | SignalLab: design on your PC, run it on QNX, and prove it fails safe. It is open source, with a step-by-step codelab. |

Pronunciation in the voice input (the subtitles keep the written form): "QNX" as "Q N X",
"SignalLab" as "Signal Lab", "PC" as "P C", "AI" as "A I", "PyTorch" as "pie torch".
