// Kernels of the ai.onnx.ml domain (classic machine learning, as exported by skl2onnx). The
// binary-classifier conventions (how one score becomes two, which label wins) follow ONNX
// Runtime, the reference the interpreter is checked against.

#include "onnx_internal.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>

namespace signallab {
namespace ml {
namespace onnx {

namespace {

enum class Post { None, Logistic, Softmax, SoftmaxZero };

Post post_of(const Node& n) {
    const std::string p = n.attr_s("post_transform", "NONE");
    if (p == "NONE") return Post::None;
    if (p == "LOGISTIC") return Post::Logistic;
    if (p == "SOFTMAX") return Post::Softmax;
    if (p == "SOFTMAX_ZERO") return Post::SoftmaxZero;
    throw Error("post_transform " + p + " is not supported");
}

double logistic(double x) {
    const double v = 1.0 / (1.0 + std::exp(-std::abs(x)));
    return x < 0 ? 1.0 - v : v;
}

void transform(std::vector<double>& s, Post p) {
    switch (p) {
        case Post::None: break;
        case Post::Logistic:
            for (auto& v : s) v = logistic(v);
            break;
        case Post::Softmax:
        case Post::SoftmaxZero: {
            double mx = -std::numeric_limits<double>::infinity();
            for (double v : s) mx = std::max(mx, v);
            double sum = 0;
            for (auto& v : s) {
                v = (p == Post::SoftmaxZero && v == 0) ? 0.0 : std::exp(v - mx);
                sum += v;
            }
            for (auto& v : s) v = sum > 0 ? v / sum : 0.0;
            break;
        }
    }
}

// One score for a two-class problem becomes two (ONNX Runtime's write_scores):
// 0/1: all weights positive (probability-like), 2/3: mixed weights (margin-like).
void second_class(std::vector<double>& s, Post p, int kind) {
    const double v = s[0];
    s.resize(2);
    if (kind == 0 || kind == 1) {
        if (p == Post::Logistic) {
            s[1] = logistic(v);
            s[0] = 1.0 - s[1];
        } else {
            s[1] = v;
            s[0] = 1.0 - v;
        }
    } else {
        if (p == Post::Logistic) {
            s[1] = logistic(v);
            s[0] = logistic(-v);
        } else {
            s[1] = v;
            s[0] = -v;
        }
    }
}

// Labels: int64 (classlabels_ints / classlabels_int64s) or strings (then the index is output)
struct Labels {
    std::vector<std::int64_t> ints;
    std::vector<std::string> strings;
    void read(const Node& n) {
        ints = n.attr_ints("classlabels_ints");
        if (ints.empty()) ints = n.attr_ints("classlabels_int64s");
        strings = n.attr_strings("classlabels_strings");
        if (ints.empty() && strings.empty()) throw Error("classifier without class labels");
    }
    std::size_t count() const { return ints.empty() ? strings.size() : ints.size(); }
    std::int64_t label(std::size_t k) const {
        if (k >= count()) throw Error("class index " + std::to_string(k) + " is beyond the " + std::to_string(count()) + " class labels");
        return ints.empty() ? static_cast<std::int64_t>(k) : ints[k];
    }
    std::vector<std::string> names() const {
        if (!strings.empty()) return strings;
        std::vector<std::string> v;
        for (auto i : ints) v.push_back(std::to_string(i));
        return v;
    }
};

// X as rows of features: [N, C] or [C]
void rows_of(const Tensor& x, std::size_t* n, std::size_t* c) {
    if (x.shape.size() == 1) *n = 1, *c = static_cast<std::size_t>(x.shape[0]);
    else if (x.shape.size() == 2) *n = static_cast<std::size_t>(x.shape[0]), *c = static_cast<std::size_t>(x.shape[1]);
    else throw Error("input must be 1-D or 2-D");
}

const Tensor& input0(const std::vector<const Tensor*>& in) {
    if (in.empty() || !in[0]) throw Error("missing input X");
    return *in[0];
}

// ---------------------------------------------------------------- simple transforms

class Scaler : public Kernel {
public:
    explicit Scaler(const Node& n) : offset_(n.attr_floats("offset")), scale_(n.attr_floats("scale")) {}
    void run(const std::vector<const Tensor*>& in, const std::vector<Tensor*>& out) override {
        const Tensor& x = input0(in);
        if (!shaped_) {
            rows_of(x, &n_, &c_);
            if ((offset_.size() != 1 && offset_.size() != c_) || (scale_.size() != 1 && scale_.size() != c_))
                throw Error("Scaler: offset/scale do not match the features");
            out[0]->set_shape(x.shape, false);
            shaped_ = true;
        }
        for (std::size_t r = 0; r < n_; ++r)
            for (std::size_t k = 0; k < c_; ++k) {
                const double off = offset_[offset_.size() == 1 ? 0 : k], sc = scale_[scale_.size() == 1 ? 0 : k];
                out[0]->f[r * c_ + k] = static_cast<float>((x.at(r * c_ + k) - off) * sc);
            }
    }

private:
    std::vector<float> offset_, scale_;
    bool shaped_ = false;
    std::size_t n_ = 0, c_ = 0;
};

class Normalizer : public Kernel {
public:
    explicit Normalizer(const Node& n) : norm_(n.attr_s("norm", "MAX")) {
        if (norm_ != "MAX" && norm_ != "L1" && norm_ != "L2") throw Error("norm " + norm_);
    }
    void run(const std::vector<const Tensor*>& in, const std::vector<Tensor*>& out) override {
        const Tensor& x = input0(in);
        if (!shaped_) {
            rows_of(x, &n_, &c_);
            out[0]->set_shape(x.shape, false);
            shaped_ = true;
        }
        for (std::size_t r = 0; r < n_; ++r) {
            double d = 0;
            for (std::size_t k = 0; k < c_; ++k) {
                const double v = x.at(r * c_ + k);
                if (norm_ == "MAX") d = std::max(d, v);
                else if (norm_ == "L1") d += std::abs(v);
                else d += v * v;
            }
            if (norm_ == "L2") d = std::sqrt(d);
            for (std::size_t k = 0; k < c_; ++k) out[0]->f[r * c_ + k] = static_cast<float>(d != 0 ? x.at(r * c_ + k) / d : x.at(r * c_ + k));
        }
    }

private:
    std::string norm_;
    bool shaped_ = false;
    std::size_t n_ = 0, c_ = 0;
};

class FeatureExtractor : public Kernel {  // ArrayFeatureExtractor
public:
    void run(const std::vector<const Tensor*>& in, const std::vector<Tensor*>& out) override {
        const Tensor& x = input0(in);
        if (in.size() < 2 || !in[1]) throw Error("missing indices");
        if (!shaped_) {
            idx_ = ints_of(*in[1]);
            const std::size_t last = static_cast<std::size_t>(x.shape.back());
            outer_ = x.size() / std::max<std::size_t>(last, 1);
            last_ = last;
            std::vector<std::int64_t> s(x.shape.begin(), x.shape.end() - 1);
            s.push_back(static_cast<std::int64_t>(idx_.size()));
            for (auto v : idx_) if (v < 0 || static_cast<std::size_t>(v) >= last) throw Error("index out of range");
            out[0]->set_shape(s, x.is_int);
            shaped_ = true;
        }
        for (std::size_t r = 0; r < outer_; ++r)
            for (std::size_t k = 0; k < idx_.size(); ++k) {
                const std::size_t src = r * last_ + static_cast<std::size_t>(idx_[k]);
                if (out[0]->is_int) out[0]->i[r * idx_.size() + k] = x.i[src];
                else out[0]->f[r * idx_.size() + k] = x.f[src];
            }
    }

private:
    bool shaped_ = false;
    std::vector<std::int64_t> idx_;
    std::size_t outer_ = 0, last_ = 0;
};

// Maps numbers to numbers (skl2onnx's IsolationForest maps leaf indices to path lengths).
class LabelEncoder : public Kernel {
public:
    explicit LabelEncoder(const Node& n) {
        auto numbers = [&](const char* ints, const char* floats, const char* tensor) {
            std::vector<double> v;
            for (auto x : n.attr_ints(ints)) v.push_back(static_cast<double>(x));
            for (auto x : n.attr_floats(floats)) v.push_back(x);
            if (v.empty() && n.attr(tensor) && n.attr(tensor)->has_t) {
                const Tensor& t = n.attr(tensor)->t;
                for (std::size_t k = 0; k < t.size(); ++k) v.push_back(t.at(k));
            }
            return v;
        };
        if (!n.attr_strings("keys_strings").empty() || !n.attr_strings("values_strings").empty())
            throw Error("LabelEncoder with strings is not supported");
        keys_ = numbers("keys_int64s", "keys_floats", "keys_tensor");
        values_ = numbers("values_int64s", "values_floats", "values_tensor");
        if (keys_.size() != values_.size() || keys_.empty()) throw Error("LabelEncoder keys and values differ in length");
        intOut_ = !n.attr_ints("values_int64s").empty();
        def_ = intOut_ ? static_cast<double>(n.attr_i("default_int64", -1)) : n.attr_f("default_float", -0.f);
        for (std::size_t k = 0; k < keys_.size(); ++k) map_[keys_[k]] = values_[k];
    }
    void run(const std::vector<const Tensor*>& in, const std::vector<Tensor*>& out) override {
        const Tensor& x = input0(in);
        if (!shaped_) {
            out[0]->set_shape(x.shape, intOut_);
            shaped_ = true;
        }
        for (std::size_t e = 0; e < x.size(); ++e) {
            const auto it = map_.find(x.at(e));
            const double v = it == map_.end() ? def_ : it->second;
            if (intOut_) out[0]->i[e] = static_cast<std::int64_t>(v);
            else out[0]->f[e] = static_cast<float>(v);
        }
    }

private:
    std::vector<double> keys_, values_;
    std::map<double, double> map_;
    double def_ = 0;
    bool intOut_ = false, shaped_ = false;
};

// Writes labels (out[0]) and scores (out[1]) of classifiers.
void prepare_classifier_outputs(const std::vector<Tensor*>& out, std::size_t n, std::size_t scores) {
    if (!out.empty() && out[0]) out[0]->set_shape({static_cast<std::int64_t>(n)}, true);
    if (out.size() > 1 && out[1]) out[1]->set_shape({static_cast<std::int64_t>(n), static_cast<std::int64_t>(scores)}, false);
}

// ---------------------------------------------------------------- linear models

class LinearClassifier : public Kernel {
public:
    explicit LinearClassifier(const Node& n) : coef_(n.attr_floats("coefficients")), icpt_(n.attr_floats("intercepts")), post_(post_of(n)) {
        labels_.read(n);
        multi_ = n.attr_i("multi_class", 0);
    }
    std::vector<std::string> labels() const override { return labels_.names(); }
    void run(const std::vector<const Tensor*>& in, const std::vector<Tensor*>& out) override {
        const Tensor& x = input0(in);
        if (!shaped_) {
            rows_of(x, &n_, &c_);
            if (c_ == 0 || coef_.size() % c_ != 0) throw Error("coefficients do not match the features");
            classes_ = coef_.size() / c_;
            binary_ = classes_ == 1 && labels_.count() == 2;
            if (!icpt_.empty() && icpt_.size() != classes_) throw Error("intercepts do not match the classes");
            if (!binary_ && labels_.count() < classes_) throw Error("fewer class labels than classes");
            prepare_classifier_outputs(out, n_, binary_ ? 2 : classes_);
            s_.resize(classes_);
            shaped_ = true;
        }
        for (std::size_t r = 0; r < n_; ++r) {
            s_.resize(classes_);
            for (std::size_t j = 0; j < classes_; ++j) {
                double acc = icpt_.empty() ? 0.0 : icpt_[j];
                for (std::size_t k = 0; k < c_; ++k) acc += x.at(r * c_ + k) * coef_[j * c_ + k];
                s_[j] = acc;
            }
            std::int64_t label;
            if (binary_) {
                label = labels_.label(s_[0] > 0 ? 1 : 0);
                second_class(s_, post_, 2);
            } else {
                const auto best = static_cast<std::size_t>(std::max_element(s_.begin(), s_.end()) - s_.begin());
                label = labels_.label(best);
                transform(s_, post_);
            }
            if (out[0]) out[0]->i[r] = label;
            if (out.size() > 1 && out[1]) for (std::size_t j = 0; j < s_.size(); ++j) out[1]->f[r * s_.size() + j] = static_cast<float>(s_[j]);
        }
    }

private:
    std::vector<float> coef_, icpt_;
    Post post_;
    Labels labels_;
    std::int64_t multi_ = 0;
    bool shaped_ = false, binary_ = false;
    std::size_t n_ = 0, c_ = 0, classes_ = 0;
    std::vector<double> s_;
};

class LinearRegressor : public Kernel {
public:
    explicit LinearRegressor(const Node& n)
        : coef_(n.attr_floats("coefficients")), icpt_(n.attr_floats("intercepts")), targets_(static_cast<std::size_t>(n.attr_i("targets", 1))),
          post_(post_of(n)) {}
    void run(const std::vector<const Tensor*>& in, const std::vector<Tensor*>& out) override {
        const Tensor& x = input0(in);
        if (!shaped_) {
            rows_of(x, &n_, &c_);
            if (coef_.size() != targets_ * c_) throw Error("coefficients do not match the features");
            if (!icpt_.empty() && icpt_.size() != targets_) throw Error("intercepts do not match the targets");
            out[0]->set_shape({static_cast<std::int64_t>(n_), static_cast<std::int64_t>(targets_)}, false);
            s_.resize(targets_);
            shaped_ = true;
        }
        for (std::size_t r = 0; r < n_; ++r) {
            for (std::size_t t = 0; t < targets_; ++t) {
                double acc = icpt_.empty() ? 0.0 : icpt_[t];
                for (std::size_t k = 0; k < c_; ++k) acc += x.at(r * c_ + k) * coef_[t * c_ + k];
                s_[t] = acc;
            }
            transform(s_, post_);
            for (std::size_t t = 0; t < targets_; ++t) out[0]->f[r * targets_ + t] = static_cast<float>(s_[t]);
        }
    }

private:
    std::vector<float> coef_, icpt_;
    std::size_t targets_;
    Post post_;
    bool shaped_ = false;
    std::size_t n_ = 0, c_ = 0;
    std::vector<double> s_;
};

// ---------------------------------------------------------------- support vector machines

struct SvmKernel {
    enum Type { Linear, Poly, Rbf, Sigmoid } type = Linear;
    double gamma = 0, coef0 = 0, degree = 0;
    void read(const Node& n) {
        const std::string k = n.attr_s("kernel_type", "LINEAR");
        if (k == "LINEAR") type = Linear;
        else if (k == "POLY") type = Poly;
        else if (k == "RBF") type = Rbf;
        else if (k == "SIGMOID") type = Sigmoid;
        else throw Error("kernel_type " + k);
        const auto p = n.attr_floats("kernel_params");
        if (!p.empty()) gamma = p[0];
        if (p.size() > 1) coef0 = p[1];
        if (p.size() > 2) degree = p[2];
    }
    double operator()(const Tensor& x, std::size_t xo, const std::vector<float>& sv, std::size_t so, std::size_t c) const {
        double dot = 0, dist = 0;
        for (std::size_t k = 0; k < c; ++k) {
            const double a = x.at(xo + k), b = sv[so + k];
            dot += a * b;
            dist += (a - b) * (a - b);
        }
        switch (type) {
            case Linear: return dot;
            case Poly: return std::pow(gamma * dot + coef0, degree);
            case Rbf: return std::exp(-gamma * dist);
            case Sigmoid: return std::tanh(gamma * dot + coef0);
        }
        return 0;
    }
};

// libsvm's pairwise coupling of class probabilities
void multiclass_probability(std::size_t k, const std::vector<double>& r, std::vector<double>& p) {
    const std::size_t maxIter = std::max<std::size_t>(100, k);
    std::vector<double> Q(k * k, 0.0), Qp(k, 0.0);
    const double eps = 0.005 / static_cast<double>(k);
    for (std::size_t t = 0; t < k; ++t) {
        p[t] = 1.0 / static_cast<double>(k);
        Q[t * k + t] = 0;
        for (std::size_t j = 0; j < t; ++j) {
            Q[t * k + t] += r[j * k + t] * r[j * k + t];
            Q[t * k + j] = Q[j * k + t];
        }
        for (std::size_t j = t + 1; j < k; ++j) {
            Q[t * k + t] += r[j * k + t] * r[j * k + t];
            Q[t * k + j] = -r[j * k + t] * r[t * k + j];
        }
    }
    for (std::size_t iter = 0; iter < maxIter; ++iter) {
        double pQp = 0;
        for (std::size_t t = 0; t < k; ++t) {
            Qp[t] = 0;
            for (std::size_t j = 0; j < k; ++j) Qp[t] += Q[t * k + j] * p[j];
            pQp += p[t] * Qp[t];
        }
        double maxErr = 0;
        for (std::size_t t = 0; t < k; ++t) maxErr = std::max(maxErr, std::abs(Qp[t] - pQp));
        if (maxErr < eps) break;
        for (std::size_t t = 0; t < k; ++t) {
            const double diff = (-Qp[t] + pQp) / Q[t * k + t];
            p[t] += diff;
            pQp = (pQp + diff * (diff * Q[t * k + t] + 2 * Qp[t])) / (1 + diff) / (1 + diff);
            for (std::size_t j = 0; j < k; ++j) {
                Qp[j] = (Qp[j] + diff * Q[t * k + j]) / (1 + diff);
                p[j] /= (1 + diff);
            }
        }
    }
}

double sigmoid_probability(double score, double a, double b) {
    const double v = score * a + b;
    return v >= 0 ? std::exp(-v) / (1 + std::exp(-v)) : 1.0 / (1 + std::exp(v));
}

class SvmClassifier : public Kernel {
public:
    explicit SvmClassifier(const Node& n)
        : sv_(n.attr_floats("support_vectors")), coef_(n.attr_floats("coefficients")), rho_(n.attr_floats("rho")),
          probA_(n.attr_floats("prob_a")), probB_(n.attr_floats("prob_b")), perClass_(n.attr_ints("vectors_per_class")), post_(post_of(n)) {
        labels_.read(n);
        kernel_.read(n);
    }
    std::vector<std::string> labels() const override { return labels_.names(); }
    void run(const std::vector<const Tensor*>& in, const std::vector<Tensor*>& out) override {
        const Tensor& x = input0(in);
        const std::size_t K = labels_.count();
        if (!shaped_) {
            rows_of(x, &n_, &c_);
            svc_ = !perClass_.empty();
            if (K < 2) throw Error("SVMClassifier needs at least 2 classes");
            const std::size_t pairs = K * (K - 1) / 2;
            proba_ = !probA_.empty();
            if (proba_ && (probA_.size() < pairs || probB_.size() < pairs)) throw Error("prob_a / prob_b do not match the classes");
            if (svc_) {
                if (perClass_.size() != K) throw Error("vectors_per_class does not match the classes");
                if (rho_.size() < pairs) throw Error("rho does not match the classes");
                nsv_ = 0;
                for (auto v : perClass_) {
                    if (v < 0 || v > (1 << 24)) throw Error("vectors_per_class is out of range");
                    starts_.push_back(nsv_), nsv_ += static_cast<std::size_t>(v);
                }
                if (sv_.size() != nsv_ * c_) throw Error("support vectors do not match the features");
                if (coef_.size() != (K - 1) * nsv_) throw Error("coefficients do not match the support vectors");
                kern_.resize(nsv_);
            } else if (c_ == 0 || coef_.empty() || coef_.size() % c_ != 0) {
                throw Error("coefficients do not match the features");
            } else if (coef_.size() / c_ > K) {
                throw Error("more linear SVMs than classes");
            }
            outScores_ = svc_ ? (proba_ ? K : (K == 2 ? 2 : pairs)) : (K == 2 && coef_.size() / c_ == 1 ? 2 : coef_.size() / c_);
            prepare_classifier_outputs(out, n_, outScores_);
            shaped_ = true;
        }
        std::vector<double>& s = s_;
        for (std::size_t r = 0; r < n_; ++r) {
            s.clear();
            std::int64_t label = 0;
            if (svc_) {
                for (std::size_t j = 0; j < nsv_; ++j) kern_[j] = kernel_(x, r * c_, sv_, j * c_, c_);
                votes_.assign(K, 0);
                std::size_t eval = 0;
                for (std::size_t i = 0; i < K; ++i)
                    for (std::size_t j = i + 1; j < K; ++j, ++eval) {
                        double sum = rho_[eval];
                        for (std::int64_t q = 0; q < perClass_[i]; ++q)
                            sum += coef_[(j - 1) * nsv_ + starts_[i] + static_cast<std::size_t>(q)] * kern_[starts_[i] + static_cast<std::size_t>(q)];
                        for (std::int64_t q = 0; q < perClass_[j]; ++q)
                            sum += coef_[i * nsv_ + starts_[j] + static_cast<std::size_t>(q)] * kern_[starts_[j] + static_cast<std::size_t>(q)];
                        s.push_back(sum);
                        ++votes_[sum > 0 ? i : j];
                    }
                if (proba_) {
                    std::vector<double>& rr = r_;
                    rr.assign(K * K, 0.0);
                    std::size_t e = 0;
                    for (std::size_t i = 0; i < K; ++i)
                        for (std::size_t j = i + 1; j < K; ++j, ++e) {
                            const double v = std::min(std::max(sigmoid_probability(s[e], probA_[e], probB_[e]), 1e-7), 1 - 1e-7);
                            rr[i * K + j] = v;
                            rr[j * K + i] = 1 - v;
                        }
                    p_.assign(K, 0.0);
                    multiclass_probability(K, rr, p_);
                    s = p_;
                    label = labels_.label(static_cast<std::size_t>(std::max_element(s.begin(), s.end()) - s.begin()));
                } else {
                    std::size_t best = 0;
                    for (std::size_t k = 1; k < K; ++k) if (votes_[k] > votes_[best]) best = k;
                    label = labels_.label(best);
                    if (K == 2) {  // one decision value: written as [-d, d]
                        second_class(s, post_, 2);
                    } else {
                        transform(s, post_);
                    }
                }
            } else {
                const std::size_t m = coef_.size() / c_;
                for (std::size_t j = 0; j < m; ++j) {
                    double acc = 0;
                    for (std::size_t k = 0; k < c_; ++k) acc += x.at(r * c_ + k) * coef_[j * c_ + k];
                    s.push_back(acc + (rho_.empty() ? 0.0 : rho_[std::min(j, rho_.size() - 1)]));
                }
                if (m == 1 && K == 2) {
                    label = labels_.label(s[0] > 0 ? 1 : 0);
                    second_class(s, post_, 2);
                } else {
                    label = labels_.label(static_cast<std::size_t>(std::max_element(s.begin(), s.end()) - s.begin()));
                    transform(s, post_);
                }
            }
            if (out[0]) out[0]->i[r] = label;
            if (out.size() > 1 && out[1])
                for (std::size_t j = 0; j < outScores_ && j < s.size(); ++j) out[1]->f[r * outScores_ + j] = static_cast<float>(s[j]);
        }
    }

private:
    std::vector<float> sv_, coef_, rho_, probA_, probB_;
    std::vector<std::int64_t> perClass_;
    Post post_;
    Labels labels_;
    SvmKernel kernel_;
    bool shaped_ = false, svc_ = false, proba_ = false;
    std::size_t n_ = 0, c_ = 0, nsv_ = 0, outScores_ = 0;
    std::vector<std::size_t> starts_;
    std::vector<double> kern_, s_, r_, p_;
    std::vector<int> votes_;
};

class SvmRegressor : public Kernel {
public:
    explicit SvmRegressor(const Node& n)
        : sv_(n.attr_floats("support_vectors")), coef_(n.attr_floats("coefficients")), rho_(n.attr_floats("rho")),
          nsv_(static_cast<std::size_t>(n.attr_i("n_supports", 0))), oneClass_(n.attr_i("one_class", 0) != 0), post_(post_of(n)) {
        kernel_.read(n);
    }
    void run(const std::vector<const Tensor*>& in, const std::vector<Tensor*>& out) override {
        const Tensor& x = input0(in);
        if (!shaped_) {
            rows_of(x, &n_, &c_);
            if (nsv_ > sv_.size()) throw Error("n_supports is larger than the support vectors");
            if (nsv_ > 0 && sv_.size() != nsv_ * c_) throw Error("support vectors do not match the features");
            if (nsv_ > 0 && coef_.size() != nsv_) throw Error("coefficients do not match the support vectors");
            if (nsv_ == 0 && coef_.size() != c_) throw Error("coefficients do not match the features");
            out[0]->set_shape({static_cast<std::int64_t>(n_), 1}, false);
            shaped_ = true;
        }
        for (std::size_t r = 0; r < n_; ++r) {
            double sum = rho_.empty() ? 0.0 : rho_[0];
            if (nsv_ > 0) {
                for (std::size_t j = 0; j < nsv_; ++j) sum += coef_[j] * kernel_(x, r * c_, sv_, j * c_, c_);
            } else {
                sum += kernel_(x, r * c_, coef_, 0, c_);
            }
            s_.assign(1, sum);  // no allocation after the first run
            if (oneClass_) s_[0] = sum > 0 ? 1.0 : -1.0;
            else transform(s_, post_);
            out[0]->f[r] = static_cast<float>(s_[0]);
        }
    }

private:
    std::vector<float> sv_, coef_, rho_;
    std::size_t nsv_;
    bool oneClass_;
    Post post_;
    SvmKernel kernel_;
    bool shaped_ = false;
    std::size_t n_ = 0, c_ = 0;
    std::vector<double> s_;
};

// ---------------------------------------------------------------- tree ensembles

class Trees : public Kernel {
public:
    Trees(const Node& n, bool classifier) : classifier_(classifier), post_(post_of(n)) {
        const auto treeIds = n.attr_ints("nodes_treeids"), nodeIds = n.attr_ints("nodes_nodeids"), feats = n.attr_ints("nodes_featureids");
        const auto modes = n.attr_strings("nodes_modes");
        const auto values = n.attr_floats(n.has("nodes_values") ? "nodes_values" : "nodes_values_as_tensor");
        const auto trueIds = n.attr_ints("nodes_truenodeids"), falseIds = n.attr_ints("nodes_falsenodeids");
        const auto missing = n.attr_ints("nodes_missing_value_tracks_true");
        const std::size_t count = treeIds.size();
        if (nodeIds.size() != count || modes.size() != count || feats.size() != count || values.size() != count ||
            trueIds.size() != count || falseIds.size() != count)
            throw Error("tree node attributes have different lengths");
        std::map<std::pair<std::int64_t, std::int64_t>, std::size_t> pos;
        for (std::size_t k = 0; k < count; ++k) pos[{treeIds[k], nodeIds[k]}] = k;
        nodes_.resize(count);
        std::map<std::int64_t, std::size_t> root;
        for (std::size_t k = 0; k < count; ++k) {
            N& d = nodes_[k];
            const std::string& m = modes[k];
            d.mode = m == "LEAF" ? Mode::Leaf : m == "BRANCH_LEQ" ? Mode::Leq : m == "BRANCH_LT" ? Mode::Lt : m == "BRANCH_GTE" ? Mode::Gte
                   : m == "BRANCH_GT" ? Mode::Gt : m == "BRANCH_EQ" ? Mode::Eq : m == "BRANCH_NEQ" ? Mode::Neq : Mode::Bad;
            if (d.mode == Mode::Bad) throw Error("node mode " + m);
            d.feature = static_cast<std::size_t>(feats[k]);
            d.value = values[k];
            d.missingTrue = k < missing.size() && missing[k] != 0;
            if (d.mode != Mode::Leaf) {
                const auto t = pos.find({treeIds[k], trueIds[k]}), f = pos.find({treeIds[k], falseIds[k]});
                if (t == pos.end() || f == pos.end()) throw Error("tree node points to a missing node");
                d.yes = t->second;
                d.no = f->second;
            }
            if (!root.count(treeIds[k]) || nodeIds[k] == 0) {
                if (!root.count(treeIds[k]) || nodeIds[k] == 0) root[treeIds[k]] = k;
            }
        }
        for (const auto& kv : root) roots_.push_back(kv.second);
        // A damaged model can link a node back to its ancestor: the walk would never end.
        // Depth-first over the branch links, refusing any cycle.
        {
            std::vector<unsigned char> state(count, 0);  // 0 new, 1 on the path, 2 done
            std::vector<std::pair<std::size_t, int>> stack;
            for (std::size_t s = 0; s < count; ++s) {
                if (state[s]) continue;
                stack.push_back({s, 0});
                state[s] = 1;
                while (!stack.empty()) {
                    auto& [k, child] = stack.back();
                    const N& d = nodes_[k];
                    if (d.mode == Mode::Leaf || child == 2) {
                        state[k] = 2;
                        stack.pop_back();
                        continue;
                    }
                    const std::size_t next = child++ == 0 ? d.yes : d.no;
                    if (state[next] == 1) throw Error("tree nodes form a cycle");
                    if (state[next] == 0) {
                        state[next] = 1;
                        stack.push_back({next, 0});
                    }
                }
            }
        }

        const char* pre = classifier ? "class_" : "target_";
        const auto wt = n.attr_ints(std::string(pre) + "treeids"), wn = n.attr_ints(std::string(pre) + "nodeids"),
                   wi = n.attr_ints(std::string(pre) + "ids");
        const auto ww = n.attr_floats(std::string(pre) + (n.has(std::string(pre) + "weights") ? "weights" : "weights_as_tensor"));
        if (wt.size() != wn.size() || wt.size() != wi.size() || wt.size() != ww.size()) throw Error("leaf weight attributes have different lengths");
        allPositive_ = true;
        std::vector<std::int64_t> usedClasses;
        for (std::size_t k = 0; k < wt.size(); ++k) {
            const auto it = pos.find({wt[k], wn[k]});
            if (it == pos.end()) throw Error("leaf weight for a missing node");
            nodes_[it->second].weights.push_back({static_cast<std::size_t>(wi[k]), ww[k]});
            if (ww[k] < 0) allPositive_ = false;
            if (std::find(usedClasses.begin(), usedClasses.end(), wi[k]) == usedClasses.end()) usedClasses.push_back(wi[k]);
        }
        base_ = n.attr_floats(n.has("base_values") ? "base_values" : "base_values_as_tensor");
        if (classifier) {
            labels_.read(n);
            outputs_ = labels_.count();
            if (outputs_ < 2) throw Error("a tree classifier needs at least two class labels");
            if (base_.size() > outputs_) throw Error("base_values do not match the classes");
            binaryCase_ = outputs_ == 2 && usedClasses.size() == 1;
        } else {
            outputs_ = static_cast<std::size_t>(n.attr_i("n_targets", 1));
            const std::string agg = n.attr_s("aggregate_function", "SUM");
            agg_ = agg == "SUM" ? Agg::Sum : agg == "AVERAGE" ? Agg::Average : agg == "MIN" ? Agg::Min : agg == "MAX" ? Agg::Max : Agg::Bad;
            if (agg_ == Agg::Bad) throw Error("aggregate_function " + agg);
        }
        for (const auto& d : nodes_)
            for (const auto& w : d.weights)
                if (w.first >= outputs_) throw Error("leaf weight for a class or target out of range");
    }
    std::vector<std::string> labels() const override { return classifier_ ? labels_.names() : std::vector<std::string>{}; }

    void run(const std::vector<const Tensor*>& in, const std::vector<Tensor*>& out) override {
        const Tensor& x = input0(in);
        if (!shaped_) {
            rows_of(x, &n_, &c_);
            for (const auto& d : nodes_) if (d.mode != Mode::Leaf && d.feature >= c_) throw Error("tree uses a feature the input does not have");
            if (classifier_) prepare_classifier_outputs(out, n_, outputs_);
            else out[0]->set_shape({static_cast<std::int64_t>(n_), static_cast<std::int64_t>(outputs_)}, false);
            score_.assign(outputs_, 0.0);
            has_.assign(outputs_, false);
            shaped_ = true;
        }
        for (std::size_t r = 0; r < n_; ++r) {
            std::fill(score_.begin(), score_.end(), classifier_ || agg_ == Agg::Sum || agg_ == Agg::Average ? 0.0
                                                    : agg_ == Agg::Min ? std::numeric_limits<double>::infinity()
                                                                       : -std::numeric_limits<double>::infinity());
            std::fill(has_.begin(), has_.end(), false);
            for (std::size_t root : roots_) {
                const N* d = &nodes_[root];
                while (d->mode != Mode::Leaf) {
                    const float v = static_cast<float>(x.at(r * c_ + d->feature));
                    bool yes;
                    if (std::isnan(v)) yes = d->missingTrue;
                    else {
                        switch (d->mode) {
                            case Mode::Leq: yes = v <= d->value; break;
                            case Mode::Lt: yes = v < d->value; break;
                            case Mode::Gte: yes = v >= d->value; break;
                            case Mode::Gt: yes = v > d->value; break;
                            case Mode::Eq: yes = v == d->value; break;
                            default: yes = v != d->value; break;
                        }
                    }
                    d = &nodes_[yes ? d->yes : d->no];
                }
                for (const auto& w : d->weights) {
                    double& s = score_[w.first];
                    if (!classifier_ && agg_ == Agg::Min) s = std::min(s, static_cast<double>(w.second));
                    else if (!classifier_ && agg_ == Agg::Max) s = std::max(s, static_cast<double>(w.second));
                    else s += w.second;
                    has_[w.first] = true;
                }
            }
            if (classifier_) finish_classifier(r, out);
            else finish_regressor(r, out);
        }
    }

private:
    enum class Mode { Leaf, Leq, Lt, Gte, Gt, Eq, Neq, Bad };
    enum class Agg { Sum, Average, Min, Max, Bad };
    struct N {
        Mode mode = Mode::Leaf;
        std::size_t feature = 0, yes = 0, no = 0;
        float value = 0;
        bool missingTrue = false;
        std::vector<std::pair<std::size_t, float>> weights;
    };

    void finish_regressor(std::size_t r, const std::vector<Tensor*>& out) {
        for (std::size_t t = 0; t < outputs_; ++t) {
            double v = score_[t];
            if (!has_[t] && (agg_ == Agg::Min || agg_ == Agg::Max)) v = 0;
            if (agg_ == Agg::Average) v /= static_cast<double>(roots_.size());
            if (t < base_.size()) v += base_[t];
            score_[t] = v;
        }
        transform(score_, post_);
        for (std::size_t t = 0; t < outputs_; ++t) out[0]->f[r * outputs_ + t] = static_cast<float>(score_[t]);
    }

    void finish_classifier(std::size_t r, const std::vector<Tensor*>& out) {
        std::vector<double>& s = tmp_;
        std::int64_t label = 0;
        int second = -1;
        if (outputs_ > 2) {
            s = score_;
            for (std::size_t k = 0; k < base_.size() && k < s.size(); ++k) s[k] += base_[k];
            label = labels_.label(static_cast<std::size_t>(std::max_element(s.begin(), s.end()) - s.begin()));
        } else {
            s = score_;
            bool has1 = has_[1];
            if (base_.size() == 2) {
                if (has_[1]) {
                    s[1] = base_[1] + s[0];
                    s[0] = -s[1];
                    // matches ONNX Runtime: base_values[0] is not used in this case
                } else {
                    s[1] += base_[1];
                    s[0] += base_[0];
                }
                has1 = true;
            } else if (base_.size() == 1) {
                s[0] += base_[0];
                if (!has_[1]) s.pop_back();
            } else if (!has_[1]) {
                s.pop_back();
            }
            if (s.size() == 2 && has1) {
                label = labels_.label(s[1] > s[0] ? 1 : 0);
            } else {
                const double pos = s[0];
                if (binaryCase_) {
                    if (allPositive_) {
                        second = pos > 0.5 ? 0 : 1;
                        label = labels_.label(pos > 0.5 ? 1 : 0);
                    } else {
                        second = pos > 0 ? 2 : 3;
                        label = labels_.label(pos > 0 ? 1 : 0);
                    }
                } else {
                    label = labels_.label(pos > 0 ? 1 : 0);
                }
            }
        }
        if (s.size() >= 2) transform(s, post_);
        else if (s.size() == 1) second_class(s, post_, second < 0 ? 2 : second);
        if (out[0]) out[0]->i[r] = label;
        if (out.size() > 1 && out[1])
            for (std::size_t j = 0; j < outputs_; ++j) out[1]->f[r * outputs_ + j] = static_cast<float>(j < s.size() ? s[j] : 0.0);
    }

    bool classifier_;
    Post post_;
    std::vector<N> nodes_;
    std::vector<std::size_t> roots_;
    std::vector<float> base_;
    Labels labels_;
    std::size_t outputs_ = 1;
    Agg agg_ = Agg::Sum;
    bool binaryCase_ = false, allPositive_ = true;
    bool shaped_ = false;
    std::size_t n_ = 0, c_ = 0;
    std::vector<double> score_, tmp_;
    std::vector<bool> has_;
};

}  // namespace

std::unique_ptr<Kernel> make_ml_kernel(const Node& n, std::int64_t opset) {
    (void)opset;
    const std::string& op = n.op;
    using U = std::unique_ptr<Kernel>;
    if (op == "Scaler") return U(new Scaler(n));
    if (op == "Normalizer") return U(new Normalizer(n));
    if (op == "ArrayFeatureExtractor") return U(new FeatureExtractor);
    if (op == "LabelEncoder") return U(new LabelEncoder(n));
    if (op == "LinearClassifier") return U(new LinearClassifier(n));
    if (op == "LinearRegressor") return U(new LinearRegressor(n));
    if (op == "SVMClassifier") return U(new SvmClassifier(n));
    if (op == "SVMRegressor") return U(new SvmRegressor(n));
    if (op == "TreeEnsembleClassifier") return U(new Trees(n, true));
    if (op == "TreeEnsembleRegressor") return U(new Trees(n, false));
    if (op == "ZipMap") throw Error("ZipMap is not supported: export the classifier with options {'zipmap': False}");
    if (op == "TreeEnsemble") throw Error("TreeEnsemble (ai.onnx.ml opset 5) is not supported: export with target_opset {'ai.onnx.ml': 3}");
    throw Error(op + " (ai.onnx.ml) is not supported");
}

}  // namespace onnx
}  // namespace ml
}  // namespace signallab
