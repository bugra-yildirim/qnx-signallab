# Interfaces: virtual board and live runtime

Two interfaces connect the parts of SignalLab:

1. **Virtual board** (`signallab-vboard`, QNX resource manager): device files under `/dev`.
2. **Live runtime** (`signallab-runtime live`): TCP port 5170, one JSON object per line.

## 1. Virtual board (`/dev/gpio`, `/dev/vboard`)

`signallab-vboard` simulates a Raspberry Pi with a fan and an accelerometer. It is a single-
threaded QNX resource manager: file requests and the 1 ms sensor tick (a timer pulse on its
own channel) are served by one dispatch loop at `SCHED_FIFO` 30.

| Path | Access | Content |
|---|---|---|
| `/dev/gpio/<n>`, n = 0..27 | read / write | `0` or `1`. Same path layout as the `rpi_gpio` resource manager on a real Pi (the exact protocol of `rpi_gpio` is not claimed). GPIO23 is the fan tach input and refuses writes. |
| `/dev/vboard/accel` | read | `float32` acceleration samples in g. A read of N×4 bytes is **held** (`_RESMGR_NOREPLY`) until N new samples exist, then answered with `MsgReply` from the tick handler. Each open file has its own read position, starting at "now". A reader that gives up (kernel timeout via `TimerTimeout`, or a signal) is released by the `io_unblock` handler with `ETIMEDOUT`. |
| `/dev/vboard/tach` | read | `<cumulative tach pulses> <board time in s>` (2 pulses per revolution) |
| `/dev/vboard/pwm0` | read / write | fan PWM duty, 0–100 % |
| `/dev/vboard/ctl` | write | scenario commands, see below |
| `/dev/vboard/status` | read | board state as one JSON object |
| `/dev/vboard/fs` | read | sensor sample rate (Hz) |

Try it on the target:

```sh
cat /dev/vboard/status
echo 1 > /dev/gpio/17          # alarm LED on
echo "imbalance 0.5" > /dev/vboard/ctl
cat /dev/vboard/tach
```

### Scenario commands (`/dev/vboard/ctl`)

| Command | Effect |
|---|---|
| `imbalance <g>` | rotor imbalance (1× amplitude at full speed). Raising it starts a reaction-time measurement. |
| `bearing <g>` | outer-race bearing defect strength. Raising it starts a reaction-time measurement. |
| `wear_rate <g/s>` | bearing defect growth (remaining-useful-life scenario) |
| `wear_growth <1/s>` | relative growth of the wear: d(wear)/dt = wear_rate + wear_growth × wear (exponential degradation) |
| `sensor_stall <s>` | the accelerometer delivers nothing for s seconds (`0` ends it early); the samples of that period are lost, as on a failed bus |
| `sensor_glitch <s>` | the accelerometer delivers NaN for s seconds (`0` ends it): a sensor or bus fault that produces garbage instead of nothing |
| `watchdog <ms>` | arm the board watchdog with this timeout (`0` disarms); arming clears a trip |
| `kick` | restart the watchdog period (the runtime sends it every step) |
| `safe_pin <n> <0\|1\|-1>` | level the watchdog forces on GPIO n when it trips (`-1`: not managed) |
| `safe_pwm <%\|-1>` | fan duty the watchdog forces when it trips |
| `duty <%>` | fan PWM duty |
| `alarm_pin <n>` | pin whose rising edge ends a reaction-time measurement (default 17) |
| `reset` | fan back to its initial condition (duty kept) |
| `after <s> <command>` | schedule a command on the board's own clock; it takes effect at the exact sample time even if the sender is starved of CPU |

### Status fields

`t_s`, `samples`, `fs`, `rpm`, `duty`, `imbalance_g`, `bearing_g`, `wear_g`, `wear_rate`,
`tach_pulses`, `pins` (28 characters, GPIO0 first), `alarm_pin`, `inject_pending`,
`reaction_ms` (fault injected → alarm pin high, measured with the board's clock), `reactions`,
`scheduled`, `dropped` (samples lost by slow readers), `waiting_readers`, `wear_growth`,
`sensor_stalled`, `sensor_glitch`, `samples_lost` (stalls), `watchdog_ms`, `watchdog_tripped`,
`watchdog_trips`.

### Board watchdog

Like a hardware watchdog it does not depend on the runtime. When no `kick` arrives within the
timeout (checked on every 1 ms tick), the board forces the configured safe outputs and refuses
writes to them (`EPERM`) until it is re-armed: after `slay -s KILL signallab-runtime` the board
puts its outputs into their safe state on its own once the configured timeout has passed.

### Fan model

Defined in `include/signallab/plant/fan_model.hpp`: first-order speed dynamics
(τ = 0.8 s, 3000 rpm at 100 %), 1× imbalance tone ∝ rpm² with a 15 % 2× harmonic, outer-race
defect impulses at BPFO = 3.52 × shaft frequency exciting a 1.2 kHz resonance (2 ms decay),
growing wear, ADXL345-like sensor (3200 Hz, ±16 g, 13 bit, 0.02 g noise). Deterministic per seed.

## 2. Live runtime (TCP 5170)

```
signallab-runtime live <pipeline.json> [--board vboard|sim|none] [--port 5170] [--bind ADDR]
                       [--prio 20] [--fit N] [--duration S] [--out DIR]
                       [--sensor-timeout S] [--safe-misses N] [--safe-bad-data N] [--watchdog-ms MS]
                       [--telemetry-prio N] [--user NAME|UID] [--no-device]
```

- **Network exposure.** The control port has no authentication: whoever reaches it can stop the
  run, change parameters and send board commands. It listens on every interface by default
  (`--bind 0.0.0.0`); `--bind 127.0.0.1` keeps it to the target itself, `--bind <address>` to one
  interface. Keep the target on a closed network (the development setup uses VirtualBox's
  host-only network); `source.udp` has the same choice in its `bind` parameter. `--port 0` runs
  without the port.
- Option values are checked: `--port` 0 to 65535, `--prio` and `--telemetry-prio` 0 to the
  system's `SCHED_FIFO` maximum (0 = default priority), `--duration` and `--sensor-timeout`
  above 0, `--watchdog-ms` 0 (off) or longer than the frame period. A loop that cannot get its
  `--prio` does not run (run as root, or pass `--prio 0`).

- `--board vboard` (default on QNX) uses `/dev/gpio` and `/dev/vboard`; `--board sim` (default
  elsewhere) runs the same virtual board in-process; `--board none` runs pipelines without
  hardware blocks (a UDP stream or a recording played back in real time).
- `--fit N` learns fittable blocks (e.g. `detect.zscore`) from the first N live frames.
- Relative paths in the pipeline are resolved as by `run`: the files of `source.recording`,
  `source.table` and `source.rows` relative to the pipeline file, `output.recorder` relative to
  `--out`; an `ml.onnx` model named by file is loaded from next to the pipeline or its `models/`.
- The telemetry and control threads run at `SCHED_FIFO --telemetry-prio` (default: two below
  `--prio`): below the loop, above ordinary load, so telemetry keeps flowing while the CPU is
  busy and the loop still has priority.
- The loop runs at `SCHED_FIFO --prio`. It is paced by the source when the pipeline has a
  self-paced one (`source.accel`, `source.udp`, `source.udp_rows`), otherwise by a periodic QNX
  timer pulse: a `source.recording` or `source.table` then plays back at its real rate.
- One client at a time: a second connection gets `{"type":"reply","ok":false,"error":"another client
  is connected"}` and is closed. Every message is one JSON object followed by `\n`; a line longer
  than 1 MiB is refused with an error reply and skipped.

### Safe state

The output blocks (`output.gpio`, `output.pwm`) have a configured safe state. The runtime
drives them into it, stops processing them, and keeps the rest of the pipeline (and the
telemetry) running, when

- no sensor data arrives for `--sensor-timeout` seconds (default 3 frame periods). On QNX the
  blocking read carries a kernel timeout (`TimerTimeout` on the send and reply states), so the
  real-time loop regains control even if the board never answers;
- `--safe-misses` consecutive steps miss their deadline (default 3, `0` disables). A step misses
  its deadline when its processing takes longer than the frame period, or when it comes more
  than one period late; a late step counts every release it skipped (a loop starved of the CPU
  for 15 s at 100 ms has missed about 150 deadlines, and the summary says so);
- `--safe-bad-data` consecutive steps produce NaN or Inf somewhere in the pipeline (default 3,
  `0` disables; cause *bad data*). A non-finite output is never passed on: the blocks behind it
  skip the step and keep their state, so no alarm is computed from garbage. The summary counts
  `bad_data_steps`;
- the board refuses an output (e.g. its watchdog has tripped);
- the run stops (outputs are left in a defined state).

`ack` leaves the safe state. Independently, the runtime arms the board watchdog with the same
safe outputs (`--watchdog-ms`, default 3 frame periods + 100 ms) right before the loop's first
step and kicks it every step, so a crashed or hung runtime still ends in the safe state. A
pipeline fed by an incoming stream (`source.udp`, `source.udp_rows`) arms it with its first
step instead: until the first data arrives the loop waits in the source (`start_timeout_s` of
`source.udp_rows`), which is not a stalled loop. After a sensor timeout the runtime waits only
one frame period per step until data returns (it is safe already), so the watchdog is kicked
well inside its timeout while the sensor is silent.

The safety settings can travel with the pipeline, in a top-level `runtime` object; the command
line options win over it:

```json
"runtime": {"safe_bad_data": 1, "safe_misses": 3, "sensor_timeout_s": 0.5, "watchdog_ms": 500}
```

`safe_bad_data` and `safe_misses` are whole numbers (0 disables), `sensor_timeout_s` and
`watchdog_ms` as `--sensor-timeout` and `--watchdog-ms`; an unknown setting is refused.

### Runtime → client

| `type` | When | Fields |
|---|---|---|
| `hello` | on connect | `proto`, `pipeline`, `platform`, `board`, `frame_period_s`, `self_paced`, `safety` (`sensor_timeout_ms`, `safe_after_misses`, `watchdog_ms`), `pins` (gpio, block, function, output), `ports` (ref, type, size, rate, names, stride), `learned` |
| `frame` | every step | `step`, `t`, `proc_us` (processing time of all non-source blocks), `interval_us` (time since the previous frame arrived), `misses`, `data` (false for a step without sensor data), `safe` (cause, only while in the safe state), `ports`: `{ref: {"v": value(s)}}`; events add `"active"` |
| `board` | every 0.5 s | `status` (the board status object) |
| `reply` | after a command | `cmd`, `ok`, `error` or command-specific fields |
| `summary` | at the end | steps, duration, period, priority, pacing, deadline misses, telemetry drops, `safe_events` (time, cause, detail), `safety`, `processing_us` and `interval_us` percentiles, `abs_period_deviation_us`, board status, learned |

Frames are sent for every port except intermediate time-domain frames; the source frame is
decimated to at most 256 points (`stride` in `hello`).

### Client → runtime

| Command | Effect |
|---|---|
| `{"cmd":"board","line":"imbalance 0.5"}` | forward a scenario command to the board |
| `{"cmd":"ack"}` | acknowledge latched alarms (resets the `detect.threshold` and `detect.limit` blocks in the loop) and leave the safe state |
| `{"cmd":"status"}` | reply with step count, deadline misses and board status |
| `{"cmd":"set","block":"alarm","param":"threshold","value":6.5}` | live tuning: change a tunable parameter between two steps, without a redeploy; the reply carries `ok` or the reason it was refused (unknown block or parameter, not tunable, out of range) |
| `{"cmd":"stop"}` | end the run; the summary is sent before the connection closes |
| `{"cmd":"ping"}` | reply only |

### On the target, without Studio: /dev/signallab (QNX)

While `signallab-runtime live` runs on QNX it is also a resource manager
([ADR-009](adr/009-qnx-device-and-privileges.md)):

| Path | |
|---|---|
| `/dev/signallab/health` | read: `state=normal\|alarm\|safe score=… rul_s=… due=… steps=… misses=… loop_us=…` |
| `/dev/signallab/status` | read: the same as JSON, with the pipeline, priority, uid and privileges |
| `/dev/signallab/ctl` | write `ack`, `stop` or `set block.param value` (mode 0220: root and its group) |

`devctl()` on any of them, declared in `include/signallab/qnx_device.h`:
`DCMD_SIGNALLAB_STATUS` fills `struct signallab_status`; `DCMD_SIGNALLAB_ACK`,
`DCMD_SIGNALLAB_STOP` and `DCMD_SIGNALLAB_SET` (`struct signallab_set`: block, parameter and
value in; `ok` and the reason out) need a descriptor opened for writing (`/dev/signallab/ctl`).
`signallab-ctl status | health | watch [s] | ack | stop | set <block> <param> <value>` is the
command-line client.

### Tunable parameters

A parameter marked tunable in the block catalogue (`"tunable": true` in `signallab-runtime
blocks`) can change while the pipeline runs. The control or device thread queues the change;
the loop applies it between two steps with the block's `configure()` (what the block learned
and its state are kept) and logs `parameter block.param = value`. Tunable today: the levels,
hysteresis and debounce of `detect.threshold`, the factor and debounce of `detect.limit`,
`detect.ewma`'s limit, `detect.cusum`'s `k` and `h`, `prognosis.rul`'s warning and horizon, and
`features.velocity`'s zone limits. Everything else needs a redeploy.

### UDP stream source

`source.udp` receives the samples of one channel on a UDP port, as little-endian float32 or as
text numbers separated by commas, spaces or newlines, in datagrams of any size. It outputs a
frame when `frame_size` samples have arrived, so it paces the loop. No data for `timeout_s` is
a sensor timeout (safe state), and a text token that is not a number becomes NaN, which the
bad-data guard catches.

```
signallab-runtime stream <recording.csv> [--host 127.0.0.1] [--port 5180] [--column C] [--fs HZ]
                         [--chunk 256] [--format float32|text] [--speed X] [--loop]
                         [--seconds S] [--nan-at S]
```

replays one column of a CSV recording (the files `source.recording` reads) over UDP at its
sample rate, for example from Windows to the QNX target:
`signallab-runtime stream examples/recordings/fan_bearing_wear.csv --host 192.168.56.10` with
`signallab-runtime live examples/udp_stream.slpipe.json --board none` on the target.
`--nan-at S` sends one chunk of NaN at S seconds, to see the bad-data guard work.

### UDP rows source

`source.udp_rows` receives rows of several channels, one row per datagram with a sequence
number, as a field device or a gateway sends them, and outputs each row as named features (one
step per row, so it paces the loop at `rate` rows/s). The datagram ("SLR1", little-endian):

| Bytes | Content |
|---|---|
| 0-3 | `SLR1` |
| 4-11 | sequence number, uint64 (counts up by one per row) |
| 12-13 | number of channels, uint16 (must match `channels`) |
| 14-15 | 0 |
| 16- | one float32 per channel, in the order of `channels` |

A datagram of another size, magic or channel count is rejected; one whose sequence number is
not above the last one (a duplicate or a late row) is rejected too. A gap in the sequence counts
the missing rows as lost. The block's outputs: `out` (the row), `seq`, `lost` and `rejected`
(counts since the start), so a `detect.threshold` on `lost` can flag a bad link. No fresh row
for `timeout_s` is a sensor timeout (safe state); the first row may take `start_timeout_s` (0:
`timeout_s`), so the runtime can be started before the sender. A NaN in a row is bad data.

```
signallab-runtime stream <table.csv> --rows [--host 127.0.0.1] [--port 5181] [--rate R]
                         [--exclude COLS] [--loop] [--seconds S] [--nan-at S] [--drop-at S] [--dup-at S]
```

replays the rows of a table (the files `source.table` reads: a header row, ',' ';' or tab
separated) at `--rate` rows per second; `--exclude` leaves columns out (labels, time stamps);
`--nan-at`, `--drop-at` and `--dup-at` put a NaN into one row, leave one row out or send one row
twice at S seconds. Studio's Live page has the same sender as its data feed (docs/STUDIO.md).

### Step markers for the QNX system profiler

On QNX the loop calls `trace_logi(100, step, 0)` before each step and `trace_logi(101, step, 0)`
after it (`<sys/trace.h>` user events). Without a trace running they cost two kernel calls per
step; in a `tracelogger` capture they bound each step, which Studio's timing trace uses.

### Model check and profile

`signallab-runtime onnx <model.onnx> [--input CSV] [--repeat N] [--profile]` loads a model with
SignalLab's interpreter, prints its summary and outputs and the time per evaluation;
`--profile` adds the time of every node, in graph order.
Options of `live`: `--user NAME|UID` (default `qnxuser`; `root` keeps root), `--no-device`.

## 3. Offline runs and the Windows / QNX comparison

```
signallab-runtime run <pipeline.json> [--out DIR] [--input CSV] [--max-steps N | --seconds S]
                      [--fit N] [--board sim] [--board-cmd "<command>"]... [--trace FILE]
```

`--board sim` runs hardware pipelines on the simulated board in simulated time (as fast as
possible). The board is deterministic, so the same command gives the same samples on Windows
and on QNX. `--board-cmd` sends scenario commands first (e.g. `"after 10 imbalance 0.3"`).
`--trace` writes every output except time frames, every step, as JSON lines: a header
`{"type":"trace","ports":[...]}` followed by `{"step":n,"v":{ref:[values]}}` (events as
`[active, value]`). Studio's Compare page runs this on both platforms and compares the traces.

### Hand-over without blocking the loop

The real-time loop copies each step's port values into a pre-allocated slot of a single-
producer/single-consumer queue and never waits on it; if the queue is full the snapshot is
dropped and counted (`telemetry_drops`). JSON formatting and socket I/O happen in the
telemetry thread at normal priority.
