// Detection blocks.

#include "blocks_internal.hpp"

#include "signallab/dsp/linalg.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <sstream>
#include <string>
#include <vector>

namespace signallab {
namespace blocks {
namespace {

using namespace sdk;

// Alarm with hysteresis and debounce. Raises when the value crosses `threshold`
// for `on_frames` consecutive frames; clears when it is back past
// threshold -/+ hysteresis for `off_frames` consecutive frames. With `latch`, a raised
// alarm stays raised until the block is reset (operator acknowledgement), as protective
// alarms do: otherwise a protective action that removes the symptom would clear the alarm
// and the system would oscillate.
class Threshold : public Block {
public:
    static BlockInfo info() {
        BlockInfo i;
        i.id = "detect.threshold";
        i.category = "Detect";
        i.title = "Threshold alarm";
        i.description = "Raises an alarm when a value crosses a threshold, with hysteresis and "
                        "debounce. Takes one named feature or a scalar.";
        i.inputs = {{"in", PortType::Features, "features (or a scalar)", {PortType::Scalar}}};
        i.outputs = {{"alarm", PortType::Event, "active while the alarm is raised"},
                     {"value", PortType::Scalar, "the monitored value"}};
        i.params = {
            text("feature", "Feature", "", "feature name; empty = first value"),
            choice("direction", "Alarm when", {"above", "below"}, "above"),
            tunable(number("threshold", "Threshold", 1.0, -1e300, 1e300)),
            tunable(number("hysteresis", "Hysteresis", 0.0, 0, 1e300)),
            tunable(integer("on_frames", "Frames to raise", 1, 1, 100000)),
            tunable(integer("off_frames", "Frames to clear", 1, 1, 100000)),
            boolean("latch", "Latch until acknowledged", false),
        };
        i.stateful = true;
        return i;
    }

    void configure(const nlohmann::json& p) override {
        feature_ = p["feature"];
        above_ = p["direction"] == "above";
        threshold_ = p["threshold"];
        hysteresis_ = p["hysteresis"];
        on_frames_ = p["on_frames"].get<long long>();
        off_frames_ = p["off_frames"].get<long long>();
        latch_ = p["latch"];
    }

    std::vector<Shape> prepare(const std::vector<Shape>& in) override {
        index_ = 0;
        if (in[0].type == PortType::Features && !feature_.empty()) {
            bool found = false;
            for (std::size_t i = 0; i < in[0].names.size(); ++i) {
                if (in[0].names[i] == feature_) { index_ = i; found = true; }
            }
            if (!found) {
                std::string names;
                for (const auto& n : in[0].names) names += (names.empty() ? "" : ", ") + n;
                throw ConfigError("input has no feature '" + feature_ + "' (available: " + names + ")");
            }
        }
        Shape ev; ev.type = PortType::Event; ev.size = 1;
        Shape sc; sc.type = PortType::Scalar; sc.size = 1;
        return {ev, sc};
    }

    void reset() override { active_ = false; count_ = 0; }

    void process(const Buffer* const* in, Buffer* const* out) override {
        const double v = in[0]->data[index_];
        const bool beyond = above_ ? v > threshold_ : v < threshold_;
        const bool back = above_ ? v < threshold_ - hysteresis_ : v > threshold_ + hysteresis_;
        if (!active_) {
            count_ = beyond ? count_ + 1 : 0;
            if (count_ >= on_frames_) { active_ = true; count_ = 0; }
        } else if (!latch_) {
            count_ = back ? count_ + 1 : 0;
            if (count_ >= off_frames_) { active_ = false; count_ = 0; }
        }
        out[0]->active = active_;
        out[0]->data[0] = v;
        out[1]->data[0] = v;
    }

private:
    std::string feature_;
    bool above_ = true;
    bool latch_ = false;
    double threshold_ = 1, hysteresis_ = 0;
    long long on_frames_ = 1, off_frames_ = 1, count_ = 0;
    bool active_ = false;
    std::size_t index_ = 0;
};

// Distance from a learned healthy baseline, in standard deviations. Learns mean and
// standard deviation of each feature from healthy data (fit), then outputs
// max_i |x_i - mean_i| / std_i over the selected features.
class ZScore : public Block {
public:
    static BlockInfo info() {
        BlockInfo i;
        i.id = "detect.zscore";
        i.category = "Detect";
        i.title = "Z-score anomaly";
        i.description = "Learns each feature's mean and spread from healthy data, then reports how many "
                        "standard deviations the current frame is away (largest over the features).";
        i.inputs = {{"in", PortType::Features, "features"}};
        i.outputs = {{"score", PortType::Scalar, "anomaly score in standard deviations"}};
        i.params = {text("feature", "Feature", "", "one feature name; empty = all features")};
        i.stateful = false;
        i.fittable = true;
        return i;
    }

    void configure(const nlohmann::json& p) override {
        feature_ = p["feature"];
        learned_ = p.contains("learned") ? p["learned"] : nlohmann::json();
    }

    std::vector<Shape> prepare(const std::vector<Shape>& in) override {
        names_ = in[0].names;
        selected_.clear();
        for (std::size_t i = 0; i < names_.size(); ++i) {
            if (feature_.empty() || names_[i] == feature_) selected_.push_back(i);
        }
        if (selected_.empty()) throw ConfigError("input has no feature '" + feature_ + "'");
        mean_.assign(names_.size(), 0.0);
        inv_std_.assign(names_.size(), 0.0);
        fitted_ = false;
        if (!learned_.is_null()) {
            const auto ln = learned_.at("names").get<std::vector<std::string>>();
            if (ln != names_) throw ConfigError("learned baseline is for different features; fit again");
            const auto m = learned_.at("mean").get<std::vector<double>>();
            const auto s = learned_.at("std").get<std::vector<double>>();
            for (std::size_t i = 0; i < names_.size(); ++i) {
                mean_[i] = m[i];
                inv_std_[i] = 1.0 / std::max(s[i], 1e-12 * std::max(1.0, std::fabs(m[i])));
            }
            fitted_ = true;
        }
        sum_.assign(names_.size(), 0.0);
        sum_sq_.assign(names_.size(), 0.0);
        Shape s;
        s.type = PortType::Scalar;
        s.size = 1;
        return {s};
    }

    bool ready(std::string* why) const override {
        if (!fitted_ && why) *why = "not fitted: learn a healthy baseline first (--fit N)";
        return fitted_;
    }

    void process(const Buffer* const* in, Buffer* const* out) override {
        double score = 0;
        if (fitted_) {
            for (std::size_t i : selected_) score = std::max(score, std::fabs(in[0]->data[i] - mean_[i]) * inv_std_[i]);
        }
        out[0]->data[0] = score;
    }

    void fit_begin() override {
        std::fill(sum_.begin(), sum_.end(), 0.0);
        std::fill(sum_sq_.begin(), sum_sq_.end(), 0.0);
        count_ = 0;
    }

    void fit_accumulate(const Buffer* const* in) override {
        // Welford's update: stable for any offset (Sum x^2 - n mean^2 loses all digits when the
        // spread is tiny compared with the mean, docs/ALGORITHM_ANALYSIS.md).
        ++count_;
        const double n = static_cast<double>(count_);
        for (std::size_t i = 0; i < names_.size(); ++i) {
            const double x = in[0]->data[i];
            const double d = x - sum_[i];
            sum_[i] += d / n;
            sum_sq_[i] += d * (x - sum_[i]);
        }
    }

    nlohmann::json fit_end() override {
        if (count_ < 2) throw ConfigError("detect.zscore needs at least 2 frames to fit");
        std::vector<double> m(names_.size()), s(names_.size());
        const double n = static_cast<double>(count_);
        for (std::size_t i = 0; i < names_.size(); ++i) {
            m[i] = sum_[i];
            s[i] = std::sqrt(std::max(0.0, sum_sq_[i]) / (n - 1.0));
        }
        return {{"names", names_}, {"mean", m}, {"std", s}, {"frames", count_}};
    }

private:
    std::string feature_;
    nlohmann::json learned_;
    std::vector<std::string> names_;
    std::vector<std::size_t> selected_;
    std::vector<double> mean_, inv_std_, sum_, sum_sq_;
    long long count_ = 0;
    bool fitted_ = false;
};

// Multivariate anomaly score: Mahalanobis distance of the feature vector from the healthy
// baseline, sqrt((x - mean)^T S^-1 (x - mean)), with S the covariance learned from healthy
// data. Unlike the per-feature z-score it knows how features move together (e.g. RMS and a
// band power that always rise together), so an unusual combination stands out even when
// each value alone looks normal. For n features of a healthy machine the score is typically
// around sqrt(n). `regularization` adds that fraction of each variance to the diagonal, which
// keeps S invertible when the baseline is short or two features are almost identical.
// With estimator = mcd the baseline is the Minimum Covariance Determinant of the healthy
// frames (dsp::min_cov_det): a minority of faulty or transient frames in the baseline neither
// moves the mean nor inflates the covariance, so they do not hide later faults.
class Mahalanobis : public Block {
public:
    static BlockInfo info() {
        BlockInfo i;
        i.id = "detect.mahalanobis";
        i.category = "Detect";
        i.title = "Mahalanobis anomaly";
        i.description = "Learns the mean and covariance of the features from healthy data, then reports "
                        "the Mahalanobis distance of each frame from that baseline (about sqrt(n) when healthy).";
        i.inputs = {{"in", PortType::Features, "features"}};
        i.outputs = {{"score", PortType::Scalar, "Mahalanobis distance"}};
        i.params = {text("features", "Features", "", "comma-separated feature names; empty = all"),
                    number("regularization", "Regularization", 0.01, 0, 10, "",
                           "fraction of each variance added to the diagonal"),
                    choice("estimator", "Estimator", {"classic", "mcd"}, "classic",
                           "classic: mean and covariance of every baseline frame; mcd: robust (Minimum Covariance "
                           "Determinant), for baselines that may contain some faulty or transient frames"),
                    number("support_fraction", "Support fraction", 0.75, 0.5, 1.0, "",
                           "mcd: share of the baseline frames assumed healthy")};
        i.fittable = true;
        return i;
    }

    void configure(const nlohmann::json& p) override {
        wanted_.clear();
        std::stringstream ss(p["features"].get<std::string>());
        for (std::string item; std::getline(ss, item, ',');) {
            const auto b = item.find_first_not_of(" \t"), e = item.find_last_not_of(" \t");
            if (b != std::string::npos) wanted_.push_back(item.substr(b, e - b + 1));
        }
        reg_ = p["regularization"];
        mcd_ = p["estimator"] == "mcd";
        support_ = p["support_fraction"];
        learned_ = p.contains("learned") ? p["learned"] : nlohmann::json();
    }

    std::vector<Shape> prepare(const std::vector<Shape>& in) override {
        idx_.clear();
        names_.clear();
        if (wanted_.empty()) {
            for (std::size_t i = 0; i < in[0].names.size(); ++i) idx_.push_back(i);
        } else {
            for (const auto& w : wanted_) {
                const auto it = std::find(in[0].names.begin(), in[0].names.end(), w);
                if (it == in[0].names.end()) throw ConfigError("input has no feature '" + w + "'");
                idx_.push_back(static_cast<std::size_t>(it - in[0].names.begin()));
            }
        }
        for (std::size_t i : idx_) names_.push_back(in[0].names[i]);
        const std::size_t n = idx_.size();
        if (n == 0) throw ConfigError("no features selected");
        d_.assign(n, 0.0);
        work_.assign(n, 0.0);
        sum_.assign(n, 0.0);
        outer_.assign(n * n, 0.0);
        shift_.assign(n, 0.0);
        mean_.assign(n, 0.0);
        fitted_ = false;
        if (!learned_.is_null()) {
            if (learned_.at("names").get<std::vector<std::string>>() != names_) {
                throw ConfigError("learned baseline is for different features; learn it again");
            }
            mean_ = learned_.at("mean").get<std::vector<double>>();
            l_ = learned_.at("cov").get<std::vector<double>>();
            if (mean_.size() != n || l_.size() != n * n) throw ConfigError("learned baseline has the wrong size");
            // Each variance gets its own floor (1e-12 of itself), so the distance does not depend on
            // the units of the features (verification F-016: one floor from the average variance
            // swamped features whose variance was ~10^12 times smaller). Only a constant feature
            // (variance 0) falls back to a floor from the average variance.
            double avg_var = 0.0;
            for (std::size_t i = 0; i < n; ++i) avg_var += l_[i * n + i];
            avg_var /= static_cast<double>(n);
            for (std::size_t i = 0; i < n; ++i) {
                const double v = l_[i * n + i];
                const double floor = 1e-12 * (v > 0 ? v : std::max(avg_var, 1e-300));
                l_[i * n + i] = v * (1.0 + reg_) + floor;
            }
            if (!dsp::cholesky(l_, n)) {
                throw ConfigError("baseline covariance is not positive definite: raise 'regularization' "
                                  "or learn from more frames");
            }
            fitted_ = true;
        }
        Shape s;
        s.type = PortType::Scalar;
        s.size = 1;
        return {s};
    }

    bool ready(std::string* why) const override {
        if (!fitted_ && why) *why = "not fitted: learn a healthy baseline first (--fit N)";
        return fitted_;
    }

    void process(const Buffer* const* in, Buffer* const* out) override {
        double score = 0.0;
        if (fitted_) {
            const double* x = in[0]->data.data();
            for (std::size_t i = 0; i < idx_.size(); ++i) d_[i] = x[idx_[i]] - mean_[i];
            score = dsp::mahalanobis_distance(l_, idx_.size(), d_.data(), work_.data());
        }
        out[0]->data[0] = score;
    }

    void fit_begin() override {
        std::fill(sum_.begin(), sum_.end(), 0.0);
        std::fill(outer_.begin(), outer_.end(), 0.0);
        count_ = 0;
        rows_.clear();
        rng_ = 0x2545F4914F6CDD1Dull;
    }

    void fit_accumulate(const Buffer* const* in) override {
        // Sums of (x - first frame): avoids cancellation when a feature's spread is small
        // compared with its mean.
        const std::size_t n = idx_.size();
        const double* x = in[0]->data.data();
        if (mcd_) {
            // mcd needs the frames themselves: all of the first kMcdRows, then a uniform
            // sample of them (reservoir sampling, fixed seed)
            if (rows_.size() < kMcdRows * n) {
                for (std::size_t i = 0; i < n; ++i) rows_.push_back(x[idx_[i]]);
            } else {
                rng_ ^= rng_ << 13;
                rng_ ^= rng_ >> 7;
                rng_ ^= rng_ << 17;
                const std::uint64_t k = rng_ % static_cast<std::uint64_t>(count_ + 1);
                if (k < kMcdRows) {
                    for (std::size_t i = 0; i < n; ++i) rows_[static_cast<std::size_t>(k) * n + i] = x[idx_[i]];
                }
            }
        }
        if (count_ == 0) for (std::size_t i = 0; i < n; ++i) shift_[i] = x[idx_[i]];
        for (std::size_t i = 0; i < n; ++i) d_[i] = x[idx_[i]] - shift_[i];
        for (std::size_t i = 0; i < n; ++i) {
            sum_[i] += d_[i];
            for (std::size_t j = 0; j < n; ++j) outer_[i * n + j] += d_[i] * d_[j];
        }
        ++count_;
    }

    nlohmann::json fit_end() override {
        if (count_ < 2) throw ConfigError("detect.mahalanobis needs at least 2 frames to fit");
        const std::size_t n = idx_.size();
        if (!mcd_ && static_cast<std::size_t>(count_) <= n) {
            // Fewer frames than features: the covariance is rank-deficient and only the ridge makes
            // it invertible, so the distance would be meaningless (verification F-030).
            throw ConfigError("detect.mahalanobis needs more baseline frames than features (" + std::to_string(count_) +
                              " frames, " + std::to_string(n) + " features): learn from more frames or select fewer "
                              "features");
        }
        const double c = static_cast<double>(count_);
        std::vector<double> m(n), cov(n * n);
        for (std::size_t i = 0; i < n; ++i) m[i] = sum_[i] / c;  // mean of the shifted data
        for (std::size_t i = 0; i < n; ++i) {
            for (std::size_t j = 0; j < n; ++j) cov[i * n + j] = (outer_[i * n + j] - c * m[i] * m[j]) / (c - 1.0);
        }
        for (std::size_t i = 0; i < n; ++i) m[i] += shift_[i];
        if (mcd_) {
            const std::size_t rows = rows_.size() / n;
            if (rows <= n + 1) {
                throw ConfigError("detect.mahalanobis (mcd) needs more baseline frames than features + 1 (" +
                                  std::to_string(rows) + " frames, " + std::to_string(n) + " features)");
            }
            const auto r = dsp::min_cov_det(rows_, rows, n, support_);
            rows_.clear();
            rows_.shrink_to_fit();
            return {{"names", names_}, {"mean", r.mean}, {"cov", r.cov}, {"frames", count_}, {"estimator", "mcd"},
                    {"support", r.support}, {"outliers", r.outliers}};
        }
        return {{"names", names_}, {"mean", m}, {"cov", cov}, {"frames", count_}};
    }

private:
    std::vector<std::string> wanted_, names_;
    std::vector<std::size_t> idx_;
    double reg_ = 0.01;
    bool mcd_ = false;
    double support_ = 0.75;
    static constexpr std::size_t kMcdRows = 20000;
    std::vector<double> rows_;
    std::uint64_t rng_ = 0;
    nlohmann::json learned_;
    std::vector<double> mean_, l_, d_, work_, sum_, outer_, shift_;
    long long count_ = 0;
    bool fitted_ = false;
};

// An alarm limit learned from healthy data: limit = factor x the q-quantile of the value over
// the baseline (e.g. 4/3 x the 99.9 % quantile, SKAB's rule for its detectors), with debounce
// like detect.threshold. Behind a learning detector it learns in a later stage (Engine::fit).
class Limit : public Block {
public:
    static BlockInfo info() {
        BlockInfo i;
        i.id = "detect.limit";
        i.category = "Detect";
        i.title = "Learned alarm limit";
        i.description = "Raises an alarm when a value exceeds a limit learned from healthy data: a factor times a "
                        "high quantile of the value over the baseline. With debounce.";
        i.inputs = {{"in", PortType::Features, "features (or a scalar)", {PortType::Scalar}}};
        i.outputs = {{"alarm", PortType::Event, "active while the alarm is raised"},
                     {"value", PortType::Scalar, "the monitored value"}};
        i.params = {text("feature", "Feature", "", "feature name; empty = first value"),
                    number("quantile", "Quantile", 0.999, 0.5, 1.0, "", "of the healthy values"),
                    tunable(number("factor", "Factor", 4.0 / 3.0, 0.1, 100, "", "limit = factor x quantile")),
                    tunable(integer("on_frames", "Frames to raise", 1, 1, 100000)),
                    tunable(integer("off_frames", "Frames to clear", 1, 1, 100000)),
                    boolean("latch", "Latch", false, "once raised, stays raised until acknowledged")};
        i.stateful = true;
        i.fittable = true;
        return i;
    }

    void configure(const nlohmann::json& p) override {
        feature_ = p["feature"];
        q_ = p["quantile"];
        factor_ = p["factor"];
        on_frames_ = p["on_frames"].get<long long>();
        off_frames_ = p["off_frames"].get<long long>();
        latch_ = p["latch"];
        fitted_ = false;
        if (p.contains("learned") && p["learned"].is_object()) {
            // the limit follows the factor (also when it is tuned while running)
            const auto& l = p["learned"];
            limit_ = l.contains("quantile_value") ? factor_ * l.at("quantile_value").get<double>() : l.at("limit").get<double>();
            fitted_ = true;
        }
    }

    std::vector<Shape> prepare(const std::vector<Shape>& in) override {
        index_ = 0;
        if (in[0].type == PortType::Features && !feature_.empty()) {
            bool found = false;
            for (std::size_t i = 0; i < in[0].names.size(); ++i)
                if (in[0].names[i] == feature_) index_ = i, found = true;
            if (!found) throw ConfigError("input has no feature '" + feature_ + "'");
        }
        reset();
        Shape ev;
        ev.type = PortType::Event;
        ev.size = 1;
        Shape sc;
        sc.type = PortType::Scalar;
        sc.size = 1;
        return {ev, sc};
    }

    bool ready(std::string* why) const override {
        if (!fitted_ && why) *why = "not fitted: learn a healthy baseline first (--fit N)";
        return fitted_;
    }

    void reset() override {
        active_ = false;
        count_ = 0;
    }

    void process(const Buffer* const* in, Buffer* const* out) override {
        const double v = in[0]->data[index_];
        if (fitted_) {
            if (!active_) {
                count_ = v > limit_ ? count_ + 1 : 0;
                if (count_ >= on_frames_) active_ = true, count_ = 0;
            } else if (!latch_) {
                count_ = v <= limit_ ? count_ + 1 : 0;
                if (count_ >= off_frames_) active_ = false, count_ = 0;
            }
        }
        out[0]->active = active_;
        out[0]->data[0] = v;
        out[1]->data[0] = v;
    }

    void fit_begin() override { values_.clear(); }
    void fit_accumulate(const Buffer* const* in) override { values_.push_back(in[0]->data[index_]); }
    nlohmann::json fit_end() override {
        if (values_.size() < 2) throw ConfigError("needs at least 2 frames to learn the limit");
        std::vector<double> v = values_;
        std::sort(v.begin(), v.end());
        // linear interpolation between order statistics (numpy's default quantile)
        const double pos = q_ * static_cast<double>(v.size() - 1);
        const auto lo = static_cast<std::size_t>(std::floor(pos));
        const auto hi = std::min(lo + 1, v.size() - 1);
        const double quant = v[lo] + (pos - static_cast<double>(lo)) * (v[hi] - v[lo]);
        return {{"limit", factor_ * quant}, {"quantile_value", quant}, {"frames", v.size()}};
    }

private:
    std::string feature_;
    double q_ = 0.999, factor_ = 4.0 / 3.0, limit_ = 0;
    long long on_frames_ = 1, off_frames_ = 1, count_ = 0;
    bool active_ = false, fitted_ = false, latch_ = false;
    std::size_t index_ = 0;
    std::vector<double> values_;
};

// Statistical process control on one value: the mean and standard deviation of the healthy
// value are learned (fit); EWMA and CUSUM then watch for drifts too small for a threshold on
// single frames. They run in the real-time loop and need no Python.
class ControlChart : public Block {
public:
    void configure(const nlohmann::json& p) override {
        feature_ = p["feature"];
        learned_ = p.contains("learned") ? p["learned"] : nlohmann::json();
    }

    std::vector<Shape> prepare(const std::vector<Shape>& in) override {
        index_ = 0;
        name_ = "value";
        if (in[0].type == PortType::Features) {
            if (in[0].names.empty()) throw ConfigError("input has no features");
            name_ = in[0].names[0];
            if (!feature_.empty()) {
                bool found = false;
                for (std::size_t i = 0; i < in[0].names.size(); ++i)
                    if (in[0].names[i] == feature_) index_ = i, found = true, name_ = feature_;
                if (!found) throw ConfigError("input has no feature '" + feature_ + "'");
            }
        }
        fitted_ = false;
        if (!learned_.is_null()) {
            if (learned_.value("name", std::string()) != name_) throw ConfigError("learned baseline is for another value; fit again");
            mean_ = learned_.at("mean").get<double>();
            std_ = std::max(learned_.at("std").get<double>(), 1e-12 * std::max(1.0, std::fabs(mean_)));
            fitted_ = true;
        }
        reset();
        Shape sc;
        sc.type = PortType::Scalar;
        sc.size = 1;
        Shape ev;
        ev.type = PortType::Event;
        ev.size = 1;
        return {sc, ev};
    }

    bool ready(std::string* why) const override {
        if (!fitted_ && why) *why = "not fitted: learn a healthy baseline first (--fit N)";
        return fitted_;
    }

    void fit_begin() override { sum_ = sum_sq_ = 0, count_ = 0; }
    void fit_accumulate(const Buffer* const* in) override {
        // Welford's update (sum_ = running mean, sum_sq_ = sum of squared deviations)
        const double v = in[0]->data[index_];
        ++count_;
        const double d = v - sum_;
        sum_ += d / static_cast<double>(count_);
        sum_sq_ += d * (v - sum_);
    }
    nlohmann::json fit_end() override {
        if (count_ < 2) throw ConfigError("needs at least 2 frames to fit");
        const double n = static_cast<double>(count_), m = sum_;
        const double s = std::sqrt(std::max(0.0, sum_sq_) / (n - 1.0));
        return {{"name", name_}, {"mean", m}, {"std", s}, {"frames", count_}};
    }

protected:
    double standardized(const Buffer* const* in) const { return (in[0]->data[index_] - mean_) / std_; }
    bool fitted_ = false;

private:
    std::string feature_, name_;
    nlohmann::json learned_;
    std::size_t index_ = 0;
    double mean_ = 0, std_ = 1, sum_ = 0, sum_sq_ = 0;
    long long count_ = 0;
};

// Exponentially weighted moving average chart (Roberts 1959). z_t = lambda x_t + (1 - lambda)
// z_t-1 of the standardized value; the score is z in units of its own steady-state spread
// sqrt(lambda / (2 - lambda)), so the usual limit is about 3.
class Ewma : public ControlChart {
public:
    static BlockInfo info() {
        BlockInfo i;
        i.id = "detect.ewma";
        i.category = "Detect";
        i.title = "EWMA drift";
        i.description = "Exponentially weighted moving average of one value against its healthy mean: finds "
                        "small, slow shifts. Learns mean and spread from healthy data.";
        i.inputs = {{"in", PortType::Features, "features (or a scalar)", {PortType::Scalar}}};
        i.outputs = {{"score", PortType::Scalar, "EWMA distance from the healthy mean, in its own standard deviations"},
                     {"alarm", PortType::Event, "active while the score is above the limit"}};
        i.params = {text("feature", "Feature", "", "feature name; empty = first value"),
                    number("lambda", "Weight of the new value", 0.2, 0.001, 1),
                    tunable(number("limit", "Limit", 3.0, 0, 1e300, "", "alarm when the score exceeds this"))};
        i.stateful = true;
        i.fittable = true;
        return i;
    }
    void configure(const nlohmann::json& p) override {
        ControlChart::configure(p);
        lambda_ = p["lambda"];
        limit_ = p["limit"];
        spread_ = std::sqrt(lambda_ / (2.0 - lambda_));
    }
    void reset() override { z_ = 0; }
    void process(const Buffer* const* in, Buffer* const* out) override {
        double score = 0;
        if (fitted_) {
            z_ = lambda_ * standardized(in) + (1.0 - lambda_) * z_;
            score = std::fabs(z_) / spread_;
        }
        out[0]->data[0] = score;
        out[1]->active = score > limit_;
        out[1]->data[0] = score;
    }

private:
    double lambda_ = 0.2, limit_ = 3, spread_ = 1, z_ = 0;
};

// Two-sided CUSUM (Page 1954) of the standardized value: S+ = max(0, S+ + x - k),
// S- = max(0, S- - x - k). Alarms when either sum exceeds h; k is the allowed drift.
class Cusum : public ControlChart {
public:
    static BlockInfo info() {
        BlockInfo i;
        i.id = "detect.cusum";
        i.category = "Detect";
        i.title = "CUSUM change";
        i.description = "Cumulative sum of the deviations of one value from its healthy mean, both directions: "
                        "detects a lasting change quickly. Learns mean and spread from healthy data.";
        i.inputs = {{"in", PortType::Features, "features (or a scalar)", {PortType::Scalar}}};
        i.outputs = {{"score", PortType::Scalar, "larger of the two cumulative sums"},
                     {"alarm", PortType::Event, "active while the score is above h"}};
        i.params = {text("feature", "Feature", "", "feature name; empty = first value"),
                    tunable(number("k", "Allowed drift k", 0.5, 0, 100, "", "in standard deviations")),
                    tunable(number("h", "Decision limit h", 5.0, 0, 1e300, "", "in standard deviations"))};
        i.stateful = true;
        i.fittable = true;
        return i;
    }
    void configure(const nlohmann::json& p) override {
        ControlChart::configure(p);
        k_ = p["k"];
        h_ = p["h"];
    }
    void reset() override { hi_ = lo_ = 0; }
    void process(const Buffer* const* in, Buffer* const* out) override {
        double score = 0;
        if (fitted_) {
            const double x = standardized(in);
            hi_ = std::max(0.0, hi_ + x - k_);
            lo_ = std::max(0.0, lo_ - x - k_);
            score = std::max(hi_, lo_);
        }
        out[0]->data[0] = score;
        out[1]->active = score > h_;
        out[1]->data[0] = score;
    }

private:
    double k_ = 0.5, h_ = 5, hi_ = 0, lo_ = 0;
};

}  // namespace

void register_detect(sdk::Registry& r) {
    r.add(Threshold::info(), &sdk::create<Threshold>);
    r.add(ZScore::info(), &sdk::create<ZScore>);
    r.add(Mahalanobis::info(), &sdk::create<Mahalanobis>);
    r.add(Limit::info(), &sdk::create<Limit>);
    r.add(Ewma::info(), &sdk::create<Ewma>);
    r.add(Cusum::info(), &sdk::create<Cusum>);
}

}  // namespace blocks
}  // namespace signallab
