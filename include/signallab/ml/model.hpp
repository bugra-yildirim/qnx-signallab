#pragma once

// Trained models as data (docs/adr/003-model-format.md): a model trained in Python is a JSON
// document of steps that this engine executes in real time on Windows and QNX. Every buffer
// is allocated when the model is loaded; evaluate() does not allocate.

#include <nlohmann/json.hpp>

#include <memory>
#include <string>
#include <vector>

namespace signallab {
namespace ml {

class Model {
public:
    Model();
    ~Model();
    Model(Model&&) noexcept;
    Model& operator=(Model&&) noexcept;
    Model(const Model&) = delete;
    Model& operator=(const Model&) = delete;

    // Parses and checks a `signallab.model/1` document; throws sdk::ConfigError with the
    // reason (wrong format, inconsistent sizes, unknown step kind).
    static Model from_json(const nlohmann::json& doc);

    const std::string& task() const { return task_; }  // anomaly, classify, regress, transform
    const std::vector<std::string>& features() const { return features_; }
    const std::vector<std::string>& outputs() const { return outputs_; }
    const std::vector<std::string>& classes() const { return classes_; }
    std::size_t input_size() const { return in_size_; }
    std::size_t output_size() const { return out_size_; }

    // y must hold output_size() values.
    void evaluate(const double* x, double* y);

    struct Step {
        virtual ~Step() = default;
        virtual std::size_t out_size() const = 0;
        virtual void run(const double* x, double* y) = 0;
    };

private:
    std::string task_;
    std::vector<std::string> features_, outputs_, classes_;
    std::size_t in_size_ = 0, out_size_ = 0;
    std::vector<std::unique_ptr<Step>> steps_;
    std::vector<double> a_, b_;  // ping-pong buffers between steps
};

// sklearn's average path length of an unsuccessful search in a binary search tree of n points.
double average_path_length(double n);

}  // namespace ml
}  // namespace signallab
