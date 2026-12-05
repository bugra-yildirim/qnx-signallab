#include "signallab/ml/model.hpp"

#include "signallab/sdk/types.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace signallab {
namespace ml {

using nlohmann::json;
using sdk::ConfigError;

namespace {

[[noreturn]] void bad(const std::string& what) { throw ConfigError("model: " + what); }

std::vector<double> vec(const json& j, const char* key, std::size_t expect = 0) {
    if (!j.contains(key) || !j[key].is_array()) bad(std::string("missing list '") + key + "'");
    std::vector<double> v;
    v.reserve(j[key].size());
    for (const auto& e : j[key]) {
        if (!e.is_number()) bad(std::string("'") + key + "' must hold numbers");
        v.push_back(e.get<double>());
    }
    if (expect && v.size() != expect) bad(std::string("'") + key + "' has " + std::to_string(v.size()) + " values, expected " + std::to_string(expect));
    return v;
}

// Row-major matrix from a list of rows.
std::vector<double> matrix(const json& j, const char* key, std::size_t& rows, std::size_t cols) {
    if (!j.contains(key) || !j[key].is_array()) bad(std::string("missing matrix '") + key + "'");
    rows = j[key].size();
    std::vector<double> m;
    m.reserve(rows * cols);
    for (const auto& r : j[key]) {
        if (!r.is_array() || r.size() != cols) bad(std::string("rows of '") + key + "' must have " + std::to_string(cols) + " values");
        for (const auto& e : r) m.push_back(e.get<double>());
    }
    return m;
}

std::vector<int> ints(const json& j, const char* key, std::size_t expect) {
    if (!j.contains(key) || !j[key].is_array() || j[key].size() != expect) bad(std::string("'") + key + "' has the wrong length");
    std::vector<int> v;
    v.reserve(expect);
    for (const auto& e : j[key]) v.push_back(e.get<int>());
    return v;
}

struct Scale : Model::Step {
    std::vector<double> offset, scale;
    std::size_t out_size() const override { return offset.size(); }
    void run(const double* x, double* y) override {
        for (std::size_t i = 0; i < offset.size(); ++i) y[i] = (x[i] - offset[i]) * scale[i];
    }
};

struct Affine : Model::Step {
    std::vector<double> w, b;  // w: out x in
    std::size_t in = 0, out = 0;
    std::size_t out_size() const override { return out; }
    void run(const double* x, double* y) override {
        for (std::size_t r = 0; r < out; ++r) {
            double s = b[r];
            const double* row = w.data() + r * in;
            for (std::size_t c = 0; c < in; ++c) s += row[c] * x[c];
            y[r] = s;
        }
    }
};

struct Activation : Model::Step {
    enum class Fn { Identity, Relu, Tanh, Logistic, Softmax, LogisticPair } fn = Fn::Identity;
    std::size_t n = 0;
    std::size_t out_size() const override { return fn == Fn::LogisticPair ? 2 : n; }
    void run(const double* x, double* y) override {
        switch (fn) {
        case Fn::Identity: std::copy(x, x + n, y); break;
        case Fn::Relu: for (std::size_t i = 0; i < n; ++i) y[i] = x[i] > 0 ? x[i] : 0.0; break;
        case Fn::Tanh: for (std::size_t i = 0; i < n; ++i) y[i] = std::tanh(x[i]); break;
        case Fn::Logistic: for (std::size_t i = 0; i < n; ++i) y[i] = 1.0 / (1.0 + std::exp(-x[i])); break;
        case Fn::Softmax: {
            const double m = *std::max_element(x, x + n);
            double s = 0;
            for (std::size_t i = 0; i < n; ++i) s += (y[i] = std::exp(x[i] - m));
            for (std::size_t i = 0; i < n; ++i) y[i] /= s;
            break;
        }
        case Fn::LogisticPair: {
            const double p = 1.0 / (1.0 + std::exp(-x[0]));
            y[0] = 1.0 - p;
            y[1] = p;
            break;
        }
        }
    }
};

// Hotelling's T² in the principal subspace and the squared prediction error (SPE, Q) of the
// residual: the two classic PCA monitoring statistics.
struct PcaResidual : Model::Step {
    std::vector<double> mean, comp, var, d, t;  // comp: k x n
    std::size_t n = 0, k = 0;
    bool speFirst = false;
    std::size_t out_size() const override { return 2; }
    void run(const double* x, double* y) override {
        for (std::size_t i = 0; i < n; ++i) d[i] = x[i] - mean[i];
        double t2 = 0;
        for (std::size_t j = 0; j < k; ++j) {
            double s = 0;
            for (std::size_t i = 0; i < n; ++i) s += comp[j * n + i] * d[i];
            t[j] = s;
            t2 += s * s / var[j];
        }
        double spe = 0;
        for (std::size_t i = 0; i < n; ++i) {
            double r = d[i];
            for (std::size_t j = 0; j < k; ++j) r -= comp[j * n + i] * t[j];
            spe += r * r;
        }
        y[0] = speFirst ? spe : t2;
        y[1] = speFirst ? t2 : spe;
    }
};

struct Tree {
    std::vector<int> feature, left, right;
    std::vector<double> threshold, value;  // value: nodes x m (trees) or one path length per node
    // scikit-learn compares the input as float32 with float64 thresholds; doing the same keeps
    // a value that lies within float32 rounding of a threshold on the same side as in Python.
    int leaf(const double* x) const {
        int node = 0;
        while (left[static_cast<std::size_t>(node)] >= 0) {
            const auto u = static_cast<std::size_t>(node);
            const double v = static_cast<double>(static_cast<float>(x[feature[u]]));
            node = v <= threshold[u] ? left[u] : right[u];
        }
        return node;
    }
};

Tree parseTree(const json& t, std::size_t in, std::size_t valuesPerNode, bool pathValues) {
    Tree tr;
    const std::size_t nodes = t.at("left").size();
    if (nodes == 0) bad("empty tree");
    tr.left = ints(t, "left", nodes);
    tr.right = ints(t, "right", nodes);
    tr.feature = ints(t, "feature", nodes);
    tr.threshold = vec(t, "threshold", nodes);
    if (pathValues) {
        tr.value = vec(t, "path", nodes);
    } else {
        std::size_t rows = 0;
        tr.value = matrix(t, "value", rows, valuesPerNode);
        if (rows != nodes) bad("tree values do not match its nodes");
    }
    for (std::size_t i = 0; i < nodes; ++i) {
        const bool leaf = tr.left[i] < 0;
        if (leaf != (tr.right[i] < 0)) bad("tree node with one child");
        if (!leaf) {
            if (tr.left[i] >= static_cast<int>(nodes) || tr.right[i] >= static_cast<int>(nodes)) bad("tree child out of range");
            if (tr.left[i] <= static_cast<int>(i) || tr.right[i] <= static_cast<int>(i)) bad("tree children must follow their parent");
            if (tr.feature[i] < 0 || tr.feature[i] >= static_cast<int>(in)) bad("tree feature index out of range");
        }
    }
    return tr;
}

struct Trees : Model::Step {
    std::vector<Tree> trees;
    std::vector<double> base;
    std::size_t m = 1;
    bool mean = true;
    std::size_t out_size() const override { return m; }
    void run(const double* x, double* y) override {
        std::fill(y, y + m, 0.0);
        for (const auto& t : trees) {
            const auto node = static_cast<std::size_t>(t.leaf(x));
            for (std::size_t j = 0; j < m; ++j) y[j] += t.value[node * m + j];
        }
        const double f = mean ? 1.0 / static_cast<double>(trees.size()) : 1.0;
        for (std::size_t j = 0; j < m; ++j) y[j] = base[j] + y[j] * f;
    }
};

// Isolation forest: anomalies are isolated in few splits. Score 2^(-E[h(x)]/c(n)), near 1 for
// anomalies, about 0.5 or less for normal points (sklearn's score_samples is its negative).
struct IsolationForest : Model::Step {
    std::vector<Tree> trees;
    double norm = 1.0;  // c(max_samples)
    std::size_t out_size() const override { return 1; }
    void run(const double* x, double* y) override {
        double depth = 0;
        for (const auto& t : trees) depth += t.value[static_cast<std::size_t>(t.leaf(x))];
        depth /= static_cast<double>(trees.size());
        y[0] = std::pow(2.0, -depth / norm);
    }
};

struct Knn : Model::Step {
    std::vector<double> points;  // m x n
    std::vector<int> labels;
    std::vector<double> dist;
    std::vector<std::size_t> order;
    std::size_t m = 0, n = 0, k = 1, classes = 0;
    bool vote = false;
    std::size_t out_size() const override { return vote ? classes : 1; }
    void run(const double* x, double* y) override {
        for (std::size_t p = 0; p < m; ++p) {
            double s = 0;
            const double* q = points.data() + p * n;
            for (std::size_t i = 0; i < n; ++i) s += (x[i] - q[i]) * (x[i] - q[i]);
            dist[p] = s;
        }
        std::iota(order.begin(), order.end(), std::size_t{0});
        std::nth_element(order.begin(), order.begin() + static_cast<long>(k - 1), order.end(),
                         [this](std::size_t a, std::size_t b) { return dist[a] < dist[b] || (dist[a] == dist[b] && a < b); });
        if (vote) {
            std::fill(y, y + classes, 0.0);
            for (std::size_t i = 0; i < k; ++i) y[static_cast<std::size_t>(labels[order[i]])] += 1.0 / static_cast<double>(k);
        } else {
            double s = 0;
            for (std::size_t i = 0; i < k; ++i) s += std::sqrt(dist[order[i]]);
            y[0] = s / static_cast<double>(k);
        }
    }
};

std::unique_ptr<Model::Step> makeStep(const json& s, std::size_t in) {
    const std::string kind = s.value("kind", "");
    if (kind == "scale") {
        auto st = std::make_unique<Scale>();
        st->offset = vec(s, "offset", in);
        st->scale = vec(s, "scale", in);
        return st;
    }
    if (kind == "affine") {
        auto st = std::make_unique<Affine>();
        st->in = in;
        st->w = matrix(s, "weights", st->out, in);
        st->b = vec(s, "bias", st->out);
        if (st->out == 0) bad("affine step without outputs");
        return st;
    }
    if (kind == "activation") {
        auto st = std::make_unique<Activation>();
        st->n = in;
        const std::string f = s.value("function", "identity");
        using F = Activation::Fn;
        if (f == "identity") st->fn = F::Identity;
        else if (f == "relu") st->fn = F::Relu;
        else if (f == "tanh") st->fn = F::Tanh;
        else if (f == "logistic") st->fn = F::Logistic;
        else if (f == "softmax") st->fn = F::Softmax;
        else if (f == "logistic_pair") {
            if (in != 1) bad("logistic_pair needs one input");
            st->fn = F::LogisticPair;
        } else bad("unknown activation '" + f + "'");
        return st;
    }
    if (kind == "pca_residual") {
        auto st = std::make_unique<PcaResidual>();
        st->n = in;
        st->mean = vec(s, "mean", in);
        st->comp = matrix(s, "components", st->k, in);
        st->var = vec(s, "variances", st->k);
        for (double v : st->var) if (!(v > 0)) bad("PCA variances must be positive");
        st->speFirst = s.value("first", "t2") == "spe";
        st->d.assign(in, 0.0);
        st->t.assign(st->k, 0.0);
        return st;
    }
    if (kind == "trees") {
        auto st = std::make_unique<Trees>();
        st->m = s.value("outputs", 1);
        st->mean = s.value("combine", "mean") == "mean";
        st->base = s.contains("base") ? vec(s, "base", st->m) : std::vector<double>(st->m, 0.0);
        for (const auto& t : s.at("trees")) st->trees.push_back(parseTree(t, in, st->m, false));
        if (st->trees.empty()) bad("tree ensemble without trees");
        return st;
    }
    if (kind == "isolation_forest") {
        auto st = std::make_unique<IsolationForest>();
        st->norm = s.value("norm", 1.0);
        if (!(st->norm > 0)) bad("isolation forest norm must be positive");
        for (const auto& t : s.at("trees")) st->trees.push_back(parseTree(t, in, 1, true));
        if (st->trees.empty()) bad("isolation forest without trees");
        return st;
    }
    if (kind == "knn") {
        auto st = std::make_unique<Knn>();
        st->n = in;
        st->points = matrix(s, "points", st->m, in);
        st->k = s.value("k", 5);
        if (st->m == 0 || st->k == 0 || st->k > st->m) bad("k must be between 1 and the number of points");
        st->vote = s.value("mode", "distance") == "vote";
        if (st->vote) {
            st->labels = ints(s, "labels", st->m);
            st->classes = s.value("classes", 0);
            for (int l : st->labels) if (l < 0 || l >= static_cast<int>(st->classes)) bad("knn label out of range");
        }
        st->dist.assign(st->m, 0.0);
        st->order.assign(st->m, 0);
        return st;
    }
    bad("unknown step kind '" + kind + "'");
}

}  // namespace

double average_path_length(double n) {
    if (n <= 1) return 0.0;
    if (n <= 2) return 1.0;
    return 2.0 * (std::log(n - 1.0) + 0.5772156649015329) - 2.0 * (n - 1.0) / n;
}

Model::Model() = default;
Model::~Model() = default;
Model::Model(Model&&) noexcept = default;
Model& Model::operator=(Model&&) noexcept = default;

Model Model::from_json(const json& doc) {
    if (!doc.is_object() || doc.value("format", "") != "signallab.model/1") bad("not a signallab.model/1 document");
    Model m;
    m.task_ = doc.value("task", "transform");
    if (m.task_ != "anomaly" && m.task_ != "classify" && m.task_ != "regress" && m.task_ != "transform") {
        bad("unknown task '" + m.task_ + "'");
    }
    m.features_ = doc.at("features").get<std::vector<std::string>>();
    m.in_size_ = m.features_.size();
    if (m.in_size_ == 0) bad("no input features");
    std::size_t n = m.in_size_, widest = n;
    for (const auto& s : doc.at("steps")) {
        m.steps_.push_back(makeStep(s, n));
        n = m.steps_.back()->out_size();
        widest = std::max(widest, n);
    }
    if (m.steps_.empty()) bad("no steps");
    m.out_size_ = n;
    m.outputs_ = doc.value("outputs", std::vector<std::string>{});
    if (m.outputs_.size() != n) {
        m.outputs_.clear();
        for (std::size_t i = 0; i < n; ++i) m.outputs_.push_back(n == 1 ? std::string("value") : "y" + std::to_string(i));
    }
    m.classes_ = doc.value("classes", std::vector<std::string>{});
    if (m.task_ == "classify" && m.classes_.size() != n) bad("a classifier needs one output per class");
    m.a_.assign(widest, 0.0);
    m.b_.assign(widest, 0.0);
    return m;
}

void Model::evaluate(const double* x, double* y) {
    const double* src = x;
    double* bufs[2] = {a_.data(), b_.data()};
    for (std::size_t i = 0; i < steps_.size(); ++i) {
        double* dst = i + 1 == steps_.size() ? y : bufs[i % 2];
        steps_[i]->run(src, dst);
        src = dst;
    }
}

}  // namespace ml
}  // namespace signallab
