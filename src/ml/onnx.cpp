// Loading and running ONNX models (docs/adr/008-onnx.md).

#include "signallab/ml/onnx.hpp"

#include "onnx_internal.hpp"
#include "signallab/sdk/types.hpp"

#include <algorithm>
#include <chrono>
#include <map>
#include <set>
#include <sstream>

namespace signallab {
namespace ml {

using namespace onnx;

namespace {

constexpr std::int64_t kMinOpset = 7, kMaxOpset = 23, kMaxMlOpset = 5;

// Minimum inputs and outputs of each operator, from the ONNX schemas: a node that lacks one
// (a damaged or hand-edited model) is refused before a kernel could read past its inputs.
struct Arity {
    const char* domain;
    const char* op;
    int inputs, outputs;
};
const Arity kArity[] = {
#include "onnx_arity.inc"
};

void check_arity(const Node& n) {
    const std::string domain = n.domain == "ai.onnx" ? std::string() : n.domain;
    if (n.outputs.empty()) throw Error("the node has no outputs");
    for (const Arity& a : kArity) {
        if (n.op != a.op || domain != a.domain) continue;
        const auto need_in = static_cast<std::size_t>(a.inputs), need_out = static_cast<std::size_t>(a.outputs);
        if (n.inputs.size() < need_in) throw Error("needs at least " + std::to_string(need_in) + " inputs");
        for (std::size_t i = 0; i < need_in; ++i) {
            if (n.inputs[i].empty()) throw Error("required input " + std::to_string(i + 1) + " is missing");
        }
        if (n.outputs.size() < need_out) throw Error("needs at least " + std::to_string(need_out) + " outputs");
        for (std::size_t i = 0; i < need_out; ++i) {
            if (n.outputs[i].empty()) throw Error("required output " + std::to_string(i + 1) + " is missing");
        }
        return;
    }
}

struct Step {
    std::string label;  // "name (Op)"
    std::unique_ptr<Kernel> kernel;
    std::vector<const Tensor*> in;
    std::vector<Tensor*> out;
};

}  // namespace

struct OnnxModel::Impl {
    std::vector<std::unique_ptr<Tensor>> values;
    std::vector<Step> steps;
    Tensor* input = nullptr;
    std::string inputName;
    std::vector<std::int64_t> inputShape;
    std::vector<Output> outputs;
    std::vector<const Tensor*> outputTensors;
    std::size_t outputSize = 0;
    std::vector<std::string> labels;
    std::string producer, summary;
    std::size_t parameters = 0, nodes = 0;
};

OnnxModel::OnnxModel() : impl_(std::make_unique<Impl>()) {}
OnnxModel::~OnnxModel() = default;
OnnxModel::OnnxModel(OnnxModel&&) noexcept = default;
OnnxModel& OnnxModel::operator=(OnnxModel&&) noexcept = default;

OnnxModel OnnxModel::from_bytes(const std::string& bytes) {
    OnnxModel m;
    Impl& d = *m.impl_;
    Model model;
    try {
        model = parse_model(bytes);
    } catch (const Error& e) {
        throw sdk::ConfigError(std::string("not a readable ONNX model: ") + e.what());
    }
    if (model.ir_version < 3 || model.ir_version > 12) {
        throw sdk::ConfigError("ONNX IR version " + std::to_string(model.ir_version) + " is not supported (3 to 12)");
    }
    const auto def = model.opsets.find("");
    const std::int64_t opset = def == model.opsets.end() ? kMinOpset : def->second;
    if (opset < kMinOpset || opset > kMaxOpset) {
        throw sdk::ConfigError("ONNX opset " + std::to_string(opset) + " is not supported (" + std::to_string(kMinOpset) + " to " +
                               std::to_string(kMaxOpset) + ")");
    }
    const auto mlIt = model.opsets.find("ai.onnx.ml");
    const std::int64_t mlOpset = mlIt == model.opsets.end() ? 1 : mlIt->second;
    if (mlOpset > kMaxMlOpset) throw sdk::ConfigError("ai.onnx.ml opset " + std::to_string(mlOpset) + " is not supported (1 to 5)");
    d.producer = model.producer + (model.producer_version.empty() ? "" : " " + model.producer_version);

    std::map<std::string, Tensor*> byName;
    std::set<const Tensor*> constant;
    auto add = [&](const std::string& name) {
        d.values.push_back(std::make_unique<Tensor>());
        Tensor* t = d.values.back().get();
        if (!name.empty()) byName[name] = t;
        return t;
    };
    for (auto& [name, t] : model.graph.initializers) {
        Tensor* v = add(name);
        *v = std::move(t);
        constant.insert(v);
        if (!v->is_int) d.parameters += v->size();
    }
    // The one real input (inputs that are initializers are constants)
    for (const auto& vi : model.graph.inputs) {
        if (byName.count(vi.name)) continue;
        if (d.input) throw sdk::ConfigError("the model has more than one input ('" + d.inputName + "', '" + vi.name + "'); SignalLab feeds one");
        if (vi.elem_type != kFloat && vi.elem_type != kDouble) {
            throw sdk::ConfigError("input '" + vi.name + "' is not float (export the model with a float32 input)");
        }
        if (!vi.has_shape || vi.dims.empty()) throw sdk::ConfigError("input '" + vi.name + "' has no fixed shape");
        d.inputName = vi.name;
        for (auto dim : vi.dims) d.inputShape.push_back(dim > 0 ? dim : 1);  // symbolic (batch) dimensions: 1
        d.input = add(vi.name);
        d.input->set_shape(d.inputShape, false);
    }
    if (!d.input) throw sdk::ConfigError("the model has no input");

    // ONNX requires the nodes in topological order; tolerate graphs that are not.
    std::vector<const Node*> order;
    {
        std::set<std::string> known;
        for (const auto& kv : byName) known.insert(kv.first);
        std::vector<const Node*> rest;
        for (const Node& n : model.graph.nodes) rest.push_back(&n);
        while (!rest.empty()) {
            std::vector<const Node*> later;
            for (const Node* n : rest) {
                const bool ready = std::all_of(n->inputs.begin(), n->inputs.end(), [&](const std::string& i) { return i.empty() || known.count(i); });
                if (ready) {
                    order.push_back(n);
                    for (const auto& o : n->outputs) known.insert(o);
                } else {
                    later.push_back(n);
                }
            }
            if (later.size() == rest.size()) {  // a cycle or a missing value: report it at that node below
                order.insert(order.end(), later.begin(), later.end());
                break;
            }
            rest = later;
        }
    }
    std::map<std::string, int> opCount;
    for (const Node* np : order) {
        const Node& n = *np;
        const std::string label = "node '" + (n.name.empty() ? n.op : n.name) + "' (" + n.op + ")";
        try {
            check_arity(n);
            std::unique_ptr<Kernel> k;
            if (n.domain.empty() || n.domain == "ai.onnx") k = make_kernel(n, opset);
            else if (n.domain == "ai.onnx.ml") k = make_ml_kernel(n, mlOpset);
            else throw Error("domain '" + n.domain + "' is not supported");
            Step s;
            bool allConst = true;
            for (const auto& name : n.inputs) {
                if (name.empty()) {
                    s.in.push_back(nullptr);
                    continue;
                }
                const auto it = byName.find(name);
                if (it == byName.end()) throw Error("input '" + name + "' is not produced before this node");
                s.in.push_back(it->second);
                allConst = allConst && constant.count(it->second);
            }
            for (const auto& name : n.outputs) s.out.push_back(name.empty() ? nullptr : add(name));
            for (auto*& o : s.out) if (!o) o = add("");  // optional outputs not used: a scratch tensor
            // First run on the shapes we know: fixes the output shapes and allocates.
            k->run(s.in, s.out);
            const auto lab = k->labels();
            if (!lab.empty() && d.labels.empty()) d.labels = lab;
            // Shapes are fixed, so Shape and Size are constants; so is anything computed only from constants.
            if (allConst || n.op == "Shape" || n.op == "Size") {
                for (auto* o : s.out) constant.insert(o);
            } else {
                s.kernel = std::move(k);
                s.label = label;
                d.steps.push_back(std::move(s));
            }
            ++opCount[(n.domain == "ai.onnx.ml" ? "ml." : "") + n.op];
            ++d.nodes;
        } catch (const sdk::ConfigError&) {
            throw;
        } catch (const std::exception& e) {
            throw sdk::ConfigError(label + ": " + e.what());
        }
    }
    for (const auto& vi : model.graph.outputs) {
        const auto it = byName.find(vi.name);
        if (it == byName.end()) throw sdk::ConfigError("output '" + vi.name + "' is not computed by the graph");
        if (vi.elem_type == kString || vi.elem_type < 0) {
            throw sdk::ConfigError("output '" + vi.name + "' is not a numeric tensor (export labels as int64 and without ZipMap)");
        }
        Output o;
        o.name = vi.name;
        o.shape = it->second->shape;
        o.size = it->second->size();
        d.outputs.push_back(o);
        d.outputTensors.push_back(it->second);
        d.outputSize += o.size;
    }
    if (d.outputs.empty()) throw sdk::ConfigError("the model has no outputs");

    std::ostringstream os;
    os << d.nodes << " nodes:";
    std::vector<std::pair<int, std::string>> ops;
    for (const auto& [op, c] : opCount) ops.push_back({-c, op});
    std::sort(ops.begin(), ops.end());
    for (std::size_t k = 0; k < ops.size(); ++k) os << (k ? ", " : " ") << ops[k].second << (ops[k].first < -1 ? " x" + std::to_string(-ops[k].first) : "");
    os << " · opset " << opset;
    if (mlIt != model.opsets.end()) os << ", ml " << mlOpset;
    os << " · " << d.parameters << " parameters";
    d.summary = os.str();
    return m;
}

const std::string& OnnxModel::input_name() const { return impl_->inputName; }
const std::vector<std::int64_t>& OnnxModel::input_shape() const { return impl_->inputShape; }
std::size_t OnnxModel::input_size() const { return numel(impl_->inputShape); }
const std::vector<OnnxModel::Output>& OnnxModel::outputs() const { return impl_->outputs; }
std::size_t OnnxModel::output_size() const { return impl_->outputSize; }
const std::vector<std::string>& OnnxModel::class_labels() const { return impl_->labels; }
std::string OnnxModel::producer() const { return impl_->producer; }
std::string OnnxModel::summary() const { return impl_->summary; }
std::size_t OnnxModel::parameters() const { return impl_->parameters; }
std::size_t OnnxModel::nodes() const { return impl_->nodes; }

void OnnxModel::evaluate(const double* x, double* y) {
    Impl& d = *impl_;
    float* in = d.input->f.data();
    const std::size_t n = d.input->f.size();
    for (std::size_t k = 0; k < n; ++k) in[k] = static_cast<float>(x[k]);
    for (auto& s : d.steps) s.kernel->run(s.in, s.out);
    std::size_t at = 0;
    for (const Tensor* t : d.outputTensors) {
        const std::size_t m = t->size();
        for (std::size_t k = 0; k < m; ++k) y[at + k] = t->at(k);
        at += m;
    }
}

std::vector<std::pair<std::string, double>> OnnxModel::profile(const double* x, int repeat) {
    Impl& d = *impl_;
    std::vector<double> y(output_size());
    evaluate(x, y.data());  // warm
    std::vector<double> total(d.steps.size(), 0.0);
    for (int r = 0; r < std::max(1, repeat); ++r) {
        float* in = d.input->f.data();
        for (std::size_t k = 0; k < d.input->f.size(); ++k) in[k] = static_cast<float>(x[k]);
        for (std::size_t i = 0; i < d.steps.size(); ++i) {
            const auto t0 = std::chrono::steady_clock::now();
            d.steps[i].kernel->run(d.steps[i].in, d.steps[i].out);
            total[i] += std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count();
        }
    }
    std::vector<std::pair<std::string, double>> out;
    for (std::size_t i = 0; i < d.steps.size(); ++i) out.push_back({d.steps[i].label, total[i] / std::max(1, repeat)});
    return out;
}

// ---------------------------------------------------------------- base64

namespace {
const char* kB64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
}

std::string base64_decode(const std::string& text) {
    int table[256];
    std::fill(table, table + 256, -1);
    for (int k = 0; k < 64; ++k) table[static_cast<unsigned char>(kB64[k])] = k;
    table[static_cast<unsigned char>('-')] = 62;  // URL-safe variant
    table[static_cast<unsigned char>('_')] = 63;
    std::string out;
    out.reserve(text.size() * 3 / 4);
    unsigned buf = 0;
    int bits = 0;
    for (char ch : text) {
        const auto c = static_cast<unsigned char>(ch);
        if (c == '=' ) break;
        if (c == '\n' || c == '\r' || c == ' ' || c == '\t') continue;
        if (table[c] < 0) throw sdk::ConfigError("invalid base64 data");
        buf = (buf << 6) | static_cast<unsigned>(table[c]);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<char>((buf >> bits) & 0xff));
        }
    }
    return out;
}

std::string base64_encode(const std::string& bytes) {
    std::string out;
    out.reserve((bytes.size() + 2) / 3 * 4);
    std::size_t k = 0;
    for (; k + 2 < bytes.size(); k += 3) {
        const unsigned v = (static_cast<unsigned char>(bytes[k]) << 16) | (static_cast<unsigned char>(bytes[k + 1]) << 8) |
                           static_cast<unsigned char>(bytes[k + 2]);
        out += kB64[(v >> 18) & 63];
        out += kB64[(v >> 12) & 63];
        out += kB64[(v >> 6) & 63];
        out += kB64[v & 63];
    }
    if (k < bytes.size()) {
        unsigned v = static_cast<unsigned char>(bytes[k]) << 16;
        if (k + 1 < bytes.size()) v |= static_cast<unsigned char>(bytes[k + 1]) << 8;
        out += kB64[(v >> 18) & 63];
        out += kB64[(v >> 12) & 63];
        out += k + 1 < bytes.size() ? kB64[(v >> 6) & 63] : '=';
        out += '=';
    }
    return out;
}

}  // namespace ml
}  // namespace signallab
