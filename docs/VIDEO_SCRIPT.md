# Submission video (under 3 minutes)

One video, 1920 × 1080, 2:42, public on YouTube, with a 1280 × 720 thumbnail (the cover). English
narration, small subtitles at the bottom, no music. It says what SignalLab is and how it is built,
shows it working on the QNX 8.0 target, and ends with what it can be used for; it does not walk
through the codelab.

**Rules.** Say what the project is and why it matters, not what is on the screen. No zooms: every
app shot is the whole window, and focus is a red frame that appears when the thing it marks
happens (an alarm, a safe state) and goes when it ends. Subtitles about 34 px, one line of at most
58 characters, at the bottom, timed to the spoken words. A small tag top right. QNX timing values
(loop time, jitter, the priority experiment's numbers) are hidden: the QNX licence does not allow
publishing them.

**How it is made.** `signallab-studio --story all --story-out DIR` plays the codelab's chapters on
the target while the screen is recorded; `DIR/events.jsonl` gives each step's time and the
widgets' rectangles. The NASA chart is computed from the full IMS test with the M-01 pipeline's
blocks (envelope 2–8 kHz, energy 225–245 Hz, limit = 2 × the 99.9 % quantile of the first 3 hours,
3 frames to raise).

| Time | Picture | Narration |
|---|---|---|
| 0:00 – 0:03 | Cover: QNX SignalLab, the promise, the live QNX view (also the YouTube thumbnail) | (none) |
| 0:03 – 0:17 | Studio's start page; "How it works: Design → Deploy → Monitor" framed | SignalLab is a workbench for engineers who keep machines running. It turns sensor data into early warnings, and protects the machine in real time on QNX 8.0. |
| 0:17 – 0:56 | Soft cross-fades: a pipeline's block diagram, the ready-made examples, a block diagram with its filters, spectra, learned limits, AI models and outputs framed as they are named, the block catalogue; the architecture (Studio on the PC, the real-time runtime and the virtual I/O board on the QNX target, framed in turn); **the QNX page** (threads at SCHED_FIFO, /dev/signallab, signallab-ctl, slog2info) | You build a monitor from blocks. You can start from a ready-made pipeline, or you can draw your own block diagram, block by block: filters, spectra, learned limits, AI models and outputs. You can also add blocks of your own. Studio runs on your PC, where you design, test and compare. On the QNX target, a real-time runtime runs the same pipeline and drives the machine through an industrial I/O board. Under the hood: QNX real-time scheduling, resource managers and message passing. |
| 0:56 – 1:08 | The whole NASA IMS test 2, bearing 1 (real data, computed with SignalLab's pipeline): the failure, then the early warning 68 hours before it | This real bearing from a NASA test rig ran for seven days, then failed. The warning signs were in its vibration almost three days earlier. |
| 1:08 – 1:17 | Design on a PC, run on a controller: "two separate jobs", then "SignalLab: one platform for both" | Designing a monitor and running it on a controller are usually two separate jobs. SignalLab does both. |
| 1:17 – 1:26 | Pipeline page (design), the last run (test on recorded data), Deploy and run on QNX | Design it on your PC, test it on recorded data, and deploy it to QNX 8.0 in one step. |
| 1:26 – 1:41 | **On QNX:** the bearing replayed live; early warning, then critical (frames on the alarm and the board's pins) | On QNX, the bearing is replayed in real time. Early damage raises a warning; advanced damage triggers the protection: lights, buzzer, and a slower motor. |
| 1:41 – 1:54 | **On QNX:** the runtime killed, the board's watchdog → safe state; the priority experiment's result (numbers hidden) | Kill the monitoring process, and the board's watchdog still makes every output safe. Run it at the wrong priority under load, and you see the difference. |
| 1:54 – 2:06 | **On QNX:** the pump over UDP: AI advisory, bad data → safe state, silent sensor → safe state | On a water pump, an AI model advises, and rules decide: bad or missing data put the pump into a safe state. |
| 2:06 – 2:32 | The two demos side by side, then a board of use cases appearing as they are named (predictive maintenance, condition monitoring, AI anomaly detection, remaining useful life, your own safety rules, test-bench analysis), the machines, "+ your own blocks" | The bearing and the pump are only examples. Use SignalLab for predictive maintenance, condition monitoring, AI anomaly detection, remaining-useful-life estimates, or safety rules of your own, on motors, pumps, fans, hydraulics or engines. It is modular and open source, built to grow with the people who use it. |
| 2:32 – 2:42 | End card: name, promise, open source, codelab, the repository address, data, trademark notice | SignalLab: design on your PC, run it on QNX, and prove it fails safe. |

QNX parts for reviewers: 0:39–0:56 (the QNX runtime and I/O board in the architecture, then the QNX
page: threads, the runtime's resource manager, the system log) and 1:17–2:06 (deploy, live runs on
the target, watchdog, priorities, the pump).
