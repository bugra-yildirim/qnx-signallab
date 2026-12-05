# Block SDK

Every algorithm in SignalLab is a **block**: a C++ class with typed inputs and outputs and
described parameters. The same class runs inside Studio on Windows and inside the runtime
on QNX. Studio builds its parameter panels from the block's description, and the engine
validates pipeline files against it.

Headers: `include/signallab/sdk/` (`types.hpp`, `params.hpp`, `block.hpp`, `registry.hpp`).
Built-in blocks: `src/blocks/`. Engine: `include/signallab/engine/engine.hpp`.

## Data between blocks

| Port type | `data` holds | `shape.rate` | Extra |
|---|---|---|---|
| `Frame` | time samples | sample rate (Hz) | |
| `Spectrum` | single-sided amplitude per bin | bin spacing (Hz) | `enbw_bins`: window noise bandwidth |
| `Features` | named values | – | `names` |
| `Scalar` | one value | – | |
| `Event` | value that caused it | – | `active` flag |

Every shape also carries `step_hz`, the number of steps per second of its stream: the engine
sets it to `rate / size` for frames and copies it to outputs derived from them. Blocks that
need time (trends, remaining useful life) read it from their input shape.

Sources emit consecutive, **non-overlapping** frames. Stateful blocks (filters) keep their
state from one frame to the next, so a stream processed frame by frame gives the same result
as processing it in one piece.

## Lifecycle

```
configure(params)     params are complete and checked against info().params
prepare(input shapes) return output shapes; allocate every buffer here
reset()               clear state (start of a run)
process(in, out)      every step; write into the prepared output buffers
fit_begin / fit_accumulate / fit_end   optional, for blocks that learn from data
```

Rules:

- `process()` must not allocate memory, block, or do I/O. Blocks that need I/O (e.g. the CSV
  recorder) set `realtime_safe = false`; the runtime lists them so they are kept out of the
  real-time loop. For FFTs use `dsp::RealFft` (`include/signallab/dsp/fft.hpp`): plan it in
  `prepare()`, then `forward()` / `inverse()` never allocate. The test *no allocation in the
  loop* (`tests/unit/test_alloc.cpp`) runs every built-in block and fails on any `operator
  new` after warm-up; add a new block to it.
- Outputs must be finite. A block that writes NaN or Inf does not pass it on: its outputs are
  invalid for that step, the blocks behind it skip the step, and the live runtime enters the
  safe state after consecutive bad steps (`--safe-bad-data`).
- Learned statistics: accumulate with Welford's update (running mean and sum of squared
  deviations), not Σx² − n·mean², which loses every digit when the spread is small compared
  with the mean.
- Throw `sdk::ConfigError` from `configure()` or `prepare()` for anything the user can fix
  (bad cut-off, unknown feature name). The engine adds the block id to the message.
- A block may accept more than one input type (`PortSpec::also_accepts`).

## Writing a block

```cpp
#include "signallab/sdk/block.hpp"

class Gain : public signallab::sdk::Block {
public:
    static signallab::sdk::BlockInfo info() {
        using namespace signallab::sdk;
        BlockInfo i;
        i.id = "filter.gain";                 // unique, "category.name"
        i.category = "Filter";
        i.title = "Gain";
        i.description = "Multiplies every sample by k.";
        i.inputs  = {{"in",  PortType::Frame, "input samples"}};
        i.outputs = {{"out", PortType::Frame, "scaled samples"}};
        i.params  = {number("k", "Gain", 2.0, -100, 100)};
        return i;
    }
    void configure(const nlohmann::json& p) override { k_ = p["k"]; }
    std::vector<signallab::sdk::Shape> prepare(const std::vector<signallab::sdk::Shape>& in) override {
        return {in[0]};                       // same shape as the input
    }
    void process(const signallab::sdk::Buffer* const* in, signallab::sdk::Buffer* const* out) override {
        const auto& x = in[0]->data;
        for (std::size_t i = 0; i < x.size(); ++i) out[0]->data[i] = k_ * x[i];
    }
private:
    double k_ = 1.0;
};
```

Register it in `src/blocks/builtin.cpp` (or in your own registry):

```cpp
registry.add(Gain::info(), &signallab::sdk::create<Gain>);
```

That is all: the block now appears in `signallab-runtime blocks`, can be used in pipeline
files, and builds for Windows and QNX. `tests/unit/test_sdk_engine.cpp` registers exactly
such a block to keep this guarantee tested.

### Learning blocks

Set `info.fittable = true` and implement `fit_begin()`, `fit_accumulate(inputs)` and
`fit_end()`. `fit_end()` returns the learned values as JSON; the engine stores them in the
block's parameters under `"learned"` and passes them back through `configure()`.
`signallab-runtime run p.json --fit N` learns from the first N steps, then runs.

### Parameters that change while running

Wrap a parameter in `tunable(...)` (e.g. `tunable(number("threshold", ...))`) when the block
can take a new value from `configure()` alone, keeping what it learned and its state.
`Engine::set_param(block, key, value)` validates the value like a pipeline file, calls
`configure()` between two steps and keeps it in `resolved_pipeline()`; the live runtime exposes
it as the `set` command and `DCMD_SIGNALLAB_SET` ([PROTOCOL.md](PROTOCOL.md)). `configure()`
must not allocate buffers whose size `prepare()` set for a tunable parameter.

### Hardware blocks: pins and safe state

Blocks that use the board set `hardware = true` and override

- `pins()`: the GPIOs they use, with a function and whether they drive them. The engine lists
  them (`Engine::pins()`, Studio's Pins page) and refuses a pipeline in which a pin is driven
  by two blocks or driven by one and read by another (`engine::pipeline_pins()` and
  `engine::pin_conflicts()` work without loading the pipeline);
- `safe_state()` (output blocks): drive the configured safe output. While the engine is in its
  safe state (`enter_safe_state()`), hardware output blocks are not processed; `reset()` (via
  `leave_safe_state()`) returns them to normal.

## Built-in blocks

| Category | Blocks |
|---|---|
| Source | `source.accel` (board accelerometer, paces live runs), `source.tach` (fan speed), `source.udp` (samples streamed over UDP, float32 or text; paces live runs), `source.generator`, `source.recording` (CSV column as frames), `source.table` (one table row per step: features), `source.rows` (one text line per step: a frame), `source.constant` |
| Filter | `filter.butterworth` (IIR, SOS), `filter.fir` (window design or coefficients; from 64 taps by overlap-save FFT) |
| Analysis | `analysis.spectrum` (amplitude spectrum, optional exponential averaging over frames), `analysis.envelope` (band-pass + Hilbert envelope + envelope spectrum, for bearing defects), `analysis.order_track` (computed order tracking: vibration resampled from time to shaft angle with the measured speed, cubic interpolation; its spectrum is an order spectrum), `analysis.tsa` (time synchronous average over whole revolutions), `analysis.speed_estimate` (shaft speed from the vibration, without a tachometer: harmonic sum over a long window, refined between bins) |
| Features | `features.time` (RMS, peak, crest, kurtosis, std; *extended*: + skewness, peak-to-peak, shape / impulse / clearance factors), `features.spectral` (centroid, spread, entropy, flatness, roll-off), `features.velocity` (ISO 20816 velocity RMS in mm/s from an acceleration spectrum, zones A–D, zone-D event), `features.band` (band power), `features.order` (amplitudes at shaft-speed orders, optional speed² normalisation), `features.merge`, `features.formula` (a value from a formula over the input's values, e.g. `Temperature - 0.5 * Pressure` or `if(rms > 2, rms, 0)`, names with spaces in brackets: `[Volume Flow RateRMS]`; operators, comparisons, `and`/`or`/`not`, `abs`, `sqrt`, `min`, `max`, `clamp`, `if` and more; parsed once, evaluated without allocating; its `alarm` output is active while the value is not 0), `features.window` (the last N feature vectors), `features.gear` (gear metrics from the synchronous average: FM0, FM4, NA4, M6A, RMS of the signal and the residual, mesh amplitude) |
| Detect | `detect.threshold` (hysteresis, debounce, latch), `detect.zscore`, `detect.mahalanobis` (learned mean and covariance, Cholesky solve; `estimator = mcd`: robust Minimum Covariance Determinant for baselines with some faulty frames), `detect.limit` (alarm limit learned from the baseline: factor × quantile), `detect.ewma` (EWMA drift chart), `detect.cusum` (two-sided CUSUM) |
| AI | `ml.model`: runs a model trained in Python (`signallab.model/1`: scalers, linear and logistic models, trees and forests, gradient boosting, isolation forest, k-NN, MLP, PCA monitoring); see [PYTHON_BLOCKS.md](PYTHON_BLOCKS.md); `ml.onnx`: runs an ONNX model with SignalLab's interpreter; see [ONNX.md](ONNX.md) |
| Prognosis | `prognosis.rul` (exponential or linear degradation trend above the learned baseline; RUL with confidence band; maintenance-due event; `method = bayesian` with a `prior` learned from a fleet of run-to-failure recordings gives a sound estimate from the first points) |
| Output | `output.gpio`, `output.pwm`, `output.recorder` (CSV, not real-time safe) |

Note on fitting: `Engine::fit()` learns in stages. Blocks downstream of a block that is
learning are skipped; a fittable block behind another one (e.g. `detect.limit` or `detect.cusum`
on a Mahalanobis score) learns in a later stage over the same steps, with the blocks before it
running with what they learned.

## Pipeline files

```json
{
  "format": "signallab.pipeline/1",
  "name": "fan_basic",
  "blocks": [
    {"id": "fan",  "type": "source.generator",   "params": {"fs": 3200, "frame_size": 1024}},
    {"id": "hp",   "type": "filter.butterworth", "params": {"kind": "highpass", "order": 2, "cutoff_hz": 10},
                   "inputs": {"in": "fan.out"}},
    {"id": "spec", "type": "analysis.spectrum",  "inputs": {"in": "hp.out"}}
  ]
}
```

Blocks run in file order; an input refers to an earlier block's output as `"block.port"`.
Parameters left out take their defaults. Full example: `examples/fan_basic.slpipe.json`.

## Command line

```
signallab-runtime blocks                     # catalogue as JSON (ids, ports, parameters)
signallab-runtime validate pipeline.json     # load and check, nothing is run
signallab-runtime run pipeline.json --out results/ [--input rec.csv] [--max-steps N] [--fit N]
```

`run` writes `summary.json` (steps, per-block timing, platform) plus whatever the pipeline's
recorders write. Exit codes: 0 ok, 2 usage, 3 pipeline error, 4 runtime error.

## Testing a block

- Analytic tests in `tests/unit/test_blocks.cpp`: expected values from mathematics
  (e.g. a bin-centred sine of amplitude a reads a in the spectrum).
- Streaming test: frame-by-frame output equals processing the whole signal at once.
- Where a reference exists, parity with SciPy (`tests/parity/`, fixtures generated by
  `python/tools/make_*_fixtures.py`).
- No allocation in `process()`: add the block to `tests/unit/test_alloc.cpp`.
- Damaged input: loaders are fuzzed in `tests/unit/test_fuzz.cpp` (set `SIGNALLAB_FUZZ_ROUNDS`
  for a longer run).
- Run the same tests on QNX: `scripts\qnx-test.cmd`.
- Algorithm regression against SciPy / NumPy and the cost of every block:
  `scripts\analysis\wp2_correctness.py`, `scripts\analysis\wp3_bench.py` (`signallab-bench`).
