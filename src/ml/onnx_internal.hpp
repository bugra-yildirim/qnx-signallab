#pragma once

// Internals of the ONNX interpreter (docs/adr/008-onnx.md): the protobuf structures it reads,
// tensors, and the kernel interface the operators implement.

// GCC (QNX qcc 12) reports -Walloc-size-larger-than for std::vector copy-assignments inlined
// here: it cannot prove (end - begin) >= 0 and assumes a size of 2^64 - 8. A known false
// positive (GCC bugs 100366, 106199); the sizes come from tensor shapes checked at load.
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic ignored "-Walloc-size-larger-than="
#endif

#include <cstdint>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace signallab {
namespace ml {
namespace onnx {

// ONNX TensorProto.DataType values used here
enum ElemType : int { kFloat = 1, kUint8 = 2, kInt8 = 3, kInt32 = 6, kInt64 = 7, kString = 8, kBool = 9, kDouble = 11 };

// Values are float32 (as in ONNX) or int64 (shapes, indices, labels, booleans).
struct Tensor {
    bool is_int = false;
    std::vector<std::int64_t> shape;
    std::vector<float> f;
    std::vector<std::int64_t> i;
    std::vector<std::string> s;  // string constants (class labels only)

    std::size_t size() const;
    double at(std::size_t k) const { return is_int ? static_cast<double>(i[k]) : static_cast<double>(f[k]); }
    void set_shape(const std::vector<std::int64_t>& sh, bool integer);  // resizes the data
};

std::size_t numel(const std::vector<std::int64_t>& shape);

struct Graph;

struct Attr {
    std::string name;
    int type = 0;  // AttributeProto.AttributeType
    float f = 0;
    std::int64_t i = 0;
    std::string s;
    Tensor t;
    bool has_t = false;
    std::vector<float> floats;
    std::vector<std::int64_t> ints;
    std::vector<std::string> strings;
};

struct Node {
    std::string op, domain, name;
    std::vector<std::string> inputs, outputs;
    std::vector<Attr> attrs;

    const Attr* attr(const std::string& n) const;
    std::int64_t attr_i(const std::string& n, std::int64_t def) const;
    float attr_f(const std::string& n, float def) const;
    std::string attr_s(const std::string& n, const std::string& def) const;
    std::vector<std::int64_t> attr_ints(const std::string& n) const;
    std::vector<float> attr_floats(const std::string& n) const;
    std::vector<std::string> attr_strings(const std::string& n) const;
    bool has(const std::string& n) const { return attr(n) != nullptr; }
};

struct ValueInfo {
    std::string name;
    int elem_type = 0;
    std::vector<std::int64_t> dims;  // -1: symbolic or unknown
    bool has_shape = false;
};

struct Graph {
    std::vector<Node> nodes;
    std::map<std::string, Tensor> initializers;
    std::vector<ValueInfo> inputs, outputs;
};

struct Model {
    std::int64_t ir_version = 0;
    std::map<std::string, std::int64_t> opsets;  // "" = ai.onnx
    std::string producer, producer_version;
    Graph graph;
};

// Reads a serialized ModelProto; throws Error on malformed data.
Model parse_model(const std::string& bytes);

struct Error : std::runtime_error {
    using std::runtime_error::runtime_error;
};

// One operator instance. run() computes the outputs from the inputs (nullptr: optional input
// not given). The first call fixes the output shapes and allocates; later calls must not
// allocate (shapes do not change between frames).
struct Kernel {
    virtual ~Kernel() = default;
    virtual void run(const std::vector<const Tensor*>& in, const std::vector<Tensor*>& out) = 0;
    // Class labels if this is a classifier node (ai.onnx.ml)
    virtual std::vector<std::string> labels() const { return {}; }
};

// Creates the kernel for a node; throws Error when the operator or an attribute is not
// supported. `opset` is the version of the node's domain.
std::unique_ptr<Kernel> make_kernel(const Node& n, std::int64_t opset);
std::unique_ptr<Kernel> make_ml_kernel(const Node& n, std::int64_t opset);  // ai.onnx.ml

// Shared helpers for kernels
std::int64_t norm_axis(std::int64_t axis, std::size_t rank);
std::vector<std::int64_t> ints_of(const Tensor& t);  // an int64 (or float) tensor as integers

}  // namespace onnx
}  // namespace ml
}  // namespace signallab
