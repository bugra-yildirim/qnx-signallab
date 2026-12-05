#pragma once

// ONNX models run by SignalLab's own interpreter (docs/adr/008-onnx.md): the same C++ code on
// Windows and QNX, no ONNX Runtime on the target. Loading checks every operator and shape and
// allocates every buffer; evaluate() does not allocate.

#include <cstdint>
#include <memory>
#include <utility>
#include <string>
#include <vector>

namespace signallab {
namespace ml {

class OnnxModel {
public:
    struct Output {
        std::string name;
        std::vector<std::int64_t> shape;
        std::size_t size = 0;
    };

    OnnxModel();
    ~OnnxModel();
    OnnxModel(OnnxModel&&) noexcept;
    OnnxModel& operator=(OnnxModel&&) noexcept;
    OnnxModel(const OnnxModel&) = delete;
    OnnxModel& operator=(const OnnxModel&) = delete;

    // Parses a serialized ModelProto; throws sdk::ConfigError naming the node and the reason
    // when something is not supported.
    static OnnxModel from_bytes(const std::string& bytes);

    const std::string& input_name() const;
    const std::vector<std::int64_t>& input_shape() const;  // symbolic dimensions set to 1
    std::size_t input_size() const;
    const std::vector<Output>& outputs() const;
    std::size_t output_size() const;  // all outputs, flattened and concatenated
    // Class labels of a classifier node (ai.onnx.ml), if the model has one.
    const std::vector<std::string>& class_labels() const;

    std::string producer() const;  // e.g. "pytorch 2.15.0"
    std::string summary() const;   // operators and counts, opsets, parameters
    std::size_t parameters() const;
    std::size_t nodes() const;

    // x: input_size() values in row-major order; y: output_size() values.
    void evaluate(const double* x, double* y);

    // Time per node: evaluates `repeat` times and returns (node label, mean µs) of every node
    // that runs per evaluation (constants are folded at load and do not appear).
    std::vector<std::pair<std::string, double>> profile(const double* x, int repeat);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Standard base64 (RFC 4648), with or without padding and line breaks; throws on bad input.
std::string base64_decode(const std::string& text);
std::string base64_encode(const std::string& bytes);

}  // namespace ml
}  // namespace signallab
