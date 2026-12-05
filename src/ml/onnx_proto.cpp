// A minimal protobuf reader for the parts of onnx.proto that SignalLab uses (ModelProto,
// GraphProto, NodeProto, AttributeProto, TensorProto, ValueInfoProto). Unknown fields are
// skipped, as protobuf requires.

#include "onnx_internal.hpp"

#include <cstring>

namespace signallab {
namespace ml {
namespace onnx {

namespace {

class Reader {
public:
    Reader(const char* p, std::size_t n) : p_(reinterpret_cast<const unsigned char*>(p)), end_(p_ + n) {}

    bool done() const { return p_ >= end_; }

    std::uint64_t varint() {
        std::uint64_t v = 0;
        for (int shift = 0; shift < 64; shift += 7) {
            if (p_ >= end_) throw Error("truncated varint");
            const unsigned char b = *p_++;
            v |= static_cast<std::uint64_t>(b & 0x7f) << shift;
            if (!(b & 0x80)) return v;
        }
        throw Error("varint too long");
    }
    std::uint32_t fixed32() {
        if (end_ - p_ < 4) throw Error("truncated fixed32");
        std::uint32_t v;
        std::memcpy(&v, p_, 4);
        p_ += 4;
        return v;
    }
    std::uint64_t fixed64() {
        if (end_ - p_ < 8) throw Error("truncated fixed64");
        std::uint64_t v;
        std::memcpy(&v, p_, 8);
        p_ += 8;
        return v;
    }
    Reader sub() {
        const std::uint64_t n = varint();
        if (n > static_cast<std::uint64_t>(end_ - p_)) throw Error("truncated field");
        Reader r(reinterpret_cast<const char*>(p_), static_cast<std::size_t>(n));
        p_ += n;
        return r;
    }
    std::string bytes() {
        Reader r = sub();
        return std::string(reinterpret_cast<const char*>(r.p_), static_cast<std::size_t>(r.end_ - r.p_));
    }
    void skip(int wire) {
        switch (wire) {
            case 0: varint(); break;
            case 1: fixed64(); break;
            case 2: sub(); break;
            case 5: fixed32(); break;
            default: throw Error("unsupported protobuf wire type " + std::to_string(wire));
        }
    }
    // A tag: field number and wire type
    bool next(int* field, int* wire) {
        if (done()) return false;
        const std::uint64_t key = varint();
        *field = static_cast<int>(key >> 3);
        *wire = static_cast<int>(key & 7);
        return true;
    }
    const unsigned char* data() const { return p_; }
    std::size_t left() const { return static_cast<std::size_t>(end_ - p_); }

private:
    const unsigned char* p_;
    const unsigned char* end_;
};

bool valid_utf8(const std::string& s) {
    const auto* p = reinterpret_cast<const unsigned char*>(s.data());
    const auto* e = p + s.size();
    while (p < e) {
        const unsigned char c = *p++;
        int more = c < 0x80 ? 0 : (c >> 5) == 0x6 ? 1 : (c >> 4) == 0xe ? 2 : (c >> 3) == 0x1e ? 3 : -1;
        if (more < 0) return false;
        for (; more > 0; --more) {
            if (p >= e || (*p++ >> 6) != 0x2) return false;
        }
    }
    return true;
}

// A name (tensor, node, operator, attribute): UTF-8 as ONNX requires, at most 4 KB.
std::string name(Reader& r) {
    std::string s = r.bytes();
    if (s.size() > 4096 || !valid_utf8(s)) throw Error("a name in the model is not valid UTF-8 (damaged file?)");
    return s;
}

float as_float(std::uint32_t bits) {
    float f;
    std::memcpy(&f, &bits, 4);
    return f;
}
double as_double(std::uint64_t bits) {
    double d;
    std::memcpy(&d, &bits, 8);
    return d;
}

// Repeated scalar fields come packed (wire type 2) or one by one.
void read_floats(Reader& r, int wire, std::vector<float>& out) {
    if (wire == 2) {
        Reader s = r.sub();
        while (!s.done()) out.push_back(as_float(s.fixed32()));
    } else {
        out.push_back(as_float(r.fixed32()));
    }
}
void read_doubles(Reader& r, int wire, std::vector<double>& out) {
    if (wire == 2) {
        Reader s = r.sub();
        while (!s.done()) out.push_back(as_double(s.fixed64()));
    } else {
        out.push_back(as_double(r.fixed64()));
    }
}
void read_ints(Reader& r, int wire, std::vector<std::int64_t>& out) {
    if (wire == 2) {
        Reader s = r.sub();
        while (!s.done()) out.push_back(static_cast<std::int64_t>(s.varint()));
    } else {
        out.push_back(static_cast<std::int64_t>(r.varint()));
    }
}

Tensor read_tensor(Reader r, std::string* name) {
    std::vector<std::int64_t> dims, ints;
    std::vector<float> floats;
    std::vector<double> doubles;
    std::vector<std::string> strings;
    std::string raw;
    int type = 0;
    bool external = false;
    int field, wire;
    while (r.next(&field, &wire)) {
        switch (field) {
            case 1: read_ints(r, wire, dims); break;
            case 2: type = static_cast<int>(r.varint()); break;
            case 4: read_floats(r, wire, floats); break;
            case 5: read_ints(r, wire, ints); break;   // int32_data (also bool, int8, uint8)
            case 6: strings.push_back(r.bytes()); break;
            case 7: read_ints(r, wire, ints); break;   // int64_data
            case 8: {
                std::string n = onnx::name(r);
                if (name) *name = n;
                break;
            }
            case 9: raw = r.bytes(); break;
            case 10: read_doubles(r, wire, doubles); break;
            case 14: external = r.varint() == 1; break;
            default: r.skip(wire);
        }
    }
    if (external) throw Error("tensor with external data (save the model as one file)");
    Tensor t;
    t.shape = dims;
    const std::size_t n = numel(dims);
    switch (type) {
        case kFloat:
            t.is_int = false;
            if (!raw.empty()) {
                if (raw.size() != n * 4) throw Error("raw float data has the wrong size");
                t.f.resize(n);
                std::memcpy(t.f.data(), raw.data(), raw.size());
            } else {
                t.f = floats;
            }
            break;
        case kDouble:
            t.is_int = false;
            if (!raw.empty()) {
                if (raw.size() != n * 8) throw Error("raw double data has the wrong size");
                doubles.resize(n);
                std::memcpy(doubles.data(), raw.data(), raw.size());
            }
            for (double v : doubles) t.f.push_back(static_cast<float>(v));
            break;
        case kInt64:
            t.is_int = true;
            if (!raw.empty()) {
                if (raw.size() != n * 8) throw Error("raw int64 data has the wrong size");
                t.i.resize(n);
                std::memcpy(t.i.data(), raw.data(), raw.size());
            } else {
                t.i = ints;
            }
            break;
        case kInt32:
            t.is_int = true;
            if (!raw.empty()) {
                if (raw.size() != n * 4) throw Error("raw int32 data has the wrong size");
                for (std::size_t k = 0; k < n; ++k) {
                    std::int32_t v;
                    std::memcpy(&v, raw.data() + 4 * k, 4);
                    t.i.push_back(v);
                }
            } else {
                t.i = ints;
            }
            break;
        case kBool:
        case kUint8:
        case kInt8:
            t.is_int = true;
            if (!raw.empty()) {
                if (raw.size() != n) throw Error("raw byte data has the wrong size");
                for (std::size_t k = 0; k < n; ++k) {
                    t.i.push_back(type == kInt8 ? static_cast<std::int64_t>(static_cast<signed char>(raw[k]))
                                                : static_cast<std::int64_t>(static_cast<unsigned char>(raw[k])));
                }
            } else {
                t.i = ints;
            }
            break;
        case kString:
            t.is_int = false;
            t.s = strings;
            break;
        default:
            throw Error("tensor data type " + std::to_string(type) + " is not supported (use float32 or int64)");
    }
    if (type != kString && t.size() != n) throw Error("tensor data does not match its shape");
    return t;
}

Attr read_attr(Reader r) {
    Attr a;
    int field, wire;
    while (r.next(&field, &wire)) {
        switch (field) {
            case 1: a.name = name(r); break;
            case 2: a.f = as_float(r.fixed32()); break;
            case 3: a.i = static_cast<std::int64_t>(r.varint()); break;
            case 4: a.s = r.bytes(); break;
            case 5:
                a.t = read_tensor(r.sub(), nullptr);
                a.has_t = true;
                break;
            case 6: throw Error("attribute '" + a.name + "' holds a subgraph (If, Loop, Scan are not supported)");
            case 7: read_floats(r, wire, a.floats); break;
            case 8: read_ints(r, wire, a.ints); break;
            case 9: a.strings.push_back(r.bytes()); break;
            case 20: a.type = static_cast<int>(r.varint()); break;
            default: r.skip(wire);
        }
    }
    return a;
}

Node read_node(Reader r) {
    Node n;
    int field, wire;
    while (r.next(&field, &wire)) {
        switch (field) {
            case 1: n.inputs.push_back(name(r)); break;
            case 2: n.outputs.push_back(name(r)); break;
            case 3: n.name = name(r); break;
            case 4: n.op = name(r); break;
            case 5: n.attrs.push_back(read_attr(r.sub())); break;
            case 7: n.domain = name(r); break;
            default: r.skip(wire);
        }
    }
    return n;
}

void read_shape(Reader r, ValueInfo& v) {
    int field, wire;
    while (r.next(&field, &wire)) {
        if (field != 1) {
            r.skip(wire);
            continue;
        }
        Reader d = r.sub();
        std::int64_t value = -1;
        int f2, w2;
        while (d.next(&f2, &w2)) {
            if (f2 == 1) value = static_cast<std::int64_t>(d.varint());
            else d.skip(w2);
        }
        v.dims.push_back(value);
    }
    v.has_shape = true;
}

ValueInfo read_value_info(Reader r) {
    ValueInfo v;
    int field, wire;
    while (r.next(&field, &wire)) {
        if (field == 1) {
            v.name = name(r);
        } else if (field == 2) {  // TypeProto
            Reader t = r.sub();
            int f2, w2;
            while (t.next(&f2, &w2)) {
                if (f2 == 1) {  // tensor_type
                    Reader tt = t.sub();
                    int f3, w3;
                    while (tt.next(&f3, &w3)) {
                        if (f3 == 1) v.elem_type = static_cast<int>(tt.varint());
                        else if (f3 == 2) read_shape(tt.sub(), v);
                        else tt.skip(w3);
                    }
                } else if (f2 == 4 || f2 == 5) {
                    t.skip(w2);
                    v.elem_type = -1;  // sequence or map: not a tensor
                } else {
                    t.skip(w2);
                }
            }
        } else {
            r.skip(wire);
        }
    }
    return v;
}

Graph read_graph(Reader r) {
    Graph g;
    int field, wire;
    while (r.next(&field, &wire)) {
        switch (field) {
            case 1: g.nodes.push_back(read_node(r.sub())); break;
            case 5: {
                std::string name;
                Tensor t = read_tensor(r.sub(), &name);
                g.initializers[name] = std::move(t);
                break;
            }
            case 11: g.inputs.push_back(read_value_info(r.sub())); break;
            case 12: g.outputs.push_back(read_value_info(r.sub())); break;
            case 15: throw Error("sparse initializers are not supported");
            default: r.skip(wire);
        }
    }
    return g;
}

}  // namespace

std::size_t numel(const std::vector<std::int64_t>& shape) {
    std::size_t n = 1;
    for (auto d : shape) n *= static_cast<std::size_t>(d < 0 ? 0 : d);
    return n;
}

std::size_t Tensor::size() const { return is_int ? i.size() : f.size(); }

void Tensor::set_shape(const std::vector<std::int64_t>& sh, bool integer) {
    // Kernels loop over the shape: a damaged model must not give one a negative or huge size
    std::size_t n = 1;
    for (auto d : sh) {
        if (d < 0) throw Error("negative tensor dimension " + std::to_string(d));
        if (d > 0 && n > (std::size_t{1} << 28) / static_cast<std::size_t>(d)) throw Error("tensor larger than 2^28 values");
        n *= static_cast<std::size_t>(d);
    }
    shape = sh;
    is_int = integer;
    if (integer) {
        i.resize(n);
    } else {
        f.resize(n);
    }
}

const Attr* Node::attr(const std::string& n) const {
    for (const auto& a : attrs) if (a.name == n) return &a;
    return nullptr;
}
std::int64_t Node::attr_i(const std::string& n, std::int64_t def) const {
    const Attr* a = attr(n);
    return a ? a->i : def;
}
float Node::attr_f(const std::string& n, float def) const {
    const Attr* a = attr(n);
    return a ? a->f : def;
}
std::string Node::attr_s(const std::string& n, const std::string& def) const {
    const Attr* a = attr(n);
    return a ? a->s : def;
}
std::vector<std::int64_t> Node::attr_ints(const std::string& n) const {
    const Attr* a = attr(n);
    return a ? a->ints : std::vector<std::int64_t>{};
}
std::vector<float> Node::attr_floats(const std::string& n) const {
    const Attr* a = attr(n);
    if (!a) return {};
    if (a->floats.empty() && a->has_t) return a->t.f;  // *_as_tensor attributes
    return a->floats;
}
std::vector<std::string> Node::attr_strings(const std::string& n) const {
    const Attr* a = attr(n);
    return a ? a->strings : std::vector<std::string>{};
}

Model parse_model(const std::string& bytes) {
    Model m;
    Reader r(bytes.data(), bytes.size());
    bool graph = false;
    int field, wire;
    while (r.next(&field, &wire)) {
        switch (field) {
            case 1: m.ir_version = static_cast<std::int64_t>(r.varint()); break;
            case 2: m.producer = r.bytes(); break;
            case 3: m.producer_version = r.bytes(); break;
            case 7:
                m.graph = read_graph(r.sub());
                graph = true;
                break;
            case 8: {
                Reader o = r.sub();
                std::string domain;
                std::int64_t version = 0;
                int f2, w2;
                while (o.next(&f2, &w2)) {
                    if (f2 == 1) domain = o.bytes();
                    else if (f2 == 2) version = static_cast<std::int64_t>(o.varint());
                    else o.skip(w2);
                }
                if (domain == "ai.onnx") domain.clear();
                m.opsets[domain] = version;
                break;
            }
            case 25: throw Error("model-local functions are not supported");
            default: r.skip(wire);
        }
    }
    if (!graph) throw Error("not an ONNX model (no graph)");
    return m;
}

}  // namespace onnx
}  // namespace ml
}  // namespace signallab
