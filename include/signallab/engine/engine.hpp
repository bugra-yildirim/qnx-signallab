#pragma once

// Loads a pipeline definition, wires blocks together and runs them step by step.
// Same code on Windows (Studio, CLI) and QNX (runtime).
//
// Pipeline file (format "signallab.pipeline/1"):
//   {
//     "format": "signallab.pipeline/1",
//     "name": "fan_basic",
//     "blocks": [
//       {"id": "src", "type": "source.generator", "params": {...}},
//       {"id": "bp",  "type": "filter.butterworth", "params": {...}, "inputs": {"in": "src.out"}}
//     ]
//   }
// Blocks run in file order; an input may only reference an earlier block's output.

#include "signallab/sdk/block.hpp"
#include "signallab/sdk/registry.hpp"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace signallab {
namespace engine {

constexpr const char* kPipelineFormat = "signallab.pipeline/1";

struct BlockStats {
    std::uint64_t runs = 0;
    double total_us = 0.0;
    double max_us = 0.0;
    double last_us = 0.0;
};

// One board pin used by the pipeline.
struct PinAssignment {
    int gpio = -1;
    std::string block;     // block id
    std::string function;  // what the pin does
    bool output = false;
};

class Engine {
public:
    explicit Engine(const sdk::Registry& registry);
    ~Engine();
    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;

    // Validates, configures and prepares every block. Throws sdk::ConfigError with a
    // message that names the block and the problem.
    void load(const nlohmann::json& pipeline);

    // Resets block state and counters.
    void reset();

    // Resets one block (e.g. acknowledging a latched alarm). False if the id is unknown.
    bool reset_block(const std::string& id);

    // Runs one step. Returns false (and does nothing) once a source reports end of stream.
    bool step();

    // Learning: runs up to `max_steps` steps feeding fittable blocks instead of running them,
    // then returns {"<block id>": <learned>, ...}. Blocks downstream of a fittable block
    // are skipped during fitting. Call load() again with the learned values to use them.
    nlohmann::json fit(std::uint64_t max_steps);

    std::uint64_t steps() const { return steps_; }
    std::size_t size() const;
    const std::string& block_id(std::size_t i) const;
    const std::string& block_type(std::size_t i) const;
    const sdk::BlockInfo& block_info(std::size_t i) const;
    const BlockStats& block_stats(std::size_t i) const;

    // "block.port" → buffer, or nullptr if unknown.
    const sdk::Buffer* find_output(const std::string& ref) const;

    // The loaded pipeline with every parameter resolved (defaults filled in).
    const nlohmann::json& resolved_pipeline() const { return resolved_; }

    // Any block that is not realtime-safe (e.g. file recorders), for live-mode warnings.
    std::vector<std::string> non_realtime_blocks() const;

    // "<block id>: <reason>" for every block that is not ready (e.g. not fitted).
    std::vector<std::string> unready_blocks() const;

    // True if a source paces itself by waiting for data (hardware sensor).
    bool self_paced() const;

    // Duration of one step in seconds, from the first frame source (0 if none).
    double frame_period_s() const;

    // Board pins used by hardware blocks, sorted by GPIO number. load() refuses pipelines in
    // which a pin is driven by two blocks, or driven by one block and read by another.
    const std::vector<PinAssignment>& pins() const { return pins_; }

    // Safe state: hardware output blocks drive their configured safe outputs and are no
    // longer processed until leave_safe_state() (or reset()). The rest of the pipeline keeps
    // running, so monitoring continues.
    void enter_safe_state(const std::string& reason);
    void leave_safe_state();
    bool in_safe_state() const { return safe_; }

    // Bad data: a block whose output holds NaN or Inf in a step does not pass it on; its
    // outputs are invalid for that step, so the blocks behind it skip the step and keep their
    // state (no alarm is computed from garbage). The live runtime turns consecutive bad steps
    // into a safe state.
    bool last_step_bad() const { return step_bad_; }

    // Changes a tunable parameter of a loaded block between steps (live tuning): validated like
    // a pipeline file, applied with the block's configure(), kept in resolved_pipeline().
    // Returns "" or why it was refused. Allocates; call it between steps, not from process().
    std::string set_param(const std::string& block_id, const std::string& key, const nlohmann::json& value);
    std::uint64_t bad_data_steps() const { return bad_steps_; }
    const std::string& bad_data_block() const { return bad_block_; }
    const std::string& safe_reason() const { return safe_reason_; }

    // Access to blocks and buffers for telemetry.
    std::size_t output_count(std::size_t i) const;
    const sdk::Buffer& output(std::size_t i, std::size_t port) const;

private:
    struct Node;
    bool run_step(bool fitting);

    const sdk::Registry& registry_;
    std::vector<std::unique_ptr<Node>> nodes_;
    nlohmann::json resolved_;
    std::vector<PinAssignment> pins_;
    std::uint64_t steps_ = 0;
    bool safe_ = false;
    bool step_bad_ = false;
    std::uint64_t bad_steps_ = 0;
    std::string bad_block_;
    std::string safe_reason_;
};

// Pins used by the hardware blocks of a pipeline, without loading it (no board needed), so a
// pin panel can show a pipeline that does not load. Blocks with invalid parameters are
// skipped. Sorted by GPIO number.
std::vector<PinAssignment> pipeline_pins(const sdk::Registry& registry, const nlohmann::json& pipeline);

// One message per pin that is driven by two blocks, or driven by one and read by another.
std::vector<std::string> pin_conflicts(const std::vector<PinAssignment>& pins);

// Reads a JSON file; throws ConfigError with the path on failure.
nlohmann::json read_json_file(const std::string& path);

}  // namespace engine
}  // namespace signallab
