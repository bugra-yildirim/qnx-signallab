#include "signallab/engine/engine.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <map>
#include <set>

namespace signallab {
namespace engine {

using sdk::Buffer;
using sdk::ConfigError;
using sdk::Shape;

struct Engine::Node {
    std::string id;
    std::string type;
    const sdk::BlockInfo* info = nullptr;
    std::unique_ptr<sdk::Block> block;
    std::vector<Buffer> outputs;
    std::vector<const Buffer*> inputs;        // resolved producer buffers
    std::vector<Buffer*> output_ptrs;
    BlockStats stats;
    bool fit_target = false;                  // fittable block being fitted
    std::uint64_t fit_frames = 0;             // frames it received while fitting
};

Engine::Engine(const sdk::Registry& registry) : registry_(registry) {}
Engine::~Engine() = default;

namespace {

std::pair<std::string, std::string> split_ref(const std::string& ref) {
    const auto dot = ref.find('.');
    if (dot == std::string::npos || dot == 0 || dot + 1 == ref.size()) {
        throw ConfigError("input reference '" + ref + "' must look like 'block.port'");
    }
    return {ref.substr(0, dot), ref.substr(dot + 1)};
}

}  // namespace

void Engine::load(const nlohmann::json& pipeline) {
    nodes_.clear();
    pins_.clear();
    steps_ = 0;
    safe_ = false;
    safe_reason_.clear();

    if (!pipeline.is_object()) throw ConfigError("pipeline must be a JSON object");
    if (pipeline.value("format", "") != kPipelineFormat) {
        throw ConfigError(std::string("pipeline 'format' must be \"") + kPipelineFormat + "\"");
    }
    if (!pipeline.contains("blocks") || !pipeline.at("blocks").is_array() ||
        pipeline.at("blocks").empty()) {
        throw ConfigError("pipeline must contain a non-empty 'blocks' list");
    }

    resolved_ = pipeline;
    std::map<std::string, Node*> by_id;
    std::size_t index = 0;

    for (const auto& def : pipeline.at("blocks")) {
        const std::string where = "blocks[" + std::to_string(index) + "]";
        if (!def.is_object()) throw ConfigError(where + " must be an object");
        const std::string id = def.value("id", "");
        const std::string type = def.value("type", "");
        if (id.empty()) throw ConfigError(where + ": 'id' is required");
        if (id.find('.') != std::string::npos) throw ConfigError("block id '" + id + "' must not contain '.'");
        if (by_id.count(id)) throw ConfigError("block id '" + id + "' is used twice");
        if (type.empty()) throw ConfigError("block '" + id + "': 'type' is required");

        auto node = std::make_unique<Node>();
        node->id = id;
        node->type = type;
        node->info = &registry_.info(type);
        node->block = registry_.create(type);

        // Parameters
        const auto params = sdk::resolve_params(id, node->info->params,
                                                def.contains("params") ? def.at("params") : nlohmann::json());
        try {
            node->block->configure(params);
        } catch (const ConfigError& e) {
            throw ConfigError("block '" + id + "': " + e.what());
        }
        resolved_["blocks"][index]["params"] = params;

        // Inputs
        const auto& in_specs = node->info->inputs;
        const nlohmann::json in_defs = def.contains("inputs") ? def.at("inputs") : nlohmann::json::object();
        if (!in_defs.is_object()) throw ConfigError("block '" + id + "': 'inputs' must be an object");
        std::vector<Shape> in_shapes;
        for (const auto& spec : in_specs) {
            if (!in_defs.contains(spec.name)) {
                throw ConfigError("block '" + id + "': input '" + spec.name + "' is not connected");
            }
            const auto ref = in_defs.at(spec.name).get<std::string>();
            const auto [src_id, src_port] = split_ref(ref);
            auto it = by_id.find(src_id);
            if (it == by_id.end()) {
                throw ConfigError("block '" + id + "': input '" + spec.name + "' refers to '" + src_id +
                                  "', which is not an earlier block");
            }
            Node* src = it->second;
            const auto& outs = src->info->outputs;
            auto pit = std::find_if(outs.begin(), outs.end(), [&](const sdk::PortSpec& p) { return p.name == src_port; });
            if (pit == outs.end()) {
                throw ConfigError("block '" + id + "': '" + src_id + "' has no output '" + src_port + "'");
            }
            const Buffer& buf = src->outputs[static_cast<std::size_t>(pit - outs.begin())];
            if (!spec.accepts(buf.shape.type)) {
                throw ConfigError("block '" + id + "': input '" + spec.name + "' expects " + sdk::to_string(spec.type) +
                                  " but '" + ref + "' is " + sdk::to_string(buf.shape.type));
            }
            node->inputs.push_back(&buf);
            in_shapes.push_back(buf.shape);
        }
        for (auto it = in_defs.begin(); it != in_defs.end(); ++it) {
            const bool known = std::any_of(in_specs.begin(), in_specs.end(),
                                           [&](const sdk::PortSpec& p) { return p.name == it.key(); });
            if (!known) throw ConfigError("block '" + id + "' has no input named '" + it.key() + "'");
        }

        // Prepare and allocate outputs
        std::vector<Shape> out_shapes;
        try {
            out_shapes = node->block->prepare(in_shapes);
        } catch (const ConfigError& e) {
            throw ConfigError("block '" + id + "': " + e.what());
        }
        if (out_shapes.size() != node->info->outputs.size()) {
            throw ConfigError("block '" + id + "': prepare() returned the wrong number of outputs");
        }
        node->outputs.resize(out_shapes.size());
        double in_step_hz = 0.0;
        for (const auto& s : in_shapes) in_step_hz = std::max(in_step_hz, s.step_hz);
        for (std::size_t i = 0; i < out_shapes.size(); ++i) {
            auto& os = out_shapes[i];
            if (os.step_hz <= 0) {
                os.step_hz = (os.type == sdk::PortType::Frame && os.rate > 0 && os.size > 0)
                                 ? os.rate / static_cast<double>(os.size)
                                 : in_step_hz;
            }
            if (out_shapes[i].type != node->info->outputs[i].type) {
                throw ConfigError("block '" + id + "': output '" + node->info->outputs[i].name +
                                  "' has the wrong type");
            }
            node->outputs[i].allocate(out_shapes[i]);
        }
        for (auto& b : node->outputs) node->output_ptrs.push_back(&b);

        for (const auto& p : node->block->pins()) pins_.push_back({p.gpio, id, p.function, p.output});

        by_id[id] = node.get();
        nodes_.push_back(std::move(node));
        ++index;
    }

    // Pin conflicts: a driven pin must have exactly one user.
    std::stable_sort(pins_.begin(), pins_.end(), [](const PinAssignment& a, const PinAssignment& b) { return a.gpio < b.gpio; });
    const auto conflicts = pin_conflicts(pins_);
    if (!conflicts.empty()) throw ConfigError(conflicts.front());
    reset();
}

std::vector<std::string> pin_conflicts(const std::vector<PinAssignment>& pins) {
    std::vector<std::string> out;
    for (std::size_t i = 0; i < pins.size(); ++i) {
        for (std::size_t j = i + 1; j < pins.size(); ++j) {
            if (pins[j].gpio != pins[i].gpio) continue;
            if (!pins[i].output && !pins[j].output) continue;  // two readers share an input
            out.push_back("GPIO" + std::to_string(pins[i].gpio) + " is used twice: '" + pins[i].block + "' (" +
                          pins[i].function + ") and '" + pins[j].block + "' (" + pins[j].function + ")");
        }
    }
    return out;
}

std::vector<PinAssignment> pipeline_pins(const sdk::Registry& registry, const nlohmann::json& pipeline) {
    std::vector<PinAssignment> pins;
    if (!pipeline.is_object() || !pipeline.contains("blocks") || !pipeline["blocks"].is_array()) return pins;
    for (const auto& def : pipeline["blocks"]) {
        try {
            const std::string type = def.value("type", "");
            if (!registry.has(type) || !registry.info(type).hardware) continue;
            auto block = registry.create(type);
            block->configure(sdk::resolve_params(def.value("id", ""), registry.info(type).params,
                                                 def.contains("params") ? def.at("params") : nlohmann::json()));
            for (const auto& p : block->pins()) pins.push_back({p.gpio, def.value("id", ""), p.function, p.output});
        } catch (const std::exception&) {
            // invalid parameters: the pipeline editor reports them; nothing to show here
        }
    }
    std::stable_sort(pins.begin(), pins.end(), [](const PinAssignment& a, const PinAssignment& b) { return a.gpio < b.gpio; });
    return pins;
}

void Engine::enter_safe_state(const std::string& reason) {
    if (!safe_) safe_reason_ = reason;
    safe_ = true;
    for (auto& n : nodes_) {
        if (n->info->hardware && !n->info->inputs.empty()) n->block->safe_state();
    }
}

void Engine::leave_safe_state() {
    if (!safe_) return;
    safe_ = false;
    safe_reason_.clear();
    for (auto& n : nodes_) {
        if (n->info->hardware && !n->info->inputs.empty()) n->block->reset();
    }
}

void Engine::reset() {
    steps_ = 0;
    safe_ = false;
    safe_reason_.clear();
    for (auto& n : nodes_) {
        n->block->reset();
        n->stats = BlockStats{};
        for (auto& b : n->outputs) {
            b.valid = false;
            b.active = false;
            b.step = 0;
            std::fill(b.data.begin(), b.data.end(), 0.0);
        }
    }
}

bool Engine::reset_block(const std::string& id) {
    for (auto& n : nodes_) {
        if (n->id == id) {
            n->block->reset();
            return true;
        }
    }
    return false;
}

bool Engine::step() { return run_step(false); }

std::string Engine::set_param(const std::string& block_id, const std::string& key, const nlohmann::json& value) {
    for (std::size_t i = 0; i < nodes_.size(); ++i) {
        auto& n = *nodes_[i];
        if (n.id != block_id) continue;
        const sdk::ParamSpec* spec = nullptr;
        for (const auto& p : n.info->params) {
            if (p.key == key) spec = &p;
        }
        if (!spec) return "block '" + block_id + "' has no parameter '" + key + "'";
        if (!spec->tunable) return "'" + block_id + "." + key + "' cannot change while running (redeploy the pipeline)";
        nlohmann::json params = resolved_["blocks"][i]["params"];
        params[key] = value;
        try {
            const nlohmann::json checked = sdk::resolve_params(block_id, n.info->params, params);
            n.block->configure(checked);
            resolved_["blocks"][i]["params"] = checked;
        } catch (const std::exception& e) {
            return e.what();
        }
        return {};
    }
    return "no block '" + block_id + "'";
}

bool Engine::run_step(bool fitting) {
    for (const auto& n : nodes_) {
        if (n->info->inputs.empty() && n->block->end_of_stream()) return false;
    }
    ++steps_;
    step_bad_ = false;
    for (auto& n : nodes_) {
        bool inputs_ready = true;
        for (const Buffer* in : n->inputs) {
            if (!in->valid || in->step != steps_) {
                inputs_ready = false;
                break;
            }
        }
        if (!inputs_ready || (safe_ && n->info->hardware && !n->info->inputs.empty())) {
            for (auto& b : n->outputs) b.valid = false;
            continue;
        }
        if (fitting && n->fit_target) {
            n->block->fit_accumulate(n->inputs.data());
            ++n->fit_frames;
            for (auto& b : n->outputs) b.valid = false;
            continue;
        }
        const auto t0 = std::chrono::steady_clock::now();
        n->block->process(n->inputs.data(), n->output_ptrs.data());
        const auto t1 = std::chrono::steady_clock::now();
        const double us = std::chrono::duration<double, std::micro>(t1 - t0).count();
        n->stats.runs++;
        n->stats.total_us += us;
        n->stats.last_us = us;
        n->stats.max_us = std::max(n->stats.max_us, us);
        bool finite = true;
        for (const auto& b : n->outputs) {
            for (double v : b.data) finite &= std::isfinite(v);
        }
        if (!finite) {
            // Not passed on (see last_step_bad()); counted once per step.
            for (auto& b : n->outputs) b.valid = false;
            if (!step_bad_) ++bad_steps_;
            step_bad_ = true;
            bad_block_ = n->id;
            continue;
        }
        for (auto& b : n->outputs) {
            b.valid = true;
            b.step = steps_;
        }
    }
    return true;
}

nlohmann::json Engine::fit(std::uint64_t max_steps) {
    // In stages: a fittable block behind another fittable block (e.g. CUSUM on a Mahalanobis
    // score) learns once the blocks before it have learned and run with what they learned.
    nlohmann::json learned = nlohmann::json::object();
    for (int stage = 0;; ++stage) {
        reset();
        bool any = false;
        for (auto& n : nodes_) {
            n->fit_target = n->info->fittable && !learned.contains(n->id);
            n->fit_frames = 0;
            if (n->fit_target) {
                n->block->fit_begin();
                any = true;
            }
        }
        if (!any) break;
        for (std::uint64_t i = 0; i < max_steps; ++i) {
            if (!run_step(true)) break;
        }
        bool progress = false, waiting = false;
        for (auto& n : nodes_) {
            if (!n->fit_target) continue;
            // no frames: it sits behind a block still learning; next stage (or, if nothing
            // moved, fit_end() reports why)
            if (n->fit_frames > 0) {
                learned[n->id] = n->block->fit_end();
                progress = true;
            } else {
                waiting = true;
            }
        }
        for (auto& n : nodes_) n->fit_target = false;
        if (!waiting) break;
        if (!progress) {
            for (auto& n : nodes_) {
                if (n->info->fittable && !learned.contains(n->id)) learned[n->id] = n->block->fit_end();  // throws the reason
            }
            break;
        }
        nlohmann::json p = resolved_;
        for (auto& b : p["blocks"]) {
            const std::string id = b.value("id", "");
            if (learned.contains(id)) b["params"]["learned"] = learned[id];
        }
        load(p);
    }
    reset();
    return learned;
}

std::size_t Engine::size() const { return nodes_.size(); }
const std::string& Engine::block_id(std::size_t i) const { return nodes_.at(i)->id; }
const std::string& Engine::block_type(std::size_t i) const { return nodes_.at(i)->type; }
const sdk::BlockInfo& Engine::block_info(std::size_t i) const { return *nodes_.at(i)->info; }
const BlockStats& Engine::block_stats(std::size_t i) const { return nodes_.at(i)->stats; }

const sdk::Buffer* Engine::find_output(const std::string& ref) const {
    const auto dot = ref.find('.');
    if (dot == std::string::npos) return nullptr;
    const auto id = ref.substr(0, dot);
    const auto port = ref.substr(dot + 1);
    for (const auto& n : nodes_) {
        if (n->id != id) continue;
        for (std::size_t i = 0; i < n->info->outputs.size(); ++i) {
            if (n->info->outputs[i].name == port) return &n->outputs[i];
        }
    }
    return nullptr;
}

std::vector<std::string> Engine::non_realtime_blocks() const {
    std::vector<std::string> v;
    for (const auto& n : nodes_) {
        if (!n->info->realtime_safe) v.push_back(n->id);
    }
    return v;
}

std::vector<std::string> Engine::unready_blocks() const {
    std::vector<std::string> v;
    for (const auto& n : nodes_) {
        std::string why;
        if (!n->block->ready(&why)) v.push_back(n->id + ": " + why);
    }
    return v;
}

bool Engine::self_paced() const {
    for (const auto& n : nodes_) {
        if (n->info->self_paced) return true;
    }
    return false;
}

double Engine::frame_period_s() const {
    for (const auto& n : nodes_) {
        if (!n->info->inputs.empty()) continue;
        for (const auto& b : n->outputs) {
            if (b.shape.type == sdk::PortType::Frame && b.shape.rate > 0) {
                // A snapshot source sets its own step rate (one excerpt every N seconds).
                if (b.shape.step_hz > 0) return 1.0 / b.shape.step_hz;
                return static_cast<double>(b.shape.size) / b.shape.rate;
            }
        }
    }
    // Sources without frames (tables: one row per step) state their step rate themselves.
    for (const auto& n : nodes_) {
        if (!n->info->inputs.empty()) continue;
        for (const auto& b : n->outputs) {
            if (b.shape.step_hz > 0) return 1.0 / b.shape.step_hz;
        }
    }
    return 0.0;
}

std::size_t Engine::output_count(std::size_t i) const { return nodes_.at(i)->outputs.size(); }
const sdk::Buffer& Engine::output(std::size_t i, std::size_t port) const { return nodes_.at(i)->outputs.at(port); }

nlohmann::json read_json_file(const std::string& path) {
    std::ifstream in(path);
    if (!in) throw ConfigError("cannot open '" + path + "'");
    try {
        return nlohmann::json::parse(in);
    } catch (const nlohmann::json::parse_error& e) {
        throw ConfigError("'" + path + "' is not valid JSON: " + e.what());
    }
}

}  // namespace engine
}  // namespace signallab
