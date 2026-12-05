// Kernels of the default ONNX domain (docs/adr/008-onnx.md). Each kernel fixes its output
// shapes and index tables on the first run; later runs only compute. Values are float32 as in
// ONNX; sums and dot products accumulate in double.

#include "onnx_internal.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <limits>
#include <numeric>

namespace signallab {
namespace ml {
namespace onnx {

std::int64_t norm_axis(std::int64_t axis, std::size_t rank) {
    const auto r = static_cast<std::int64_t>(rank);
    if (axis < 0) axis += r;
    // no operator takes an axis of a scalar: a damaged model must not index its empty shape
    if (axis < 0 || axis >= r) throw Error("axis " + std::to_string(axis) + " out of range");
    return axis;
}

std::vector<std::int64_t> ints_of(const Tensor& t) {
    if (t.is_int) return t.i;
    std::vector<std::int64_t> v;
    for (float x : t.f) v.push_back(static_cast<std::int64_t>(x));
    return v;
}

namespace {

using Shape = std::vector<std::int64_t>;

const Tensor& req(const std::vector<const Tensor*>& in, std::size_t k, const char* what) {
    if (k >= in.size() || !in[k]) throw Error(std::string("missing input: ") + what);
    return *in[k];
}
const Tensor* opt(const std::vector<const Tensor*>& in, std::size_t k) { return k < in.size() ? in[k] : nullptr; }

std::vector<std::size_t> strides_of(const Shape& s) {
    std::vector<std::size_t> st(s.size(), 1);
    for (int k = static_cast<int>(s.size()) - 2; k >= 0; --k) st[k] = st[k + 1] * static_cast<std::size_t>(s[k + 1]);
    return st;
}

Shape broadcast(const Shape& a, const Shape& b) {
    const std::size_t r = std::max(a.size(), b.size());
    Shape out(r);
    for (std::size_t k = 0; k < r; ++k) {
        const std::int64_t da = k + a.size() >= r ? a[k + a.size() - r] : 1;
        const std::int64_t db = k + b.size() >= r ? b[k + b.size() - r] : 1;
        if (da != db && da != 1 && db != 1) throw Error("shapes cannot be broadcast");
        out[k] = da == 1 ? db : da;
    }
    return out;
}

// For each element of `out`, the index of the element of `in` it reads (numpy broadcasting).
std::vector<std::size_t> broadcast_index(const Shape& out, const Shape& in) {
    const std::size_t n = numel(out), r = out.size();
    std::vector<std::size_t> idx(n);
    const auto ist = strides_of(in);
    std::vector<std::size_t> st(r, 0);
    for (std::size_t k = 0; k < in.size(); ++k) {
        const std::size_t ok = k + r - in.size();
        st[ok] = in[k] == 1 ? 0 : ist[k];
    }
    std::vector<std::int64_t> pos(r, 0);
    std::size_t cur = 0;
    for (std::size_t e = 0; e < n; ++e) {
        idx[e] = cur;
        for (int k = static_cast<int>(r) - 1; k >= 0; --k) {
            if (++pos[k] < out[k]) {
                cur += st[k];
                break;
            }
            cur -= st[k] * static_cast<std::size_t>(pos[k] - 1);
            pos[k] = 0;
        }
    }
    return idx;
}

// exp for the recurrent gates: range reduction x = n ln2 + r (Cody-Waite split of ln2), e^r by
// its Taylor series to degree 7 (|r| <= ln2 / 2), 2^n from the exponent bits. Relative error
// below 1e-7; plain arithmetic, so the same on every platform and no library call per gate.
inline float exp_gate(float x) {
    // |x| <= 30: the gates' sigmoid and tanh are then 0 or 1 to 1e-13, and nothing becomes a
    // denormal float (denormals cost ~100x on x86; saturated gates of trained networks hit them)
    x = std::min(30.0f, std::max(-30.0f, x));
    const float t = x * 1.44269504f;
    const int n = static_cast<int>(t >= 0 ? t + 0.5f : t - 0.5f);
    const float nf = static_cast<float>(n);
    const float r = (x - nf * 0.693145751953125f) - nf * 1.4286068203094172e-06f;
    const float p = 1.0f + r * (1.0f + r * (0.5f + r * (1.0f / 6 + r * (1.0f / 24 + r * (1.0f / 120 + r * (1.0f / 720 + r * (1.0f / 5040)))))));
    const std::int32_t bits = (n + 127) << 23;
    float scale;
    std::memcpy(&scale, &bits, sizeof scale);
    return p * scale;
}
inline float sigmoidf(float x) { return 1.0f / (1.0f + exp_gate(-x)); }      // abs. error < 1e-7
inline float tanh_gate(float x) { return 2.0f / (1.0f + exp_gate(-2.0f * x)) - 1.0f; }  // abs. error < 2e-7

// ---------------------------------------------------------------- elementwise

enum class BinOp { Add, Sub, Mul, Div, Pow, Max, Min, Equal, Greater, Less, GreaterEq, LessEq, And, Or, Xor, Mod };

class Binary : public Kernel {
public:
    Binary(BinOp op, bool variadic, bool mean = false) : op_(op), variadic_(variadic), mean_(mean) {}

    void run(const std::vector<const Tensor*>& in, const std::vector<Tensor*>& out) override {
        std::vector<const Tensor*>& args = args_;  // no allocation after the first run
        args.clear();
        for (auto* t : in) if (t) args.push_back(t);
        if (args.empty()) throw Error("no inputs");
        if (args.size() == 1) {  // Max/Min/Sum/Mean of one tensor
            *out[0] = *args[0];
            return;
        }
        if (args.size() > 2 && !variadic_) throw Error("too many inputs");
        if (!shaped_) {
            Shape s = args[0]->shape;
            for (std::size_t k = 1; k < args.size(); ++k) s = broadcast(s, args[k]->shape);
            for (auto* a : args) idx_.push_back(broadcast_index(s, a->shape));
            bool allInt = true;
            for (auto* a : args) allInt = allInt && a->is_int;
            const bool logical = op_ >= BinOp::Equal && op_ <= BinOp::Xor;
            intOut_ = logical || allInt;
            out[0]->set_shape(s, intOut_);
            shaped_ = true;
        }
        Tensor& o = *out[0];
        const std::size_t n = o.size();
        for (std::size_t e = 0; e < n; ++e) {
            double acc = args[0]->at(idx_[0][e]);
            for (std::size_t k = 1; k < args.size(); ++k) acc = apply(acc, args[k]->at(idx_[k][e]), args[0]->is_int && args[k]->is_int);
            if (mean_) acc /= static_cast<double>(args.size());
            if (intOut_) o.i[e] = static_cast<std::int64_t>(acc);
            else o.f[e] = static_cast<float>(acc);
        }
    }

private:
    double apply(double a, double b, bool ints) const {
        switch (op_) {
            case BinOp::Add: return a + b;
            case BinOp::Sub: return a - b;
            case BinOp::Mul: return a * b;
            case BinOp::Div:
                if (ints) return b == 0 ? 0 : std::trunc(a / b);
                return static_cast<double>(static_cast<float>(a) / static_cast<float>(b));
            case BinOp::Pow: return std::pow(a, b);
            case BinOp::Max: return std::max(a, b);
            case BinOp::Min: return std::min(a, b);
            case BinOp::Equal: return a == b;
            case BinOp::Greater: return a > b;
            case BinOp::Less: return a < b;
            case BinOp::GreaterEq: return a >= b;
            case BinOp::LessEq: return a <= b;
            case BinOp::And: return (a != 0) && (b != 0);
            case BinOp::Or: return (a != 0) || (b != 0);
            case BinOp::Xor: return (a != 0) != (b != 0);
            case BinOp::Mod: return std::fmod(a, b);  // fmod=1 (C semantics); fmod=0 is refused at load
        }
        return 0;
    }
    BinOp op_;
    bool variadic_, mean_;
    bool shaped_ = false, intOut_ = false;
    std::vector<std::vector<std::size_t>> idx_;
    std::vector<const Tensor*> args_;
};

class Where : public Kernel {
public:
    void run(const std::vector<const Tensor*>& in, const std::vector<Tensor*>& out) override {
        const Tensor &c = req(in, 0, "condition"), &x = req(in, 1, "X"), &y = req(in, 2, "Y");
        if (!shaped_) {
            const Shape s = broadcast(broadcast(c.shape, x.shape), y.shape);
            ic_ = broadcast_index(s, c.shape);
            ix_ = broadcast_index(s, x.shape);
            iy_ = broadcast_index(s, y.shape);
            out[0]->set_shape(s, x.is_int && y.is_int);
            shaped_ = true;
        }
        Tensor& o = *out[0];
        for (std::size_t e = 0; e < o.size(); ++e) {
            const double v = c.at(ic_[e]) != 0 ? x.at(ix_[e]) : y.at(iy_[e]);
            if (o.is_int) o.i[e] = static_cast<std::int64_t>(v);
            else o.f[e] = static_cast<float>(v);
        }
    }

private:
    bool shaped_ = false;
    std::vector<std::size_t> ic_, ix_, iy_;
};

class Unary : public Kernel {
public:
    explicit Unary(std::function<double(double)> f, bool keepInt = false) : f_(std::move(f)), keepInt_(keepInt) {}
    void run(const std::vector<const Tensor*>& in, const std::vector<Tensor*>& out) override {
        const Tensor& x = req(in, 0, "X");
        if (!shaped_) {
            out[0]->set_shape(x.shape, keepInt_ && x.is_int);
            shaped_ = true;
        }
        Tensor& o = *out[0];
        for (std::size_t e = 0; e < o.size(); ++e) {
            const double v = f_(x.at(e));
            if (o.is_int) o.i[e] = static_cast<std::int64_t>(v);
            else o.f[e] = static_cast<float>(v);
        }
    }

private:
    std::function<double(double)> f_;
    bool keepInt_;
    bool shaped_ = false;
};

class Clip : public Kernel {
public:
    Clip(const Node& n, std::int64_t opset) : legacy_(opset < 11) {
        lo_ = n.attr_f("min", -std::numeric_limits<float>::max());
        hi_ = n.attr_f("max", std::numeric_limits<float>::max());
    }
    void run(const std::vector<const Tensor*>& in, const std::vector<Tensor*>& out) override {
        const Tensor& x = req(in, 0, "X");
        double lo = lo_, hi = hi_;
        if (!legacy_) {
            lo = opt(in, 1) ? opt(in, 1)->at(0) : -std::numeric_limits<double>::max();
            hi = opt(in, 2) ? opt(in, 2)->at(0) : std::numeric_limits<double>::max();
        }
        if (!shaped_) {
            out[0]->set_shape(x.shape, x.is_int);
            shaped_ = true;
        }
        Tensor& o = *out[0];
        for (std::size_t e = 0; e < o.size(); ++e) {
            const double v = std::min(std::max(x.at(e), lo), hi);
            if (o.is_int) o.i[e] = static_cast<std::int64_t>(v);
            else o.f[e] = static_cast<float>(v);
        }
    }

private:
    bool legacy_;
    float lo_, hi_;
    bool shaped_ = false;
};

class Copy : public Kernel {  // Identity, Dropout (inference)
public:
    void run(const std::vector<const Tensor*>& in, const std::vector<Tensor*>& out) override {
        const Tensor& x = req(in, 0, "X");
        if (!shaped_) {
            out[0]->set_shape(x.shape, x.is_int);
            out[0]->s = x.s;
            shaped_ = true;
        }
        if (x.is_int) std::copy(x.i.begin(), x.i.end(), out[0]->i.begin());
        else std::copy(x.f.begin(), x.f.end(), out[0]->f.begin());
        if (out.size() > 1 && out[1]) {  // Dropout mask: all true
            if (out[1]->size() != x.size()) out[1]->set_shape(x.shape, true);
            std::fill(out[1]->i.begin(), out[1]->i.end(), 1);
        }
    }

private:
    bool shaped_ = false;
};

class Cast : public Kernel {
public:
    explicit Cast(const Node& n) {
        const auto to = n.attr_i("to", 1);
        if (to == kFloat || to == kDouble || to == 10 /*float16*/) toInt_ = false;
        else if (to == kInt64 || to == kInt32 || to == kInt8 || to == kUint8 || to == kBool || to == 5 || to == 4 || to == 12 || to == 13)
            toInt_ = true, bool_ = to == kBool;
        else throw Error("Cast to type " + std::to_string(to) + " is not supported");
    }
    void run(const std::vector<const Tensor*>& in, const std::vector<Tensor*>& out) override {
        const Tensor& x = req(in, 0, "input");
        if (!shaped_) {
            out[0]->set_shape(x.shape, toInt_);
            shaped_ = true;
        }
        Tensor& o = *out[0];
        for (std::size_t e = 0; e < o.size(); ++e) {
            const double v = x.at(e);
            if (toInt_) o.i[e] = bool_ ? (v != 0 ? 1 : 0) : static_cast<std::int64_t>(v);
            else o.f[e] = static_cast<float>(v);
        }
    }

private:
    bool toInt_ = false, bool_ = false, shaped_ = false;
};

// ---------------------------------------------------------------- linear algebra

// Dot product of two float vectors: products summed in eight float lanes (vectorisable; error
// far below the 1e-4 tolerance against ONNX Runtime, which also sums in float), the lanes in
// double, in a fixed order, so the result is the same on every platform.
inline double dotf(const float* a, const float* b, std::size_t n) {
    float l[8] = {0, 0, 0, 0, 0, 0, 0, 0};
    std::size_t k = 0;
    for (; k + 8 <= n; k += 8) {
        for (std::size_t j = 0; j < 8; ++j) l[j] += a[k + j] * b[k + j];
    }
    double s = 0;
    for (; k < n; ++k) s += static_cast<double>(a[k]) * b[k];
    return s + ((static_cast<double>(l[0]) + l[1]) + (static_cast<double>(l[2]) + l[3])) +
           ((static_cast<double>(l[4]) + l[5]) + (static_cast<double>(l[6]) + l[7]));
}

// acc[r] += sum_k m[k * stride + r] * v[k] for r < rows: four k at a time, so acc is read and
// written a quarter as often; the inner loops run over contiguous rows and vectorise.
inline void axpy4(float* acc, const float* m, const float* v, std::size_t n, std::size_t stride, std::size_t rows) {
    std::size_t k = 0;
    for (; k + 4 <= n; k += 4) {
        const float v0 = v[k], v1 = v[k + 1], v2 = v[k + 2], v3 = v[k + 3];
        const float* m0 = m + k * stride;
        const float* m1 = m0 + stride;
        const float* m2 = m1 + stride;
        const float* m3 = m2 + stride;
        for (std::size_t r = 0; r < rows; ++r) acc[r] += (m0[r] * v0 + m1[r] * v1) + (m2[r] * v2 + m3[r] * v3);
    }
    for (; k < n; ++k) {
        const float vk = v[k];
        const float* mk = m + k * stride;
        for (std::size_t r = 0; r < rows; ++r) acc[r] += mk[r] * vk;
    }
}

class Gemm : public Kernel {
public:
    explicit Gemm(const Node& n)
        : ta_(n.attr_i("transA", 0) != 0), tb_(n.attr_i("transB", 0) != 0), alpha_(n.attr_f("alpha", 1.f)), beta_(n.attr_f("beta", 1.f)) {}
    void run(const std::vector<const Tensor*>& in, const std::vector<Tensor*>& out) override {
        const Tensor &a = req(in, 0, "A"), &b = req(in, 1, "B");
        const Tensor* c = opt(in, 2);
        if (!shaped_) {
            if (a.shape.size() != 2 || b.shape.size() != 2) throw Error("Gemm needs 2-D inputs");
            m_ = static_cast<std::size_t>(ta_ ? a.shape[1] : a.shape[0]);
            k_ = static_cast<std::size_t>(ta_ ? a.shape[0] : a.shape[1]);
            const std::size_t kb = static_cast<std::size_t>(tb_ ? b.shape[1] : b.shape[0]);
            n_ = static_cast<std::size_t>(tb_ ? b.shape[0] : b.shape[1]);
            if (kb != k_) throw Error("Gemm: inner dimensions differ");
            const Shape s = {static_cast<std::int64_t>(m_), static_cast<std::int64_t>(n_)};
            if (c) ic_ = broadcast_index(s, c->shape);
            out[0]->set_shape(s, false);
            shaped_ = true;
        }
        float* o = out[0]->f.data();
        if (a.is_int || b.is_int) {
            for (std::size_t i = 0; i < m_; ++i) {
                for (std::size_t j = 0; j < n_; ++j) {
                    double acc = 0;
                    for (std::size_t k = 0; k < k_; ++k) {
                        const double av = ta_ ? a.at(k * m_ + i) : a.at(i * k_ + k);
                        const double bv = tb_ ? b.at(j * k_ + k) : b.at(k * n_ + j);
                        acc += av * bv;
                    }
                    acc *= alpha_;
                    if (c) acc += static_cast<double>(beta_) * c->at(ic_[i * n_ + j]);
                    o[i * n_ + j] = static_cast<float>(acc);
                }
            }
            return;
        }
        // rows of A and rows of B^T, both contiguous (packed into buffers sized once)
        const float* ap = a.f.data();
        const float* bp = b.f.data();
        if (ta_) {
            aT_.resize(m_ * k_);
            for (std::size_t k = 0; k < k_; ++k)
                for (std::size_t i = 0; i < m_; ++i) aT_[i * k_ + k] = ap[k * m_ + i];
            ap = aT_.data();
        }
        if (!tb_) {
            bT_.resize(n_ * k_);
            for (std::size_t k = 0; k < k_; ++k)
                for (std::size_t j = 0; j < n_; ++j) bT_[j * k_ + k] = bp[k * n_ + j];
            bp = bT_.data();
        }
        for (std::size_t i = 0; i < m_; ++i) {
            const float* ar = ap + i * k_;
            for (std::size_t j = 0; j < n_; ++j) {
                double acc = dotf(ar, bp + j * k_, k_) * alpha_;
                if (c) acc += static_cast<double>(beta_) * c->at(ic_[i * n_ + j]);
                o[i * n_ + j] = static_cast<float>(acc);
            }
        }
    }

private:
    bool ta_, tb_;
    float alpha_, beta_;
    bool shaped_ = false;
    std::size_t m_ = 0, k_ = 0, n_ = 0;
    std::vector<std::size_t> ic_;
    std::vector<float> aT_, bT_;  // packed operands (sized on the first run, reused)
};

class MatMul : public Kernel {
public:
    void run(const std::vector<const Tensor*>& in, const std::vector<Tensor*>& out) override {
        const Tensor &a = req(in, 0, "A"), &b = req(in, 1, "B");
        if (!shaped_) {
            Shape as = a.shape, bs = b.shape;
            const bool a1 = as.size() == 1, b1 = bs.size() == 1;
            if (a1) as.insert(as.begin(), 1);
            if (b1) bs.push_back(1);
            m_ = static_cast<std::size_t>(as[as.size() - 2]);
            k_ = static_cast<std::size_t>(as.back());
            n_ = static_cast<std::size_t>(bs.back());
            if (static_cast<std::size_t>(bs[bs.size() - 2]) != k_) throw Error("MatMul: inner dimensions differ");
            const Shape ab(as.begin(), as.end() - 2), bb(bs.begin(), bs.end() - 2);
            const Shape batch = broadcast(ab, bb);
            batches_ = numel(batch);
            const auto ia = broadcast_index(batch, ab), ib = broadcast_index(batch, bb);
            for (std::size_t q = 0; q < batches_; ++q) {
                offA_.push_back(ia[q] * m_ * k_);
                offB_.push_back(ib[q] * k_ * n_);
            }
            Shape s = batch;
            if (!a1) s.push_back(static_cast<std::int64_t>(m_));
            if (!b1) s.push_back(static_cast<std::int64_t>(n_));
            out[0]->set_shape(s, false);
            shaped_ = true;
        }
        float* o = out[0]->f.data();
        if (a.is_int || b.is_int) {
            for (std::size_t q = 0; q < batches_; ++q) {
                for (std::size_t i = 0; i < m_; ++i) {
                    for (std::size_t j = 0; j < n_; ++j) {
                        double acc = 0;
                        for (std::size_t k = 0; k < k_; ++k) acc += a.at(offA_[q] + i * k_ + k) * b.at(offB_[q] + k * n_ + j);
                        o[(q * m_ + i) * n_ + j] = static_cast<float>(acc);
                    }
                }
            }
            return;
        }
        bT_.resize(k_ * n_);
        for (std::size_t q = 0; q < batches_; ++q) {
            const float* bp = b.f.data() + offB_[q];
            for (std::size_t k = 0; k < k_; ++k)
                for (std::size_t j = 0; j < n_; ++j) bT_[j * k_ + k] = bp[k * n_ + j];
            for (std::size_t i = 0; i < m_; ++i) {
                const float* ar = a.f.data() + offA_[q] + i * k_;
                for (std::size_t j = 0; j < n_; ++j) o[(q * m_ + i) * n_ + j] = static_cast<float>(dotf(ar, bT_.data() + j * k_, k_));
            }
        }
    }

private:
    bool shaped_ = false;
    std::size_t m_ = 0, k_ = 0, n_ = 0, batches_ = 0;
    std::vector<std::size_t> offA_, offB_;
    std::vector<float> bT_;  // B^T of one batch (sized on the first run, reused)
};

// ---------------------------------------------------------------- softmax and normalisation

class Softmax : public Kernel {
public:
    Softmax(const Node& n, std::int64_t opset, bool log) : log_(log), legacy_(opset < 13), axis_(n.attr_i("axis", opset < 13 ? 1 : -1)) {}
    void run(const std::vector<const Tensor*>& in, const std::vector<Tensor*>& out) override {
        const Tensor& x = req(in, 0, "input");
        if (!shaped_) {
            const std::size_t r = x.shape.size();
            const auto ax = static_cast<std::size_t>(norm_axis(axis_, r));
            outer_ = 1, len_ = 1, inner_ = 1;
            if (legacy_) {  // flattened to 2-D at the axis
                for (std::size_t k = 0; k < ax; ++k) outer_ *= static_cast<std::size_t>(x.shape[k]);
                for (std::size_t k = ax; k < r; ++k) len_ *= static_cast<std::size_t>(x.shape[k]);
            } else {
                for (std::size_t k = 0; k < ax; ++k) outer_ *= static_cast<std::size_t>(x.shape[k]);
                len_ = static_cast<std::size_t>(x.shape[ax]);
                for (std::size_t k = ax + 1; k < r; ++k) inner_ *= static_cast<std::size_t>(x.shape[k]);
            }
            out[0]->set_shape(x.shape, false);
            shaped_ = true;
        }
        float* o = out[0]->f.data();
        for (std::size_t a = 0; a < outer_; ++a) {
            for (std::size_t c = 0; c < inner_; ++c) {
                const std::size_t base = a * len_ * inner_ + c;
                double mx = -std::numeric_limits<double>::infinity();
                for (std::size_t k = 0; k < len_; ++k) mx = std::max(mx, x.at(base + k * inner_));
                double sum = 0;
                for (std::size_t k = 0; k < len_; ++k) sum += std::exp(x.at(base + k * inner_) - mx);
                for (std::size_t k = 0; k < len_; ++k) {
                    const double v = x.at(base + k * inner_) - mx;
                    o[base + k * inner_] = static_cast<float>(log_ ? v - std::log(sum) : std::exp(v) / sum);
                }
            }
        }
    }

private:
    bool log_, legacy_;
    std::int64_t axis_;
    bool shaped_ = false;
    std::size_t outer_ = 1, len_ = 1, inner_ = 1;
};

class BatchNorm : public Kernel {
public:
    explicit BatchNorm(const Node& n) : eps_(n.attr_f("epsilon", 1e-5f)) {
        if (n.attr_i("training_mode", 0) != 0) throw Error("BatchNormalization in training mode");
    }
    void run(const std::vector<const Tensor*>& in, const std::vector<Tensor*>& out) override {
        const Tensor &x = req(in, 0, "X"), &sc = req(in, 1, "scale"), &b = req(in, 2, "B"), &mean = req(in, 3, "mean"),
                     &var = req(in, 4, "var");
        if (!shaped_) {
            if (x.shape.size() < 2) throw Error("BatchNormalization needs N x C x ...");
            c_ = static_cast<std::size_t>(x.shape[1]);
            for (const Tensor* t : {&sc, &b, &mean, &var}) {
                if (t->size() != c_) throw Error("BatchNormalization: scale, B, mean and var must hold one value per channel");
            }
            spatial_ = 1;
            for (std::size_t k = 2; k < x.shape.size(); ++k) spatial_ *= static_cast<std::size_t>(x.shape[k]);
            n_ = static_cast<std::size_t>(x.shape[0]);
            out[0]->set_shape(x.shape, false);
            shaped_ = true;
        }
        float* o = out[0]->f.data();
        for (std::size_t q = 0; q < n_; ++q) {
            for (std::size_t c = 0; c < c_; ++c) {
                const double inv = sc.at(c) / std::sqrt(var.at(c) + eps_);
                const double shift = b.at(c) - mean.at(c) * inv;
                const std::size_t base = (q * c_ + c) * spatial_;
                for (std::size_t s = 0; s < spatial_; ++s) o[base + s] = static_cast<float>(x.at(base + s) * inv + shift);
            }
        }
    }

private:
    float eps_;
    bool shaped_ = false;
    std::size_t n_ = 0, c_ = 0, spatial_ = 0;
};

class LayerNorm : public Kernel {
public:
    explicit LayerNorm(const Node& n) : axis_(n.attr_i("axis", -1)), eps_(n.attr_f("epsilon", 1e-5f)) {
        if (n.outputs.size() > 1) {
            for (std::size_t k = 1; k < n.outputs.size(); ++k)
                if (!n.outputs[k].empty()) throw Error("LayerNormalization: only the Y output is supported");
        }
    }
    void run(const std::vector<const Tensor*>& in, const std::vector<Tensor*>& out) override {
        const Tensor& x = req(in, 0, "X");
        const Tensor& sc = req(in, 1, "Scale");
        const Tensor* b = opt(in, 2);
        if (!shaped_) {
            const auto ax = static_cast<std::size_t>(norm_axis(axis_, x.shape.size()));
            outer_ = 1, len_ = 1;
            for (std::size_t k = 0; k < ax; ++k) outer_ *= static_cast<std::size_t>(x.shape[k]);
            for (std::size_t k = ax; k < x.shape.size(); ++k) len_ *= static_cast<std::size_t>(x.shape[k]);
            const Shape inner(x.shape.begin() + static_cast<std::ptrdiff_t>(ax), x.shape.end());
            is_ = broadcast_index(inner, sc.shape);
            if (b) ib_ = broadcast_index(inner, b->shape);
            out[0]->set_shape(x.shape, false);
            shaped_ = true;
        }
        float* o = out[0]->f.data();
        for (std::size_t a = 0; a < outer_; ++a) {
            const std::size_t base = a * len_;
            double mean = 0;
            for (std::size_t k = 0; k < len_; ++k) mean += x.at(base + k);
            mean /= static_cast<double>(len_);
            double var = 0;
            for (std::size_t k = 0; k < len_; ++k) var += (x.at(base + k) - mean) * (x.at(base + k) - mean);
            var /= static_cast<double>(len_);
            const double inv = 1.0 / std::sqrt(var + eps_);
            for (std::size_t k = 0; k < len_; ++k) {
                double v = (x.at(base + k) - mean) * inv * sc.at(is_[k]);
                if (b) v += b->at(ib_[k]);
                o[base + k] = static_cast<float>(v);
            }
        }
    }

private:
    std::int64_t axis_;
    float eps_;
    bool shaped_ = false;
    std::size_t outer_ = 1, len_ = 1;
    std::vector<std::size_t> is_, ib_;
};

// ---------------------------------------------------------------- shape operators

// Copies the input unchanged into a new shape (Reshape, Flatten, Squeeze, Unsqueeze).
class Reshape : public Kernel {
public:
    enum class Kind { Reshape, Flatten, Squeeze, Unsqueeze };
    Reshape(const Node& n, std::int64_t opset, Kind k) : kind_(k), opset_(opset) {
        allowzero_ = n.attr_i("allowzero", 0) != 0;
        axis_ = n.attr_i("axis", 1);
        axes_ = n.attr_ints("axes");
    }
    void run(const std::vector<const Tensor*>& in, const std::vector<Tensor*>& out) override {
        const Tensor& x = req(in, 0, "data");
        if (!shaped_) {
            out[0]->set_shape(target(x, in), x.is_int);
            if (out[0]->size() != x.size()) throw Error("the new shape does not match the number of values");
            shaped_ = true;
        }
        if (x.is_int) std::copy(x.i.begin(), x.i.end(), out[0]->i.begin());
        else std::copy(x.f.begin(), x.f.end(), out[0]->f.begin());
    }

private:
    Shape target(const Tensor& x, const std::vector<const Tensor*>& in) const {
        const Shape& s = x.shape;
        switch (kind_) {
            case Kind::Reshape: {
                Shape t = ints_of(req(in, 1, "shape"));
                std::int64_t known = 1;
                int minus = -1;
                for (std::size_t k = 0; k < t.size(); ++k) {
                    if (t[k] == 0 && !allowzero_) t[k] = k < s.size() ? s[k] : 1;
                    if (t[k] == -1) minus = static_cast<int>(k);
                    else known *= t[k];
                }
                if (minus >= 0) t[minus] = known == 0 ? 0 : static_cast<std::int64_t>(numel(s)) / known;
                return t;
            }
            case Kind::Flatten: {
                const auto ax = axis_ < 0 ? axis_ + static_cast<std::int64_t>(s.size()) : axis_;
                std::int64_t a = 1, b = 1;
                for (std::int64_t k = 0; k < static_cast<std::int64_t>(s.size()); ++k) (k < ax ? a : b) *= s[k];
                return {a, b};
            }
            case Kind::Squeeze: {
                Shape axes = opset_ >= 13 && opt(in, 1) ? ints_of(*opt(in, 1)) : axes_;
                for (auto& a : axes) a = norm_axis(a, s.size());
                Shape t;
                for (std::size_t k = 0; k < s.size(); ++k) {
                    const bool listed = std::find(axes.begin(), axes.end(), static_cast<std::int64_t>(k)) != axes.end();
                    if (axes.empty() ? s[k] != 1 : !listed) t.push_back(s[k]);
                    else if (s[k] != 1) throw Error("Squeeze of a dimension that is not 1");
                }
                return t;
            }
            case Kind::Unsqueeze: {
                Shape axes = opset_ >= 13 ? ints_of(req(in, 1, "axes")) : axes_;
                const std::size_t r = s.size() + axes.size();
                for (auto& a : axes) a = norm_axis(a, r);
                Shape t;
                std::size_t src = 0;
                for (std::size_t k = 0; k < r; ++k) {
                    if (std::find(axes.begin(), axes.end(), static_cast<std::int64_t>(k)) != axes.end()) t.push_back(1);
                    else t.push_back(s[src++]);
                }
                return t;
            }
        }
        return s;
    }
    Kind kind_;
    std::int64_t opset_;
    bool allowzero_ = false;
    std::int64_t axis_ = 1;
    Shape axes_;
    bool shaped_ = false;
};

// Gathers elements by a precomputed index table (Transpose, Slice, Gather, Concat, Expand, Split).
class Indexed : public Kernel {
protected:
    void copy(const Tensor& x, Tensor& o, const std::vector<std::size_t>& idx) {
        if (o.is_int) for (std::size_t e = 0; e < idx.size(); ++e) o.i[e] = x.is_int ? x.i[idx[e]] : static_cast<std::int64_t>(x.f[idx[e]]);
        else for (std::size_t e = 0; e < idx.size(); ++e) o.f[e] = static_cast<float>(x.at(idx[e]));
    }
    bool shaped_ = false;
};

class Transpose : public Indexed {
public:
    explicit Transpose(const Node& n) : perm_(n.attr_ints("perm")) {}
    void run(const std::vector<const Tensor*>& in, const std::vector<Tensor*>& out) override {
        const Tensor& x = req(in, 0, "data");
        if (!shaped_) {
            const std::size_t r = x.shape.size();
            if (perm_.empty()) for (std::size_t k = 0; k < r; ++k) perm_.push_back(static_cast<std::int64_t>(r - 1 - k));
            if (perm_.size() != r) throw Error("Transpose: perm does not match the rank");
            std::vector<bool> seen(r, false);
            for (auto q : perm_) {
                if (q < 0 || q >= static_cast<std::int64_t>(r) || seen[static_cast<std::size_t>(q)]) throw Error("Transpose: perm is not a permutation");
                seen[static_cast<std::size_t>(q)] = true;
            }
            Shape s(r);
            for (std::size_t k = 0; k < r; ++k) s[k] = x.shape[static_cast<std::size_t>(perm_[k])];
            out[0]->set_shape(s, x.is_int);
            const auto ist = strides_of(x.shape);
            idx_.resize(numel(s));
            std::vector<std::int64_t> pos(r, 0);
            for (std::size_t e = 0; e < idx_.size(); ++e) {
                std::size_t src = 0;
                for (std::size_t k = 0; k < r; ++k) src += static_cast<std::size_t>(pos[k]) * ist[static_cast<std::size_t>(perm_[k])];
                idx_[e] = src;
                for (int k = static_cast<int>(r) - 1; k >= 0; --k) {
                    if (++pos[k] < s[k]) break;
                    pos[k] = 0;
                }
            }
            shaped_ = true;
        }
        copy(x, *out[0], idx_);
    }

private:
    Shape perm_;
    std::vector<std::size_t> idx_;
};

class Slice : public Indexed {
public:
    Slice(const Node& n, std::int64_t opset) : opset_(opset), starts_(n.attr_ints("starts")), ends_(n.attr_ints("ends")), axes_(n.attr_ints("axes")) {}
    void run(const std::vector<const Tensor*>& in, const std::vector<Tensor*>& out) override {
        const Tensor& x = req(in, 0, "data");
        if (!shaped_) {
            Shape starts = starts_, ends = ends_, axes = axes_, steps;
            if (opset_ >= 10) {
                starts = ints_of(req(in, 1, "starts"));
                ends = ints_of(req(in, 2, "ends"));
                axes = opt(in, 3) ? ints_of(*opt(in, 3)) : Shape{};
                steps = opt(in, 4) ? ints_of(*opt(in, 4)) : Shape{};
            }
            const std::size_t r = x.shape.size();
            if (axes.empty()) for (std::size_t k = 0; k < starts.size(); ++k) axes.push_back(static_cast<std::int64_t>(k));
            if (ends.size() != starts.size() || axes.size() != starts.size() || (!steps.empty() && steps.size() != starts.size())) {
                throw Error("Slice: starts, ends, axes and steps differ in length");
            }
            std::vector<std::int64_t> b(r, 0), st(r, 1), len(x.shape);
            for (std::size_t q = 0; q < axes.size(); ++q) {
                const auto ax = static_cast<std::size_t>(norm_axis(axes[q], r));
                const std::int64_t dim = x.shape[ax], step = steps.empty() ? 1 : steps[q];
                if (step == 0) throw Error("Slice step 0");
                std::int64_t s0 = starts[q], e0 = ends[q];
                if (s0 < 0) s0 += dim;
                if (e0 < 0) e0 += dim;
                if (step > 0) {
                    s0 = std::clamp<std::int64_t>(s0, 0, dim);
                    e0 = std::clamp<std::int64_t>(e0, 0, dim);
                    len[ax] = std::max<std::int64_t>(0, (e0 - s0 + step - 1) / step);
                } else {
                    s0 = std::clamp<std::int64_t>(s0, -1, dim - 1);
                    e0 = std::clamp<std::int64_t>(e0, -1, dim - 1);
                    len[ax] = std::max<std::int64_t>(0, (s0 - e0 - step - 1) / -step);
                }
                b[ax] = s0;
                st[ax] = step;
            }
            out[0]->set_shape(len, x.is_int);
            const auto ist = strides_of(x.shape);
            idx_.resize(numel(len));
            std::vector<std::int64_t> pos(r, 0);
            for (std::size_t e = 0; e < idx_.size(); ++e) {
                std::size_t src = 0;
                for (std::size_t k = 0; k < r; ++k) src += static_cast<std::size_t>(b[k] + pos[k] * st[k]) * ist[k];
                idx_[e] = src;
                for (int k = static_cast<int>(r) - 1; k >= 0; --k) {
                    if (++pos[k] < len[k]) break;
                    pos[k] = 0;
                }
            }
            shaped_ = true;
        }
        copy(x, *out[0], idx_);
    }

private:
    std::int64_t opset_;
    Shape starts_, ends_, axes_;
    std::vector<std::size_t> idx_;
};

class Gather : public Indexed {
public:
    explicit Gather(const Node& n) : axis_(n.attr_i("axis", 0)) {}
    void run(const std::vector<const Tensor*>& in, const std::vector<Tensor*>& out) override {
        const Tensor &x = req(in, 0, "data"), &ind = req(in, 1, "indices");
        if (!shaped_) {
            const auto ax = static_cast<std::size_t>(norm_axis(axis_, x.shape.size()));
            Shape s(x.shape.begin(), x.shape.begin() + static_cast<std::ptrdiff_t>(ax));
            s.insert(s.end(), ind.shape.begin(), ind.shape.end());
            s.insert(s.end(), x.shape.begin() + static_cast<std::ptrdiff_t>(ax) + 1, x.shape.end());
            out[0]->set_shape(s, x.is_int);
            std::size_t outer = 1, inner = 1;
            for (std::size_t k = 0; k < ax; ++k) outer *= static_cast<std::size_t>(x.shape[k]);
            for (std::size_t k = ax + 1; k < x.shape.size(); ++k) inner *= static_cast<std::size_t>(x.shape[k]);
            const std::int64_t dim = x.shape[ax];
            const auto iv = ints_of(ind);
            for (std::size_t o = 0; o < outer; ++o) {
                for (std::int64_t q : iv) {
                    if (q < 0) q += dim;
                    if (q < 0 || q >= dim) throw Error("Gather index out of range");
                    for (std::size_t c = 0; c < inner; ++c) idx_.push_back((o * static_cast<std::size_t>(dim) + static_cast<std::size_t>(q)) * inner + c);
                }
            }
            shaped_ = true;
        }
        copy(x, *out[0], idx_);
    }

private:
    std::int64_t axis_;
    std::vector<std::size_t> idx_;
};

class Concat : public Kernel {
public:
    explicit Concat(const Node& n) : axis_(n.attr_i("axis", 0)) {}
    void run(const std::vector<const Tensor*>& in, const std::vector<Tensor*>& out) override {
        std::vector<const Tensor*>& args = args_;  // no allocation after the first run
        args.clear();
        for (auto* t : in) if (t && t->size() > 0) args.push_back(t);
        if (!shaped_) {
            if (args.empty()) throw Error("Concat of nothing");
            const auto& s0 = args[0]->shape;
            if (s0.empty()) throw Error("Concat of scalars");
            const auto ax = static_cast<std::size_t>(norm_axis(axis_, s0.size()));
            for (auto* a : args) {  // same rank, same sizes except along the axis
                if (a->shape.size() != s0.size()) throw Error("Concat: inputs of different ranks");
                for (std::size_t k = 0; k < s0.size(); ++k) {
                    if (k != ax && a->shape[k] != s0[k]) throw Error("Concat: input shapes differ outside the axis");
                }
            }
            Shape s = s0;
            s[ax] = 0;
            bool isInt = true;
            for (auto* a : args) {
                s[ax] += a->shape[ax];
                isInt = isInt && a->is_int;
            }
            out[0]->set_shape(s, isInt);
            outer_ = 1;
            for (std::size_t k = 0; k < ax; ++k) outer_ *= static_cast<std::size_t>(s0[k]);
            for (auto* a : args) {
                std::size_t chunk = 1;
                for (std::size_t k = ax; k < a->shape.size(); ++k) chunk *= static_cast<std::size_t>(a->shape[k]);
                chunks_.push_back(chunk);
            }
            shaped_ = true;
        }
        Tensor& o = *out[0];
        std::size_t e = 0;
        for (std::size_t q = 0; q < outer_; ++q) {
            for (std::size_t a = 0; a < args.size(); ++a) {
                for (std::size_t c = 0; c < chunks_[a]; ++c, ++e) {
                    const std::size_t src = q * chunks_[a] + c;
                    if (o.is_int) o.i[e] = args[a]->is_int ? args[a]->i[src] : static_cast<std::int64_t>(args[a]->f[src]);
                    else o.f[e] = static_cast<float>(args[a]->at(src));
                }
            }
        }
    }

private:
    std::int64_t axis_;
    bool shaped_ = false;
    std::size_t outer_ = 1;
    std::vector<std::size_t> chunks_;
    std::vector<const Tensor*> args_;
};

class Split : public Kernel {
public:
    Split(const Node& n, std::int64_t opset) : axis_(n.attr_i("axis", 0)), split_(n.attr_ints("split")), opset_(opset) {}
    void run(const std::vector<const Tensor*>& in, const std::vector<Tensor*>& out) override {
        const Tensor& x = req(in, 0, "input");
        if (!shaped_) {
            if (x.shape.empty()) throw Error("Split of a scalar");
            const auto ax = static_cast<std::size_t>(norm_axis(axis_, x.shape.size()));
            Shape parts = opset_ >= 13 && opt(in, 1) ? ints_of(*opt(in, 1)) : split_;
            const std::int64_t dim = x.shape[ax];
            if (parts.empty()) {
                const auto nout = static_cast<std::int64_t>(out.size());
                const std::int64_t each = (dim + nout - 1) / nout;
                for (std::int64_t k = 0; k < nout; ++k) parts.push_back(std::min(each, dim - k * each));
            }
            if (parts.size() != out.size()) throw Error("Split: number of parts does not match the outputs");
            std::int64_t total = 0;
            for (auto p : parts) {
                if (p < 0 || p > dim) throw Error("Split: a part is larger than the input");
                total += p;
            }
            if (total != dim) throw Error("Split: the parts do not add up to the input");
            outer_ = 1, inner_ = 1;
            for (std::size_t k = 0; k < ax; ++k) outer_ *= static_cast<std::size_t>(x.shape[k]);
            for (std::size_t k = ax + 1; k < x.shape.size(); ++k) inner_ *= static_cast<std::size_t>(x.shape[k]);
            std::int64_t at = 0;
            for (std::size_t q = 0; q < parts.size(); ++q) {
                Shape s = x.shape;
                s[ax] = parts[q];
                if (out[q]) out[q]->set_shape(s, x.is_int);
                begin_.push_back(static_cast<std::size_t>(at));
                at += parts[q];
            }
            parts_ = parts;
            dim_ = static_cast<std::size_t>(dim);
            shaped_ = true;
        }
        for (std::size_t q = 0; q < parts_.size(); ++q) {
            if (!out[q]) continue;
            Tensor& o = *out[q];
            std::size_t e = 0;
            for (std::size_t a = 0; a < outer_; ++a)
                for (std::int64_t k = 0; k < parts_[q]; ++k)
                    for (std::size_t c = 0; c < inner_; ++c, ++e) {
                        const std::size_t src = (a * dim_ + begin_[q] + static_cast<std::size_t>(k)) * inner_ + c;
                        if (o.is_int) o.i[e] = x.i[src];
                        else o.f[e] = x.f[src];
                    }
        }
    }

private:
    std::int64_t axis_;
    Shape split_;
    std::int64_t opset_;
    bool shaped_ = false;
    std::size_t outer_ = 1, inner_ = 1, dim_ = 0;
    Shape parts_;
    std::vector<std::size_t> begin_;
};

class Expand : public Indexed {
public:
    void run(const std::vector<const Tensor*>& in, const std::vector<Tensor*>& out) override {
        const Tensor& x = req(in, 0, "input");
        if (!shaped_) {
            const Shape s = broadcast(x.shape, ints_of(req(in, 1, "shape")));
            out[0]->set_shape(s, x.is_int);
            idx_ = broadcast_index(s, x.shape);
            shaped_ = true;
        }
        copy(x, *out[0], idx_);
    }

private:
    std::vector<std::size_t> idx_;
};

class ShapeOp : public Kernel {
public:
    explicit ShapeOp(const Node& n) : start_(n.attr_i("start", 0)), end_(n.attr_i("end", std::numeric_limits<std::int64_t>::max())) {}
    void run(const std::vector<const Tensor*>& in, const std::vector<Tensor*>& out) override {
        const Tensor& x = req(in, 0, "data");
        const auto r = static_cast<std::int64_t>(x.shape.size());
        std::int64_t s = start_ < 0 ? start_ + r : start_, e = end_ < 0 ? end_ + r : std::min(end_, r);
        s = std::clamp<std::int64_t>(s, 0, r);
        e = std::clamp<std::int64_t>(e, s, r);
        out[0]->set_shape({e - s}, true);
        for (std::int64_t k = s; k < e; ++k) out[0]->i[static_cast<std::size_t>(k - s)] = x.shape[static_cast<std::size_t>(k)];
    }

private:
    std::int64_t start_, end_;
};

class SizeOp : public Kernel {
public:
    void run(const std::vector<const Tensor*>& in, const std::vector<Tensor*>& out) override {
        out[0]->set_shape({}, true);
        out[0]->i[0] = static_cast<std::int64_t>(numel(req(in, 0, "data").shape));
    }
};

class Constant : public Kernel {
public:
    explicit Constant(const Node& n) {
        const Attr* v = n.attr("value");
        const Attr* vf = n.attr("value_float");
        const Attr* vfs = n.attr("value_floats");
        const Attr* vi = n.attr("value_int");
        const Attr* vis = n.attr("value_ints");
        if (v && v->has_t) {
            value_ = v->t;
        } else if (vf) {
            value_.set_shape({}, false);
            value_.f[0] = vf->f;
        } else if (vfs) {
            value_.set_shape({static_cast<std::int64_t>(vfs->floats.size())}, false);
            value_.f = vfs->floats;
        } else if (vi) {
            value_.set_shape({}, true);
            value_.i[0] = vi->i;
        } else if (vis) {
            value_.set_shape({static_cast<std::int64_t>(vis->ints.size())}, true);
            value_.i = vis->ints;
        } else {
            throw Error("Constant without a supported value");
        }
    }
    void run(const std::vector<const Tensor*>&, const std::vector<Tensor*>& out) override { *out[0] = value_; }

private:
    Tensor value_;
};

class ConstantOfShape : public Kernel {
public:
    explicit ConstantOfShape(const Node& n) {
        if (const Attr* a = n.attr("value"); a && a->has_t) value_ = a->t;
        else value_.set_shape({1}, false), value_.f[0] = 0;
    }
    void run(const std::vector<const Tensor*>& in, const std::vector<Tensor*>& out) override {
        out[0]->set_shape(ints_of(req(in, 0, "input")), value_.is_int);
        if (value_.is_int) std::fill(out[0]->i.begin(), out[0]->i.end(), value_.i.at(0));
        else std::fill(out[0]->f.begin(), out[0]->f.end(), value_.f.at(0));
    }

private:
    Tensor value_;
};

class Range : public Kernel {
public:
    void run(const std::vector<const Tensor*>& in, const std::vector<Tensor*>& out) override {
        const Tensor &s = req(in, 0, "start"), &l = req(in, 1, "limit"), &d = req(in, 2, "delta");
        const double start = s.at(0), limit = l.at(0), delta = d.at(0);
        const auto n = static_cast<std::int64_t>(std::max(0.0, std::ceil((limit - start) / delta)));
        out[0]->set_shape({n}, s.is_int);
        for (std::int64_t k = 0; k < n; ++k) {
            const double v = start + static_cast<double>(k) * delta;
            if (s.is_int) out[0]->i[static_cast<std::size_t>(k)] = static_cast<std::int64_t>(v);
            else out[0]->f[static_cast<std::size_t>(k)] = static_cast<float>(v);
        }
    }
};

// ---------------------------------------------------------------- reductions

class Reduce : public Kernel {
public:
    enum class Kind { Mean, Sum, Max, Min, L2, SumSquare };
    Reduce(const Node& n, std::int64_t opset, Kind k, bool axesInput)
        : kind_(k), axesInput_(axesInput), axes_(n.attr_ints("axes")), keep_(n.attr_i("keepdims", 1) != 0),
          noop_(n.attr_i("noop_with_empty_axes", 0) != 0) {
        (void)opset;
    }
    void run(const std::vector<const Tensor*>& in, const std::vector<Tensor*>& out) override {
        const Tensor& x = req(in, 0, "data");
        if (!shaped_) {
            Shape axes = axesInput_ && opt(in, 1) ? ints_of(*opt(in, 1)) : axes_;
            const std::size_t r = x.shape.size();
            std::vector<bool> red(r, false);
            if (axes.empty()) {
                if (!noop_) std::fill(red.begin(), red.end(), true);
            } else {
                for (auto a : axes) red[static_cast<std::size_t>(norm_axis(a, r))] = true;
            }
            Shape s, kept;
            for (std::size_t k = 0; k < r; ++k) {
                if (red[k]) {
                    if (keep_) s.push_back(1);
                } else {
                    s.push_back(x.shape[k]);
                }
                kept.push_back(red[k] ? 1 : x.shape[k]);
            }
            out[0]->set_shape(s, x.is_int && (kind_ == Kind::Max || kind_ == Kind::Min || kind_ == Kind::Sum));
            // target index (in the kept shape) of every input element
            const auto ost = strides_of(kept);
            target_.resize(x.size());
            std::vector<std::int64_t> pos(r, 0);
            for (std::size_t e = 0; e < x.size(); ++e) {
                std::size_t t = 0;
                for (std::size_t k = 0; k < r; ++k) t += red[k] ? 0 : static_cast<std::size_t>(pos[k]) * ost[k];
                target_[e] = t;
                for (int k = static_cast<int>(r) - 1; k >= 0; --k) {
                    if (++pos[k] < x.shape[k]) break;
                    pos[k] = 0;
                }
            }
            count_ = out[0]->size() ? x.size() / out[0]->size() : 0;
            acc_.assign(out[0]->size(), 0.0);
            shaped_ = true;
        }
        const bool mx = kind_ == Kind::Max, mn = kind_ == Kind::Min;
        std::fill(acc_.begin(), acc_.end(), mx ? -std::numeric_limits<double>::infinity() : mn ? std::numeric_limits<double>::infinity() : 0.0);
        for (std::size_t e = 0; e < x.size(); ++e) {
            const double v = x.at(e);
            double& a = acc_[target_[e]];
            if (mx) a = std::max(a, v);
            else if (mn) a = std::min(a, v);
            else if (kind_ == Kind::L2 || kind_ == Kind::SumSquare) a += v * v;
            else a += v;
        }
        Tensor& o = *out[0];
        for (std::size_t k = 0; k < o.size(); ++k) {
            double v = acc_[k];
            if (kind_ == Kind::Mean) v /= static_cast<double>(count_);
            if (kind_ == Kind::L2) v = std::sqrt(v);
            if (o.is_int) o.i[k] = static_cast<std::int64_t>(v);
            else o.f[k] = static_cast<float>(v);
        }
    }

private:
    Kind kind_;
    bool axesInput_;
    Shape axes_;
    bool keep_, noop_;
    bool shaped_ = false;
    std::vector<std::size_t> target_;
    std::vector<double> acc_;
    std::size_t count_ = 0;
};

class ArgMax : public Kernel {
public:
    ArgMax(const Node& n, bool max)
        : max_(max), axis_(n.attr_i("axis", 0)), keep_(n.attr_i("keepdims", 1) != 0), last_(n.attr_i("select_last_index", 0) != 0) {}
    void run(const std::vector<const Tensor*>& in, const std::vector<Tensor*>& out) override {
        const Tensor& x = req(in, 0, "data");
        if (!shaped_) {
            ax_ = static_cast<std::size_t>(norm_axis(axis_, x.shape.size()));
            Shape s;
            outer_ = 1, inner_ = 1;
            for (std::size_t k = 0; k < x.shape.size(); ++k) {
                if (k == ax_) {
                    if (keep_) s.push_back(1);
                } else {
                    s.push_back(x.shape[k]);
                }
                if (k < ax_) outer_ *= static_cast<std::size_t>(x.shape[k]);
                if (k > ax_) inner_ *= static_cast<std::size_t>(x.shape[k]);
            }
            len_ = static_cast<std::size_t>(x.shape[ax_]);
            out[0]->set_shape(s, true);
            shaped_ = true;
        }
        for (std::size_t a = 0; a < outer_; ++a)
            for (std::size_t c = 0; c < inner_; ++c) {
                std::size_t best = 0;
                double bv = x.at(a * len_ * inner_ + c);
                for (std::size_t k = 1; k < len_; ++k) {
                    const double v = x.at((a * len_ + k) * inner_ + c);
                    const bool better = max_ ? (last_ ? v >= bv : v > bv) : (last_ ? v <= bv : v < bv);
                    if (better) bv = v, best = k;
                }
                out[0]->i[a * inner_ + c] = static_cast<std::int64_t>(best);
            }
    }

private:
    bool max_;
    std::int64_t axis_;
    bool keep_, last_;
    bool shaped_ = false;
    std::size_t ax_ = 0, outer_ = 1, inner_ = 1, len_ = 0;
};

// ---------------------------------------------------------------- convolution and pooling

// Window geometry of Conv and pooling for 1 or 2 spatial dimensions (1-D runs as H = 1).
struct Window {
    std::size_t h = 1, w = 1, kh = 1, kw = 1, sh = 1, sw = 1, dh = 1, dw = 1, oh = 1, ow = 1;
    std::int64_t ph = 0, pw = 0, peh = 0, pew = 0;  // padding at the beginning / end

    void setup(const Node& n, const Shape& x, const Shape& kernel, bool ceil) {
        const std::size_t sp = x.size() - 2;
        if (sp < 1 || sp > 2) throw Error("only 1-D and 2-D windows are supported");
        auto get = [&](const char* name, std::size_t count, std::int64_t def) {
            Shape v = n.attr_ints(name);
            if (v.empty()) v.assign(count, def);
            if (v.size() != count) throw Error(std::string("attribute ") + name + " has the wrong length");
            return v;
        };
        const Shape strides = get("strides", sp, 1), dil = get("dilations", sp, 1);
        Shape pads = get("pads", 2 * sp, 0);
        if (kernel.size() != sp) throw Error("the kernel does not match the input's dimensions");
        for (std::size_t k = 0; k < sp; ++k) {
            if (strides[k] < 1 || dil[k] < 1 || kernel[k] < 1) throw Error("strides, dilations and kernel sizes must be at least 1");
        }
        for (auto p : pads) {
            if (p < 0) throw Error("negative padding");
        }
        const std::string autoPad = n.attr_s("auto_pad", "NOTSET");
        const Shape in(x.begin() + 2, x.end());
        Shape out(sp);
        for (std::size_t k = 0; k < sp; ++k) {
            const std::int64_t eff = (kernel[k] - 1) * dil[k] + 1;
            if (autoPad == "SAME_UPPER" || autoPad == "SAME_LOWER") {
                const std::int64_t o = (in[k] + strides[k] - 1) / strides[k];
                const std::int64_t total = std::max<std::int64_t>(0, (o - 1) * strides[k] + eff - in[k]);
                pads[k] = autoPad == "SAME_UPPER" ? total / 2 : total - total / 2;
                pads[k + sp] = total - pads[k];
            } else if (autoPad == "VALID") {
                pads[k] = pads[k + sp] = 0;
            } else if (autoPad != "NOTSET") {
                throw Error("auto_pad " + autoPad + " is not supported");
            }
            const std::int64_t span = in[k] + pads[k] + pads[k + sp] - eff;
            if (span < 0) throw Error("the window is larger than the input");
            std::int64_t o = ceil ? (span + strides[k] - 1) / strides[k] + 1 : span / strides[k] + 1;
            if (ceil && (o - 1) * strides[k] >= in[k] + pads[k]) --o;
            out[k] = o;
        }
        if (sp == 1) {
            w = static_cast<std::size_t>(in[0]), kw = static_cast<std::size_t>(kernel[0]), sw = static_cast<std::size_t>(strides[0]);
            dw = static_cast<std::size_t>(dil[0]), pw = pads[0], pew = pads[1], ow = static_cast<std::size_t>(out[0]);
        } else {
            h = static_cast<std::size_t>(in[0]), w = static_cast<std::size_t>(in[1]);
            kh = static_cast<std::size_t>(kernel[0]), kw = static_cast<std::size_t>(kernel[1]);
            sh = static_cast<std::size_t>(strides[0]), sw = static_cast<std::size_t>(strides[1]);
            dh = static_cast<std::size_t>(dil[0]), dw = static_cast<std::size_t>(dil[1]);
            ph = pads[0], pw = pads[1], peh = pads[2], pew = pads[3];
            oh = static_cast<std::size_t>(out[0]), ow = static_cast<std::size_t>(out[1]);
        }
    }
    Shape out_shape(std::int64_t n, std::int64_t c, std::size_t spatial) const {
        if (spatial == 1) return {n, c, static_cast<std::int64_t>(ow)};
        return {n, c, static_cast<std::int64_t>(oh), static_cast<std::int64_t>(ow)};
    }
};

class Conv : public Kernel {
public:
    explicit Conv(const Node& n) : node_(n), group_(n.attr_i("group", 1)) {}
    void run(const std::vector<const Tensor*>& in, const std::vector<Tensor*>& out) override {
        const Tensor &x = req(in, 0, "X"), &wt = req(in, 1, "W");
        const Tensor* b = opt(in, 2);
        if (!shaped_) {
            if (x.shape.size() != wt.shape.size()) throw Error("Conv: X and W ranks differ");
            const Shape kernel(wt.shape.begin() + 2, wt.shape.end());
            win_.setup(node_, x.shape, kernel, false);
            n_ = static_cast<std::size_t>(x.shape[0]);
            c_ = static_cast<std::size_t>(x.shape[1]);
            m_ = static_cast<std::size_t>(wt.shape[0]);
            cg_ = static_cast<std::size_t>(wt.shape[1]);
            if (cg_ * static_cast<std::size_t>(group_) != c_) throw Error("Conv: channels do not match the group");
            if (b && b->size() != m_) throw Error("Conv: B must hold one value per output channel");
            out[0]->set_shape(win_.out_shape(x.shape[0], wt.shape[0], x.shape.size() - 2), false);
            shaped_ = true;
        }
        float* o = out[0]->f.data();
        const Window& w = win_;
        const std::size_t mg = m_ / static_cast<std::size_t>(group_);
        if (x.is_int || wt.is_int) throw Error("Conv: integer tensors are not supported");
        const float* xp = x.f.data();
        const float* wp = wt.f.data();
        acc_.resize(w.ow);
        for (std::size_t q = 0; q < n_; ++q)
            for (std::size_t m = 0; m < m_; ++m) {
                const std::size_t g = m / mg;
                const double bias = b ? b->at(m) : 0.0;
                for (std::size_t oy = 0; oy < w.oh; ++oy) {
                    std::fill(acc_.begin(), acc_.end(), bias);
                    for (std::size_t c = 0; c < cg_; ++c) {
                        const std::size_t xc = g * cg_ + c;
                        for (std::size_t ky = 0; ky < w.kh; ++ky) {
                            const std::int64_t iy = static_cast<std::int64_t>(oy * w.sh + ky * w.dh) - w.ph;
                            if (iy < 0 || iy >= static_cast<std::int64_t>(w.h)) continue;
                            const float* xrow = xp + ((q * c_ + xc) * w.h + static_cast<std::size_t>(iy)) * w.w;
                            for (std::size_t kx = 0; kx < w.kw; ++kx) {
                                const double wv = wp[((m * cg_ + c) * w.kh + ky) * w.kw + kx];
                                // outputs whose input column ix = ox*sw + kx*dw - pw lies inside the row
                                const std::int64_t off = static_cast<std::int64_t>(kx * w.dw) - w.pw;
                                const std::int64_t sw = static_cast<std::int64_t>(w.sw);
                                std::int64_t ox0 = off >= 0 ? 0 : (-off + sw - 1) / sw;
                                std::int64_t ox1 = (static_cast<std::int64_t>(w.w) - 1 - off) / sw + 1;  // exclusive
                                ox1 = std::min<std::int64_t>(ox1, static_cast<std::int64_t>(w.ow));
                                if (static_cast<std::int64_t>(w.w) - 1 - off < 0) continue;
                                if (sw == 1) {
                                    const float* xs = xrow + off;
                                    for (std::int64_t ox = ox0; ox < ox1; ++ox) acc_[static_cast<std::size_t>(ox)] += wv * xs[ox];
                                } else {
                                    for (std::int64_t ox = ox0; ox < ox1; ++ox) acc_[static_cast<std::size_t>(ox)] += wv * xrow[ox * sw + off];
                                }
                            }
                        }
                    }
                    float* orow = o + ((q * m_ + m) * w.oh + oy) * w.ow;
                    for (std::size_t ox = 0; ox < w.ow; ++ox) orow[ox] = static_cast<float>(acc_[ox]);
                }
            }
    }

private:
    Node node_;
    std::int64_t group_;
    bool shaped_ = false;
    Window win_;
    std::size_t n_ = 0, c_ = 0, m_ = 0, cg_ = 0;
    std::vector<double> acc_;  // one output row (sized on the first run, reused)
};

// Transposed convolution (the decoder of a convolutional autoencoder), 1-D and 2-D:
// every input value scatters kernel x value into the output; out = s(i-1) + op + d(k-1) + 1 - pads.
class ConvTranspose : public Kernel {
public:
    explicit ConvTranspose(const Node& n) : node_(n), group_(n.attr_i("group", 1)) {
        const std::string ap = n.attr_s("auto_pad", "NOTSET");
        if (ap != "NOTSET" && ap != "VALID") throw Error("ConvTranspose: auto_pad " + ap + " is not supported");
        if (!n.attr_ints("output_shape").empty()) throw Error("ConvTranspose: output_shape is not supported (use pads)");
        if (group_ < 1) throw Error("ConvTranspose: group must be >= 1");
    }
    void run(const std::vector<const Tensor*>& in, const std::vector<Tensor*>& out) override {
        const Tensor &x = req(in, 0, "X"), &wt = req(in, 1, "W");
        const Tensor* b = opt(in, 2);
        if (x.is_int || wt.is_int) throw Error("ConvTranspose: integer tensors are not supported");
        if (!shaped_) {
            if (x.shape.size() != wt.shape.size() || x.shape.size() < 3 || x.shape.size() > 4) {
                throw Error("ConvTranspose: only 1-D and 2-D inputs with matching W are supported");
            }
            sp_ = x.shape.size() - 2;
            n_ = static_cast<std::size_t>(x.shape[0]);
            c_ = static_cast<std::size_t>(x.shape[1]);
            if (static_cast<std::size_t>(wt.shape[0]) != c_ || c_ % static_cast<std::size_t>(group_) != 0) {
                throw Error("ConvTranspose: channels do not match W or the group");
            }
            mg_ = static_cast<std::size_t>(wt.shape[1]);
            m_ = mg_ * static_cast<std::size_t>(group_);
            if (b && b->size() != m_) throw Error("ConvTranspose: B must hold one value per output channel");
            auto get = [&](const char* name, std::size_t count, std::int64_t def) {
                Shape v = node_.attr_ints(name);
                if (v.empty()) v.assign(count, def);
                if (v.size() != count) throw Error(std::string("ConvTranspose: attribute ") + name + " has the wrong length");
                return v;
            };
            const Shape st = get("strides", sp_, 1), dil = get("dilations", sp_, 1), op = get("output_padding", sp_, 0);
            Shape pads = get("pads", 2 * sp_, 0);
            if (node_.attr_s("auto_pad", "NOTSET") == "VALID") pads.assign(2 * sp_, 0);
            Shape os = {x.shape[0], static_cast<std::int64_t>(m_)};
            for (std::size_t k = 0; k < sp_; ++k) {
                const std::int64_t i = x.shape[2 + k], kk = wt.shape[2 + k];
                const std::int64_t o = st[k] * (i - 1) + op[k] + (kk - 1) * dil[k] + 1 - pads[k] - pads[k + sp_];
                if (o <= 0 || st[k] < 1 || dil[k] < 1) throw Error("ConvTranspose: the output would be empty");
                os.push_back(o);
            }
            const auto at = [&](const Shape& v, std::size_t k2, std::size_t k1) { return sp_ == 1 ? v[k1] : v[k2]; };
            ih_ = sp_ == 1 ? 1 : static_cast<std::size_t>(x.shape[2]);
            iw_ = static_cast<std::size_t>(x.shape.back());
            kh_ = sp_ == 1 ? 1 : static_cast<std::size_t>(wt.shape[2]);
            kw_ = static_cast<std::size_t>(wt.shape.back());
            sh_ = sp_ == 1 ? 1 : at(st, 0, 0);
            sw_ = at(st, 1, 0);
            dh_ = sp_ == 1 ? 1 : at(dil, 0, 0);
            dw_ = at(dil, 1, 0);
            ph_ = sp_ == 1 ? 0 : pads[0];
            pw_ = sp_ == 1 ? pads[0] : pads[1];
            oh_ = sp_ == 1 ? 1 : static_cast<std::size_t>(os[2]);
            ow_ = static_cast<std::size_t>(os.back());
            out[0]->set_shape(os, false);
            acc_.assign(n_ * m_ * oh_ * ow_, 0.0);
            shaped_ = true;
        }
        const std::size_t cg = c_ / static_cast<std::size_t>(group_);
        const float* xp = x.f.data();
        const float* wp = wt.f.data();
        for (std::size_t q = 0; q < n_; ++q)
            for (std::size_t m = 0; m < m_; ++m) {
                const double bias = b ? b->at(m) : 0.0;
                std::fill(acc_.begin() + static_cast<std::ptrdiff_t>((q * m_ + m) * oh_ * ow_),
                          acc_.begin() + static_cast<std::ptrdiff_t>((q * m_ + m + 1) * oh_ * ow_), bias);
            }
        for (std::size_t q = 0; q < n_; ++q)
            for (std::size_t c = 0; c < c_; ++c) {
                const std::size_t g = c / cg;
                for (std::size_t mo = 0; mo < mg_; ++mo) {
                    const std::size_t m = g * mg_ + mo;
                    double* orow0 = acc_.data() + (q * m_ + m) * oh_ * ow_;
                    for (std::size_t iy = 0; iy < ih_; ++iy) {
                        const float* xrow = xp + ((q * c_ + c) * ih_ + iy) * iw_;
                        for (std::size_t ky = 0; ky < kh_; ++ky) {
                            const std::int64_t oy = static_cast<std::int64_t>(iy) * sh_ + static_cast<std::int64_t>(ky) * dh_ - ph_;
                            if (oy < 0 || oy >= static_cast<std::int64_t>(oh_)) continue;
                            double* orow = orow0 + static_cast<std::size_t>(oy) * ow_;
                            for (std::size_t kx = 0; kx < kw_; ++kx) {
                                const double wv = wp[((c * mg_ + mo) * kh_ + ky) * kw_ + kx];
                                const std::int64_t off = static_cast<std::int64_t>(kx) * dw_ - pw_;
                                // inputs whose output column ox = ix*sw + off lies inside the row
                                const std::int64_t ix0 = off >= 0 ? 0 : (-off + sw_ - 1) / sw_;
                                const std::int64_t last = static_cast<std::int64_t>(ow_) - 1 - off;
                                if (last < 0) continue;
                                const std::int64_t ix1 = std::min<std::int64_t>(static_cast<std::int64_t>(iw_), last / sw_ + 1);
                                if (sw_ == 1) {
                                    double* os = orow + (ix0 + off);  // ix0 + off >= 0
                                    const float* xs = xrow + ix0;
                                    for (std::int64_t k = 0; k < ix1 - ix0; ++k) os[k] += wv * xs[k];
                                } else {
                                    for (std::int64_t ix = ix0; ix < ix1; ++ix) orow[ix * sw_ + off] += wv * xrow[ix];
                                }
                            }
                        }
                    }
                }
            }
        float* o = out[0]->f.data();
        for (std::size_t i = 0; i < acc_.size(); ++i) o[i] = static_cast<float>(acc_[i]);
    }

private:
    Node node_;
    std::int64_t group_;
    bool shaped_ = false;
    std::size_t sp_ = 1, n_ = 0, c_ = 0, m_ = 0, mg_ = 0, ih_ = 1, iw_ = 1, kh_ = 1, kw_ = 1, oh_ = 1, ow_ = 1;
    std::int64_t sh_ = 1, sw_ = 1, dh_ = 1, dw_ = 1, ph_ = 0, pw_ = 0;
    std::vector<double> acc_;  // the whole output in double (sized on the first run, reused)
};

class Pool : public Kernel {
public:
    Pool(const Node& n, bool max) : node_(n), max_(max), countPad_(n.attr_i("count_include_pad", 0) != 0), ceil_(n.attr_i("ceil_mode", 0) != 0) {
        if (n.outputs.size() > 1 && !n.outputs[1].empty()) throw Error("MaxPool indices output is not supported");
        if (n.attr_ints("kernel_shape").empty()) throw Error("pooling without kernel_shape");
        if (n.attr_i("storage_order", 0) != 0) throw Error("storage_order is not supported");
    }
    void run(const std::vector<const Tensor*>& in, const std::vector<Tensor*>& out) override {
        const Tensor& x = req(in, 0, "X");
        if (!shaped_) {
            win_.setup(node_, x.shape, node_.attr_ints("kernel_shape"), ceil_);
            n_ = static_cast<std::size_t>(x.shape[0]);
            c_ = static_cast<std::size_t>(x.shape[1]);
            out[0]->set_shape(win_.out_shape(x.shape[0], x.shape[1], x.shape.size() - 2), false);
            shaped_ = true;
        }
        float* o = out[0]->f.data();
        const Window& w = win_;
        for (std::size_t q = 0; q < n_ * c_; ++q)
            for (std::size_t oy = 0; oy < w.oh; ++oy)
                for (std::size_t ox = 0; ox < w.ow; ++ox) {
                    double acc = max_ ? -std::numeric_limits<double>::infinity() : 0.0;
                    std::size_t count = 0, padded = 0;
                    for (std::size_t ky = 0; ky < w.kh; ++ky) {
                        const std::int64_t iy = static_cast<std::int64_t>(oy * w.sh + ky * w.dh) - w.ph;
                        for (std::size_t kx = 0; kx < w.kw; ++kx) {
                            const std::int64_t ix = static_cast<std::int64_t>(ox * w.sw + kx * w.dw) - w.pw;
                            const bool insideY = iy >= 0 && iy < static_cast<std::int64_t>(w.h);
                            const bool insideX = ix >= 0 && ix < static_cast<std::int64_t>(w.w);
                            const bool inPadY = iy >= -w.ph && iy < static_cast<std::int64_t>(w.h) + w.peh;
                            const bool inPadX = ix >= -w.pw && ix < static_cast<std::int64_t>(w.w) + w.pew;
                            if (inPadY && inPadX) ++padded;
                            if (!insideY || !insideX) continue;
                            const double v = x.at((q * w.h + static_cast<std::size_t>(iy)) * w.w + static_cast<std::size_t>(ix));
                            if (max_) acc = std::max(acc, v);
                            else acc += v;
                            ++count;
                        }
                    }
                    if (!max_) acc /= static_cast<double>(countPad_ ? padded : std::max<std::size_t>(count, 1));
                    o[(q * w.oh + oy) * w.ow + ox] = static_cast<float>(acc);
                }
    }

private:
    Node node_;
    bool max_, countPad_, ceil_;
    bool shaped_ = false;
    Window win_;
    std::size_t n_ = 0, c_ = 0;
};

class GlobalPool : public Kernel {
public:
    explicit GlobalPool(bool max) : max_(max) {}
    void run(const std::vector<const Tensor*>& in, const std::vector<Tensor*>& out) override {
        const Tensor& x = req(in, 0, "X");
        if (!shaped_) {
            Shape s = x.shape;
            spatial_ = 1;
            for (std::size_t k = 2; k < s.size(); ++k) spatial_ *= static_cast<std::size_t>(s[k]), s[k] = 1;
            nc_ = static_cast<std::size_t>(s[0] * s[1]);
            out[0]->set_shape(s, false);
            shaped_ = true;
        }
        for (std::size_t q = 0; q < nc_; ++q) {
            double acc = max_ ? -std::numeric_limits<double>::infinity() : 0.0;
            for (std::size_t k = 0; k < spatial_; ++k) {
                const double v = x.at(q * spatial_ + k);
                acc = max_ ? std::max(acc, v) : acc + v;
            }
            out[0]->f[q] = static_cast<float>(max_ ? acc : acc / static_cast<double>(spatial_));
        }
    }

private:
    bool max_;
    bool shaped_ = false;
    std::size_t spatial_ = 1, nc_ = 0;
};

// ---------------------------------------------------------------- recurrent networks

class Recurrent : public Kernel {
public:
    Recurrent(const Node& n, bool lstm) : lstm_(lstm) {
        hidden_ = static_cast<std::size_t>(n.attr_i("hidden_size", 0));
        const std::string dir = n.attr_s("direction", "forward");
        if (dir == "forward") dirs_ = 1, reverse_ = false;
        else if (dir == "reverse") dirs_ = 1, reverse_ = true;
        else if (dir == "bidirectional") dirs_ = 2, reverse_ = false;
        else throw Error("direction " + dir);
        layout_ = n.attr_i("layout", 0);
        clip_ = n.attr_f("clip", 0.f);
        lbr_ = n.attr_i("linear_before_reset", 0) != 0;
        if (n.attr_i("input_forget", 0) != 0) throw Error("input_forget is not supported");
        const auto acts = n.attr_strings("activations");
        for (std::size_t k = 0; k < acts.size(); ++k) {
            const std::string want = k % (lstm ? 3 : 2) == 0 ? "Sigmoid" : "Tanh";
            if (acts[k] != want) throw Error("activation " + acts[k] + " is not supported (only the defaults)");
        }
    }

    void run(const std::vector<const Tensor*>& in, const std::vector<Tensor*>& out) override {
        const Tensor &x = req(in, 0, "X"), &W = req(in, 1, "W"), &R = req(in, 2, "R");
        if (x.is_int || W.is_int || R.is_int) throw Error("integer tensors are not supported in a recurrent layer");
        const Tensor* B = opt(in, 3);
        const Tensor* lens = opt(in, 4);
        const Tensor* h0 = opt(in, 5);
        const Tensor* c0 = lstm_ ? opt(in, 6) : nullptr;
        const Tensor* P = lstm_ ? opt(in, 7) : nullptr;
        const std::size_t G = lstm_ ? 4 : 3, H = hidden_;
        if (!shaped_) {
            if (x.shape.size() != 3) throw Error("X must be 3-D");
            seq_ = static_cast<std::size_t>(layout_ == 0 ? x.shape[0] : x.shape[1]);
            batch_ = static_cast<std::size_t>(layout_ == 0 ? x.shape[1] : x.shape[0]);
            input_ = static_cast<std::size_t>(x.shape[2]);
            if (W.shape.size() != 3 || R.shape.size() != 3) throw Error("W and R must be 3-D");
            if (H == 0) hidden_ = static_cast<std::size_t>(R.shape[2]);
            {  // every weight must match hidden_size, the directions and the input (a damaged model)
                const auto D = static_cast<std::int64_t>(dirs_), GH = static_cast<std::int64_t>(G * hidden_);
                const auto I = static_cast<std::int64_t>(input_), Hh = static_cast<std::int64_t>(hidden_);
                if (hidden_ == 0 || W.shape != Shape{D, GH, I} || R.shape != Shape{D, GH, Hh}) {
                    throw Error("W / R do not match hidden_size, the directions or the input");
                }
                const std::size_t state = dirs_ * batch_ * hidden_;
                if (B && B->size() != dirs_ * 2 * G * hidden_) throw Error("B does not match hidden_size");
                if (h0 && h0->size() != state) throw Error("initial_h does not match");
                if (c0 && c0->size() != state) throw Error("initial_c does not match");
                if (P && P->size() != dirs_ * 3 * hidden_) throw Error("P does not match hidden_size");
            }
            if (lens) {
                for (auto v : ints_of(*lens)) if (static_cast<std::size_t>(v) != seq_) throw Error("sequence_lens shorter than the sequence");
            }
            const auto S = static_cast<std::int64_t>(seq_), D = static_cast<std::int64_t>(dirs_), Bt = static_cast<std::int64_t>(batch_),
                       Hh = static_cast<std::int64_t>(hidden_);
            if (out.size() > 0 && out[0]) out[0]->set_shape(layout_ == 0 ? Shape{S, D, Bt, Hh} : Shape{Bt, S, D, Hh}, false);
            if (out.size() > 1 && out[1]) out[1]->set_shape(layout_ == 0 ? Shape{D, Bt, Hh} : Shape{Bt, D, Hh}, false);
            if (out.size() > 2 && out[2]) out[2]->set_shape(layout_ == 0 ? Shape{D, Bt, Hh} : Shape{Bt, D, Hh}, false);
            h_.assign(batch_ * hidden_, 0.f);
            c_.assign(batch_ * hidden_, 0.f);
            acc_.assign(G * hidden_, 0.f);
            gates_.assign(G * hidden_, 0.0);
            shaped_ = true;
        }
        const std::size_t Hs = hidden_;
        const std::size_t GH = G * Hs;
        if (packedW_ != W.f.data() || packedR_ != R.f.data()) {
            // per direction: W^T [input][G*H] and R^T [H][G*H], so the gate rows are contiguous
            wT_.assign(dirs_ * input_ * GH, 0.f);
            rT_.assign(dirs_ * Hs * GH, 0.f);
            for (std::size_t d = 0; d < dirs_; ++d)
                for (std::size_t row = 0; row < GH; ++row) {
                    for (std::size_t k = 0; k < input_; ++k) wT_[(d * input_ + k) * GH + row] = W.f[d * GH * input_ + row * input_ + k];
                    for (std::size_t k = 0; k < Hs; ++k) rT_[(d * Hs + k) * GH + row] = R.f[d * GH * Hs + row * Hs + k];
                }
            packedW_ = W.f.data();
            packedR_ = R.f.data();
        }
        for (std::size_t d = 0; d < dirs_; ++d) {
            const bool rev = reverse_ || d == 1;
            for (std::size_t b = 0; b < batch_; ++b)
                for (std::size_t j = 0; j < Hs; ++j) {
                    const std::size_t si = layout_ == 0 ? (d * batch_ + b) * Hs + j : (b * dirs_ + d) * Hs + j;
                    h_[b * Hs + j] = h0 ? static_cast<float>(h0->at(si)) : 0.f;
                    c_[b * Hs + j] = c0 ? static_cast<float>(c0->at(si)) : 0.f;
                }
            const std::size_t rOff = d * G * Hs * Hs, bOff = d * 2 * G * Hs, pOff = d * 3 * Hs;
            for (std::size_t step = 0; step < seq_; ++step) {
                const std::size_t t = rev ? seq_ - 1 - step : step;
                for (std::size_t b = 0; b < batch_; ++b) {
                    const std::size_t xOff = layout_ == 0 ? (t * batch_ + b) * input_ : (b * seq_ + t) * input_;
                    float* hb = &h_[b * Hs];
                    float* cb = &c_[b * Hs];
                    // input and recurrent parts of every gate
                    // gate pre-activations: biases, then x W^T and h R^T as contiguous axpy updates
                    // (the GRU candidate's recurrent part comes later, with the reset gate)
                    const float* xv = x.f.data() + xOff;
                    float* acc = acc_.data();
                    const std::size_t hRows = lstm_ ? GH : 2 * Hs;
                    for (std::size_t row = 0; row < GH; ++row) {
                        double bias = B ? B->at(bOff + row) : 0.0;
                        if (B && row < hRows) bias += B->at(bOff + GH + row);
                        acc[row] = static_cast<float>(bias);
                    }
                    axpy4(acc, wT_.data() + d * input_ * GH, xv, input_, GH, GH);
                    axpy4(acc, rT_.data() + d * Hs * GH, hb, Hs, GH, hRows);
                    if (lstm_ && !P && !(clip_ > 0)) {
                        // the common LSTM: gates i, o, f, c straight from the float sums
                        for (std::size_t j = 0; j < Hs; ++j) {
                            const float i = sigmoidf(acc[j]), o = sigmoidf(acc[Hs + j]), f = sigmoidf(acc[2 * Hs + j]);
                            const float c = tanh_gate(acc[3 * Hs + j]);
                            cb[j] = f * cb[j] + i * c;
                            acc[j] = o * tanh_gate(cb[j]);
                        }
                        for (std::size_t j = 0; j < Hs; ++j) hb[j] = acc[j];
                    } else {
                    for (std::size_t row = 0; row < GH; ++row) gates_[row] = acc[row];
                    if (lstm_) {
                        for (std::size_t j = 0; j < Hs; ++j) {
                            double gi = gates_[j], go = gates_[Hs + j], gf = gates_[2 * Hs + j], gc = gates_[3 * Hs + j];
                            if (P) {
                                gi += P->at(pOff + j) * cb[j];
                                gf += P->at(pOff + 2 * Hs + j) * cb[j];
                            }
                            gi = clip(gi), gf = clip(gf), gc = clip(gc);
                            const double i = sigmoidf(static_cast<float>(gi)), f = sigmoidf(static_cast<float>(gf)),
                                         c = tanh_gate(static_cast<float>(gc));
                            const float cn = static_cast<float>(f * cb[j] + i * c);
                            if (P) go += P->at(pOff + Hs + j) * cn;
                            go = clip(go);
                            const double o = sigmoidf(static_cast<float>(go));
                            cb[j] = cn;
                            gates_[j] = o * tanh_gate(cn);  // new h, kept until all j are done
                        }
                        for (std::size_t j = 0; j < Hs; ++j) hb[j] = static_cast<float>(gates_[j]);
                    } else {
                        // z, r, then the candidate with the reset gate
                        for (std::size_t j = 0; j < Hs; ++j) {
                            gates_[j] = sigmoidf(static_cast<float>(clip(gates_[j])));            // z
                            gates_[Hs + j] = sigmoidf(static_cast<float>(clip(gates_[Hs + j])));  // r
                        }
                        for (std::size_t j = 0; j < Hs; ++j) {
                            const std::size_t row = 2 * Hs + j;
                            const double rb = B ? B->at(bOff + G * Hs + row) : 0.0;
                            double rec = 0;
                            if (lbr_) {
                                for (std::size_t k = 0; k < Hs; ++k) rec += static_cast<double>(hb[k]) * R.at(rOff + row * Hs + k);
                                rec = gates_[Hs + j] * (rec + rb);
                            } else {
                                for (std::size_t k = 0; k < Hs; ++k)
                                    rec += static_cast<float>(gates_[Hs + k] * hb[k]) * R.at(rOff + row * Hs + k);
                                rec += rb;
                            }
                            const double hc = tanh_gate(static_cast<float>(clip(gates_[row] + rec)));
                            gates_[row] = (1.0 - gates_[j]) * hc + gates_[j] * hb[j];
                        }
                        for (std::size_t j = 0; j < Hs; ++j) hb[j] = static_cast<float>(gates_[2 * Hs + j]);
                    }
                    }
                    if (out.size() > 0 && out[0]) {
                        for (std::size_t j = 0; j < Hs; ++j) {
                            const std::size_t yi = layout_ == 0 ? ((t * dirs_ + d) * batch_ + b) * Hs + j : ((b * seq_ + t) * dirs_ + d) * Hs + j;
                            out[0]->f[yi] = hb[j];
                        }
                    }
                }
            }
            for (std::size_t b = 0; b < batch_; ++b)
                for (std::size_t j = 0; j < Hs; ++j) {
                    const std::size_t si = layout_ == 0 ? (d * batch_ + b) * Hs + j : (b * dirs_ + d) * Hs + j;
                    if (out.size() > 1 && out[1]) out[1]->f[si] = h_[b * Hs + j];
                    if (out.size() > 2 && out[2]) out[2]->f[si] = c_[b * Hs + j];
                }
        }
    }

private:
    double clip(double v) const { return clip_ > 0 ? std::clamp(v, -static_cast<double>(clip_), static_cast<double>(clip_)) : v; }
    bool lstm_;
    std::size_t hidden_ = 0, dirs_ = 1;
    bool reverse_ = false, lbr_ = false;
    std::int64_t layout_ = 0;
    float clip_ = 0;
    bool shaped_ = false;
    std::size_t seq_ = 0, batch_ = 0, input_ = 0;
    std::vector<float> h_, c_;
    std::vector<double> gates_;
    std::vector<float> acc_, wT_, rT_;  // gate sums; packed W^T, R^T
    const float* packedW_ = nullptr;
    const float* packedR_ = nullptr;
};

double erf_d(double x) { return std::erf(x); }

}  // namespace

std::unique_ptr<Kernel> make_kernel(const Node& n, std::int64_t opset) {
    const std::string& op = n.op;
    using U = std::unique_ptr<Kernel>;
    if (op == "Add") return U(new Binary(BinOp::Add, false));
    if (op == "Sub") return U(new Binary(BinOp::Sub, false));
    if (op == "Mul") return U(new Binary(BinOp::Mul, false));
    if (op == "Div") return U(new Binary(BinOp::Div, false));
    if (op == "Pow") return U(new Binary(BinOp::Pow, false));
    if (op == "Mod") {
        if (n.attr_i("fmod", 0) == 0) throw Error("Mod with fmod=0 is not supported");
        return U(new Binary(BinOp::Mod, false));
    }
    if (op == "Max") return U(new Binary(BinOp::Max, true));
    if (op == "Min") return U(new Binary(BinOp::Min, true));
    if (op == "Sum") return U(new Binary(BinOp::Add, true));
    if (op == "Mean") return U(new Binary(BinOp::Add, true, true));
    if (op == "Equal") return U(new Binary(BinOp::Equal, false));
    if (op == "Greater") return U(new Binary(BinOp::Greater, false));
    if (op == "Less") return U(new Binary(BinOp::Less, false));
    if (op == "GreaterOrEqual") return U(new Binary(BinOp::GreaterEq, false));
    if (op == "LessOrEqual") return U(new Binary(BinOp::LessEq, false));
    if (op == "And") return U(new Binary(BinOp::And, false));
    if (op == "Or") return U(new Binary(BinOp::Or, false));
    if (op == "Xor") return U(new Binary(BinOp::Xor, false));
    if (op == "Where") return U(new Where);

    if (op == "Neg") return U(new Unary([](double v) { return -v; }, true));
    if (op == "Abs") return U(new Unary([](double v) { return std::abs(v); }, true));
    if (op == "Not") return U(new Unary([](double v) { return v == 0 ? 1.0 : 0.0; }, true));
    if (op == "Sign") return U(new Unary([](double v) { return static_cast<double>((v > 0) - (v < 0)); }, true));
    if (op == "Sqrt") return U(new Unary([](double v) { return std::sqrt(v); }));
    if (op == "Reciprocal") return U(new Unary([](double v) { return 1.0 / v; }));
    if (op == "Exp") return U(new Unary([](double v) { return std::exp(v); }));
    if (op == "Log") return U(new Unary([](double v) { return std::log(v); }));
    if (op == "Erf") return U(new Unary(erf_d));
    if (op == "Floor") return U(new Unary([](double v) { return std::floor(v); }));
    if (op == "Ceil") return U(new Unary([](double v) { return std::ceil(v); }));
    if (op == "Round") return U(new Unary([](double v) { return std::nearbyint(v); }));
    if (op == "Sin") return U(new Unary([](double v) { return std::sin(v); }));
    if (op == "Cos") return U(new Unary([](double v) { return std::cos(v); }));
    if (op == "Relu") return U(new Unary([](double v) { return v > 0 ? v : 0.0; }));
    if (op == "Sigmoid") return U(new Unary([](double v) { return 1.0 / (1.0 + std::exp(-v)); }));
    if (op == "Tanh") return U(new Unary([](double v) { return std::tanh(v); }));
    if (op == "Softplus") return U(new Unary([](double v) { return v > 20 ? v : std::log1p(std::exp(v)); }));
    if (op == "Softsign") return U(new Unary([](double v) { return v / (1 + std::abs(v)); }));
    if (op == "LeakyRelu") {
        const double a = n.attr_f("alpha", 0.01f);
        return U(new Unary([a](double v) { return v >= 0 ? v : a * v; }));
    }
    if (op == "Elu") {
        const double a = n.attr_f("alpha", 1.f);
        return U(new Unary([a](double v) { return v >= 0 ? v : a * (std::exp(v) - 1); }));
    }
    if (op == "Selu") {
        const double a = n.attr_f("alpha", 1.67326319217681884765625f), g = n.attr_f("gamma", 1.05070102214813232421875f);
        return U(new Unary([a, g](double v) { return v > 0 ? g * v : g * (a * std::exp(v) - a); }));
    }
    if (op == "HardSigmoid") {
        const double a = n.attr_f("alpha", 0.2f), b = n.attr_f("beta", 0.5f);
        return U(new Unary([a, b](double v) { return std::max(0.0, std::min(1.0, a * v + b)); }));
    }
    if (op == "HardSwish") return U(new Unary([](double v) { return v * std::max(0.0, std::min(1.0, v / 6 + 0.5)); }));
    if (op == "Gelu") {
        if (n.attr_s("approximate", "none") == "tanh")
            return U(new Unary([](double v) { return 0.5 * v * (1 + std::tanh(0.7978845608028654 * (v + 0.044715 * v * v * v))); }));
        return U(new Unary([](double v) { return 0.5 * v * (1 + std::erf(v / 1.4142135623730951)); }));
    }
    if (op == "Clip") return U(new Clip(n, opset));
    if (op == "Identity" || op == "Dropout") return U(new Copy);
    if (op == "Cast") return U(new Cast(n));

    if (op == "Gemm") return U(new Gemm(n));
    if (op == "MatMul") return U(new MatMul);
    if (op == "Softmax") return U(new Softmax(n, opset, false));
    if (op == "LogSoftmax") return U(new Softmax(n, opset, true));
    if (op == "BatchNormalization") return U(new BatchNorm(n));
    if (op == "LayerNormalization") return U(new LayerNorm(n));

    if (op == "Reshape") return U(new Reshape(n, opset, Reshape::Kind::Reshape));
    if (op == "Flatten") return U(new Reshape(n, opset, Reshape::Kind::Flatten));
    if (op == "Squeeze") return U(new Reshape(n, opset, Reshape::Kind::Squeeze));
    if (op == "Unsqueeze") return U(new Reshape(n, opset, Reshape::Kind::Unsqueeze));
    if (op == "Transpose") return U(new Transpose(n));
    if (op == "Slice") return U(new Slice(n, opset));
    if (op == "Gather") return U(new Gather(n));
    if (op == "Concat") return U(new Concat(n));
    if (op == "Split") return U(new Split(n, opset));
    if (op == "Expand") return U(new Expand);
    if (op == "Shape") return U(new ShapeOp(n));
    if (op == "Size") return U(new SizeOp);
    if (op == "Constant") return U(new Constant(n));
    if (op == "ConstantOfShape") return U(new ConstantOfShape(n));
    if (op == "Range") return U(new Range);

    if (op == "ReduceMean") return U(new Reduce(n, opset, Reduce::Kind::Mean, opset >= 18));
    if (op == "ReduceSum") return U(new Reduce(n, opset, Reduce::Kind::Sum, opset >= 13));
    if (op == "ReduceMax") return U(new Reduce(n, opset, Reduce::Kind::Max, opset >= 18));
    if (op == "ReduceMin") return U(new Reduce(n, opset, Reduce::Kind::Min, opset >= 18));
    if (op == "ReduceL2") return U(new Reduce(n, opset, Reduce::Kind::L2, opset >= 18));
    if (op == "ReduceSumSquare") return U(new Reduce(n, opset, Reduce::Kind::SumSquare, opset >= 18));
    if (op == "ArgMax") return U(new ArgMax(n, true));
    if (op == "ArgMin") return U(new ArgMax(n, false));

    if (op == "Conv") return U(new Conv(n));
    if (op == "ConvTranspose") return U(new ConvTranspose(n));
    if (op == "MaxPool") return U(new Pool(n, true));
    if (op == "AveragePool") return U(new Pool(n, false));
    if (op == "GlobalAveragePool") return U(new GlobalPool(false));
    if (op == "GlobalMaxPool") return U(new GlobalPool(true));

    if (op == "LSTM") return U(new Recurrent(n, true));
    if (op == "GRU") return U(new Recurrent(n, false));

    throw Error(op + " is not supported");
}

}  // namespace onnx
}  // namespace ml
}  // namespace signallab
