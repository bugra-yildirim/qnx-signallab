// AI blocks: models trained in Python (scikit-learn and others) and run here as data
// (docs/adr/003-model-format.md, docs/adr/005-python-blocks.md).

#include "blocks_internal.hpp"

#include "signallab/ml/model.hpp"
#include "signallab/ml/onnx.hpp"

#include <algorithm>
#include <optional>
#include <sstream>

namespace signallab {
namespace blocks {

using namespace sdk;

namespace {

// Runs a trained model on the block's input features. The model is the block's learned
// value: Studio trains it with the block's Python code and stores it with the project; on
// QNX it arrives with the pipeline like any learned baseline.
class ModelBlock : public Block {
public:
    static BlockInfo info() {
        BlockInfo i;
        i.id = "ml.model";
        i.category = "AI";
        i.title = "AI model (Python-trained)";
        i.description = "Runs a model trained in Python (anomaly detector, classifier, regressor or transform) on "
                        "the input features. The model runs here in C++; Python is only used to train it.";
        i.inputs = {{"in", PortType::Features, "features the model was trained on"}};
        i.outputs = {{"out", PortType::Features, "all model outputs (scores, class probabilities, values)"},
                     {"value", PortType::Scalar, "anomaly score, class index, prediction or first output"}};
        i.params = {};
        return i;
    }

    void configure(const nlohmann::json& p) override {
        model_.reset();
        if (p.contains("learned") && !p["learned"].is_null()) model_.emplace(ml::Model::from_json(p["learned"]));
    }

    std::vector<Shape> prepare(const std::vector<Shape>& in) override {
        idx_.clear();
        Shape out;
        out.type = PortType::Features;
        if (model_) {
            for (const auto& f : model_->features()) {
                const auto it = std::find(in[0].names.begin(), in[0].names.end(), f);
                if (it == in[0].names.end()) {
                    throw ConfigError("input has no feature '" + f + "' that the model was trained on; train it again");
                }
                idx_.push_back(static_cast<std::size_t>(it - in[0].names.begin()));
            }
            out.names = model_->outputs();
            x_.assign(idx_.size(), 0.0);
        } else {
            out.names = {"value"};
        }
        out.size = out.names.size();
        Shape v;
        v.type = PortType::Scalar;
        v.size = 1;
        return {out, v};
    }

    bool ready(std::string* why) const override {
        if (!model_ && why) *why = "no model: train the block's Python code in Studio first";
        return model_.has_value();
    }

    void process(const Buffer* const* in, Buffer* const* out) override {
        if (!model_) {
            out[0]->data[0] = 0.0;
            out[1]->data[0] = 0.0;
            return;
        }
        const double* src = in[0]->data.data();
        for (std::size_t i = 0; i < idx_.size(); ++i) x_[i] = src[idx_[i]];
        double* y = out[0]->data.data();
        model_->evaluate(x_.data(), y);
        double v = y[0];
        if (model_->task() == "classify") {
            v = static_cast<double>(std::max_element(y, y + model_->output_size()) - y);
        }
        out[1]->data[0] = v;
    }

private:
    std::optional<ml::Model> model_;
    std::vector<std::size_t> idx_;
    std::vector<double> x_;
};

// Runs an ONNX model (docs/adr/008-onnx.md). The model travels in the reserved parameter
// "onnx" ({name, data: base64, ...}), so it reaches QNX with the pipeline. The input values
// are copied, in order, into the model's float input.
class OnnxBlock : public Block {
public:
    static BlockInfo info() {
        BlockInfo i;
        i.id = "ml.onnx";
        i.category = "AI";
        i.title = "ONNX model";
        i.description = "Runs a trained ONNX model (PyTorch, Keras, scikit-learn, MATLAB) on features, a frame, a "
                        "spectrum or a feature window. SignalLab's own interpreter runs it here in C++.";
        i.inputs = {{"in", PortType::Features, "the model's input values, in order", {PortType::Frame, PortType::Spectrum, PortType::Scalar}}};
        i.outputs = {{"out", PortType::Features, "all model outputs, flattened"},
                     {"value", PortType::Scalar, "first value of the first output (score, label or prediction)"}};
        i.params = {text("features", "Features", "", "comma-separated feature names in the model's order; empty = all")};
        return i;
    }

    void configure(const nlohmann::json& p) override {
        model_.reset();
        features_.clear();
        std::stringstream ss(p["features"].get<std::string>());
        std::string f;
        while (std::getline(ss, f, ',')) {
            const auto b = f.find_first_not_of(' '), e = f.find_last_not_of(' ');
            if (b != std::string::npos) features_.push_back(f.substr(b, e - b + 1));
        }
        if (p.contains("onnx") && p["onnx"].is_object() && p["onnx"].contains("data")) {
            const std::string bytes = ml::base64_decode(p["onnx"]["data"].get<std::string>());
            if (bytes.size() > 16u * 1024 * 1024) throw ConfigError("the ONNX model is larger than 16 MB");
            model_.emplace(ml::OnnxModel::from_bytes(bytes));
        }
    }

    std::vector<Shape> prepare(const std::vector<Shape>& in) override {
        idx_.clear();
        Shape out;
        out.type = PortType::Features;
        if (model_) {
            const Shape& s = in[0];
            if (s.type == PortType::Features && !features_.empty()) {
                for (const auto& f : features_) {
                    const auto it = std::find(s.names.begin(), s.names.end(), f);
                    if (it == s.names.end()) throw ConfigError("input has no feature '" + f + "'");
                    idx_.push_back(static_cast<std::size_t>(it - s.names.begin()));
                }
            } else {
                for (std::size_t k = 0; k < s.size; ++k) idx_.push_back(k);
            }
            if (idx_.size() != model_->input_size()) {
                std::string shape;
                for (auto d : model_->input_shape()) shape += (shape.empty() ? "" : " x ") + std::to_string(d);
                throw ConfigError("the model expects " + std::to_string(model_->input_size()) + " values (" + shape + "), the input gives " +
                                  std::to_string(idx_.size()));
            }
            const auto& labels = model_->class_labels();
            for (const auto& o : model_->outputs()) {
                if (o.size == 1) {
                    out.names.push_back(o.name);
                } else {
                    for (std::size_t k = 0; k < o.size; ++k) {
                        const bool perClass = !labels.empty() && o.size == labels.size();
                        out.names.push_back(o.name + "[" + (perClass ? labels[k] : std::to_string(k)) + "]");
                    }
                }
            }
            x_.assign(idx_.size(), 0.0);
        } else {
            out.names = {"value"};
        }
        out.size = out.names.size();
        Shape v;
        v.type = PortType::Scalar;
        v.size = 1;
        return {out, v};
    }

    bool ready(std::string* why) const override {
        if (!model_ && why) *why = "no model: import an ONNX file in Studio";
        return model_.has_value();
    }

    void process(const Buffer* const* in, Buffer* const* out) override {
        if (!model_) {
            out[0]->data[0] = 0.0;
            out[1]->data[0] = 0.0;
            return;
        }
        const double* src = in[0]->data.data();
        for (std::size_t i = 0; i < idx_.size(); ++i) x_[i] = src[idx_[i]];
        model_->evaluate(x_.data(), out[0]->data.data());
        out[1]->data[0] = out[0]->data[0];
    }

private:
    std::optional<ml::OnnxModel> model_;
    std::vector<std::string> features_;
    std::vector<std::size_t> idx_;
    std::vector<double> x_;
};

}  // namespace

void register_ml(sdk::Registry& r) {
    r.add(ModelBlock::info(), &sdk::create<ModelBlock>);
    r.add(OnnxBlock::info(), &sdk::create<OnnxBlock>);
}

}  // namespace blocks
}  // namespace signallab
