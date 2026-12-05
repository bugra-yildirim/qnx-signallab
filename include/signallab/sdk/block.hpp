#pragma once

// The block interface. Every algorithm in SignalLab is a Block; the same class
// runs inside Studio on Windows and inside the runtime on QNX.
//
// Lifecycle (called by the engine):
//   configure(params)            once, params already validated against info().params
//   prepare(input_shapes)        once, returns output shapes; allocate everything here
//   reset()                      before a run and whenever state must start over
//   process(inputs, outputs)     every step; must not allocate or block
//   fit_*                        optional learning from data (fittable blocks only)

#include "signallab/sdk/params.hpp"
#include "signallab/sdk/types.hpp"

#include <nlohmann/json.hpp>

#include <memory>
#include <string>
#include <vector>

namespace signallab {
namespace sdk {

struct PortSpec {
    std::string name;
    PortType type;
    std::string description;
    std::vector<PortType> also_accepts = {};  // inputs only: other types the block can handle

    bool accepts(PortType t) const {
        if (t == type) return true;
        for (auto a : also_accepts) if (a == t) return true;
        return false;
    }
};

// A board pin a hardware block uses (BCM GPIO number). The engine refuses pipelines in
// which two blocks drive the same pin or a block drives a pin another block reads.
struct PinUse {
    int gpio = -1;
    std::string function;  // e.g. "alarm LED", "I2C SDA (accelerometer)"
    bool output = false;   // driven by the block
};

struct BlockInfo {
    std::string id;        // e.g. "filter.butterworth"
    int version = 1;
    std::string category;  // Source, Filter, Analysis, Features, Detect, Prognosis, Output
    std::string title;
    std::string description;
    std::vector<PortSpec> inputs;
    std::vector<PortSpec> outputs;
    std::vector<ParamSpec> params;
    bool stateful = false;       // keeps state between steps
    bool fittable = false;       // can learn parameters from data
    bool realtime_safe = true;   // false for blocks that do file I/O etc.
    bool self_paced = false;     // source whose process() waits for data (paces live runs)
    bool hardware = false;       // uses the io::IoBackend
};

class Block {
public:
    virtual ~Block() = default;

    // `params` is complete (defaults merged) and type/range checked.
    virtual void configure(const nlohmann::json& params) = 0;

    // Input shapes are in info().inputs order. Returns output shapes in info().outputs order.
    // Throws ConfigError if the inputs cannot be handled.
    virtual std::vector<Shape> prepare(const std::vector<Shape>& inputs) = 0;

    virtual void reset() {}

    // `in[i]` / `out[i]` follow info().inputs / info().outputs order.
    virtual void process(const Buffer* const* in, Buffer* const* out) = 0;

    // Sources return true when they have no more data (offline runs).
    virtual bool end_of_stream() const { return false; }

    // False while a fittable block has not learned its parameters yet; the runtime refuses
    // to run live in that state. `why` explains what is missing.
    virtual bool ready(std::string* /*why*/) const { return true; }

    // Learning (fittable blocks): begin, accumulate inputs step by step, finish.
    // fit_end() returns the learned values; configure() must accept them under "learned".
    virtual void fit_begin() {}
    virtual void fit_accumulate(const Buffer* const* /*in*/) {}
    virtual nlohmann::json fit_end() { return nullptr; }

    // Hardware blocks: the pins they use, known after configure().
    virtual std::vector<PinUse> pins() const { return {}; }

    // Hardware output blocks: drive the outputs to the block's configured safe state. Called
    // when the runtime loses control (sensor data stopped, deadlines missed, shutting down).
    // While the engine is in safe state these blocks are not processed; reset() leaves it.
    virtual void safe_state() {}
};

using BlockFactory = std::unique_ptr<Block> (*)();

}  // namespace sdk
}  // namespace signallab
