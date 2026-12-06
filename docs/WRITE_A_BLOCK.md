# Write your own predictive-maintenance block

**You will build** `detect.my_ewma`, an EWMA drift detector, as a SignalLab block: about 100 lines
of C++ that appear in Studio's catalogue with a generated settings panel, learn a healthy
baseline, run in the simulator, and run unchanged in the real-time loop on QNX 8.0.

**You will learn** how a block declares typed ports and parameters, how the engine prepares
and runs it, the real-time rules for `process()`, how learning (`fit`) works, and how to test
a block on Windows and on QNX.

**Time:** 30–45 minutes. **Requires:** the source build from the README (Visual Studio, Qt;
the QNX SDP for the last step).

## 1. Why an EWMA detector

A threshold on a single frame catches sudden faults. Slow wear moves the mean of a feature by
less than its frame-to-frame noise, so a single frame never looks wrong. An exponentially
weighted moving average,

```
ewma = λ·x + (1 − λ)·ewma
```

averages the noise away while following the drift. If x has a healthy mean μ and standard
deviation σ, the EWMA's own standard deviation is σ·√(λ / (2 − λ)), so the score

```
score = |ewma − μ| / (σ·√(λ / (2 − λ)))
```

reads in "sigmas" like the z-score block, but for the average.

SignalLab already ships an EWMA block (`detect.ewma`). You write your own under another id,
`detect.my_ewma`: block ids must be unique, and the registry refuses an id registered twice.

## 2. The block's description

Create `src/blocks/my_ewma.cpp`. A block starts with a static `info()`: an id, a category for the
catalogue, typed inputs and outputs, and parameters with ranges, units and help text. Studio
builds the settings panel from this; the engine validates pipeline files against it.

```cpp
// EWMA drift detector.

#include "blocks_internal.hpp"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace signallab {
namespace blocks {
namespace {

using namespace sdk;

class MyEwma : public Block {
public:
    static BlockInfo info() {
        BlockInfo i;
        i.id = "detect.my_ewma";
        i.category = "Detect";
        i.title = "My EWMA drift";
        i.description = "Exponentially weighted moving average of a value, as a distance from its healthy "
                        "baseline in standard deviations of the average. Sensitive to slow drifts.";
        i.inputs = {{"in", PortType::Scalar, "value to watch (or a feature)", {PortType::Features}}};
        i.outputs = {{"score", PortType::Scalar, "distance of the average from the baseline, in sigmas"}};
        i.params = {text("feature", "Feature", "", "feature name when the input is a feature vector"),
                    number("lambda", "Smoothing", 0.2, 0.01, 1.0, "", "weight of the newest value")};
        i.stateful = true;   // keeps the average between steps
        i.fittable = true;   // learns mu and sigma from healthy data
        return i;
    }
```

The input takes a `Scalar` and also accepts `Features` (the fourth field of the port), so it
can watch one named feature, e.g. `rms` from `features.time`.

## 3. Configure and prepare

`configure()` receives the parameters already merged with their defaults and range-checked.
`prepare()` receives the input shapes and returns the output shapes. **Allocate and check
everything here**: throw `ConfigError` for anything the user can fix; the engine prefixes the
block id and Studio shows the message under the pipeline.

```cpp
    void configure(const nlohmann::json& p) override {
        feature_ = p["feature"];
        lambda_ = p["lambda"];
        learned_ = p.contains("learned") ? p["learned"] : nlohmann::json();
    }

    std::vector<Shape> prepare(const std::vector<Shape>& in) override {
        index_ = 0;
        if (in[0].type == PortType::Features) {
            const auto it = std::find(in[0].names.begin(), in[0].names.end(), feature_);
            if (it == in[0].names.end()) throw ConfigError("input has no feature '" + feature_ + "'");
            index_ = static_cast<std::size_t>(it - in[0].names.begin());
        }
        fitted_ = !learned_.is_null();
        if (fitted_) {
            mean_ = learned_.at("mean").get<double>();
            const double std = learned_.at("std").get<double>();
            // Standard deviation of the EWMA of independent values with this spread.
            sigma_ = std::max(std * std::sqrt(lambda_ / (2.0 - lambda_)), 1e-12);
        }
        Shape s;
        s.type = PortType::Scalar;
        s.size = 1;
        return {s};
    }

    bool ready(std::string* why) const override {
        if (!fitted_ && why) *why = "not fitted: learn a healthy baseline first";
        return fitted_;
    }
```

`ready()` tells the live runtime not to start before a baseline exists (Studio then learns one
on the target first).

## 4. Process: the real-time part

`process()` runs every step inside the `SCHED_FIFO` loop on QNX. The rules: **no memory
allocation, no blocking, no I/O**, only arithmetic on the prepared buffers.

```cpp
    void reset() override { ewma_ = mean_; }

    void process(const Buffer* const* in, Buffer* const* out) override {
        const double x = in[0]->data[index_];
        ewma_ = lambda_ * x + (1.0 - lambda_) * ewma_;
        out[0]->data[0] = fitted_ ? std::fabs(ewma_ - mean_) / sigma_ : 0.0;
    }
```

## 5. Learning the baseline

The engine's `fit()` feeds healthy steps to every fittable block and stores what
`fit_end()` returns under `params.learned`; `configure()` reads it back (step 3).

```cpp
    void fit_begin() override { fit_mean_ = fit_m2_ = 0.0; n_ = 0; }

    void fit_accumulate(const Buffer* const* in) override {
        // Welford's update: stable for any offset (the sum of squares minus n times the squared
        // mean loses its digits when the mean is large compared with the spread).
        const double x = in[0]->data[index_];
        ++n_;
        const double d = x - fit_mean_;
        fit_mean_ += d / static_cast<double>(n_);
        fit_m2_ += d * (x - fit_mean_);
    }

    nlohmann::json fit_end() override {
        if (n_ < 2) throw ConfigError("detect.my_ewma needs at least 2 frames to fit");
        return {{"mean", fit_mean_}, {"std", std::sqrt(fit_m2_ / static_cast<double>(n_ - 1))}};
    }

private:
    std::string feature_;
    double lambda_ = 0.2, mean_ = 0, sigma_ = 1, ewma_ = 0;
    nlohmann::json learned_;
    bool fitted_ = false;
    std::size_t index_ = 0;
    double fit_mean_ = 0, fit_m2_ = 0;
    long long n_ = 0;
};

}  // namespace

void register_my_ewma(sdk::Registry& r) { r.add(MyEwma::info(), &sdk::create<MyEwma>); }

}  // namespace blocks
}  // namespace signallab
```

## 6. Register and build

Three one-line changes:

- `src/blocks/blocks_internal.hpp`: `void register_my_ewma(sdk::Registry& r);`
- `src/blocks/builtin.cpp`, in `register_builtin_blocks()`: `register_my_ewma(registry);`
- `CMakeLists.txt`, in `add_library(signallab_core ...)`: `src/blocks/my_ewma.cpp`

```bat
scripts\build-windows.cmd windows-release
build\windows-release\signallab-runtime.exe blocks | findstr detect.my_ewma
```

## 7. Test it

Add `tests/unit/test_my_ewma.cpp` (and list it under `add_executable(signallab_tests ...)`): a
generated signal, `features.time`, and the new block. Healthy, the score stays small; with 2 %
more vibration, which a single frame cannot distinguish from noise, the average clearly drifts.

```cpp
#include "signallab/blocks/builtin.hpp"
#include "signallab/engine/engine.hpp"

#include <doctest/doctest.h>

using namespace signallab;
using nlohmann::json;

TEST_CASE("My EWMA drift: quiet on the baseline, rises when the value drifts") {
    auto make = [](double amp) {
        return json{{"format", engine::kPipelineFormat},
                    {"blocks", {{{"id", "src"}, {"type", "source.generator"},
                                 {"params", {{"fs", 3200}, {"frame_size", 512}, {"tone_freqs_hz", {50}},
                                             {"tone_amps", {amp}}, {"noise_std", 0.05}}}},
                                {{"id", "stats"}, {"type", "features.time"}, {"inputs", {{"in", "src.out"}}}},
                                {{"id", "drift"}, {"type", "detect.my_ewma"}, {"params", {{"feature", "rms"}}},
                                 {"inputs", {{"in", "stats.out"}}}}}}};
    };
    engine::Engine e(blocks::builtin_registry());
    json p = make(1.0);
    e.load(p);
    CHECK(e.unready_blocks().size() == 1);
    const json learned = e.fit(50);
    p["blocks"][2]["params"]["learned"] = learned["drift"];
    e.load(p);
    double worst = 0;
    for (int i = 0; i < 100; ++i) {
        REQUIRE(e.step());
        worst = std::max(worst, e.find_output("drift.score")->data[0]);
    }
    CHECK(worst < 5.0);

    json drifted = make(1.02);  // 2 % more vibration: small for one frame, clear for the average
    drifted["blocks"][2]["params"]["learned"] = learned["drift"];
    e.load(drifted);
    for (int i = 0; i < 30; ++i) REQUIRE(e.step());
    CHECK(e.find_output("drift.score")->data[0] > 10.0);
}
```

```bat
build\windows-release\signallab_tests.exe -tc="My EWMA*"
```

## 8. Use it in Studio

Start `build\windows-release\signallab-studio.exe`. The block is already in the catalogue
under **Detect → My EWMA drift**, with a settings panel generated from `info()`:

1. **File → Open example → fan_live.slpipe.json**, select the `stats` block.
2. Double-click **My EWMA drift**: it is inserted after `stats` and wired to `stats.out`.
3. Set **Block id** to `drift` (Enter) and **Feature** to `rms`, then **Save**.
4. Point the `alarm` block's input at `drift.score` (its threshold is in sigmas, as before).
5. **Learn baseline**, then **Run on Windows (simulated board)** with an injected imbalance,
   and plot `drift.score`.

## 9. Run it on QNX

```bat
scripts\build-qnx.cmd
```

In Studio: **Live → Run on: QNX 8.0 target → Deploy and run**. Studio installs the new QNX
build, learns the baseline on the target and runs your block in the real-time loop. The
**Compare** page runs the pipeline on Windows and on QNX with the same simulated data and
shows that your block gives the same numbers on both.

## What you did

- Declared a block (ports, parameters) once; Studio's UI and the engine's validation follow.
- Kept `process()` real-time safe; everything that can fail happens in `prepare()`.
- Learned a baseline with `fit` and stored it in the pipeline.
- Ran the same code in the Windows simulator and in a `SCHED_FIFO` loop on QNX 8.0.

More: [docs/BLOCK_SDK.md](BLOCK_SDK.md) (lifecycle, hardware blocks, pins and safe states).
