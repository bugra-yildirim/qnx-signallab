// Prognosis: remaining useful life.

#include "blocks_internal.hpp"

#include "signallab/dsp/linalg.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <vector>

namespace signallab {
namespace blocks {
namespace {

using namespace sdk;

// Remaining useful life from a health indicator (HI) that grows as the machine degrades,
// e.g. the bearing-defect amplitude of an envelope spectrum.
//
//   fit (healthy data)  baseline mean b and spread s of the HI
//   each step           the last `window_s` seconds of HI values above b + onset_sigma*s are
//                       the degradation; fitted by least squares as
//                         exponential: ln(HI - b) = a + r (t - t_mean)
//                         linear:         HI - b  = a + r (t - t_mean)
//                       The failure time is where the model reaches failure_threshold; RUL is
//                       that time minus now. The confidence band comes from the standard
//                       error of the slope r (normal quantile for `confidence`); a slope that
//                       may be zero gives an upper bound of `horizon_s`.
// Until the degradation has `min_points` points (or while it is not growing) RUL is
// `horizon_s`, which reads as "no end of life in sight". When the indicator stays back at the
// baseline for `min_points` frames (the part was replaced), the trend history is cleared.
// Outputs: rul_s, rul_low_s, rul_high_s, health (current HI), rate (r per second), and an
// event that is active while the lower bound is below `warn_s` (plan maintenance now).
class Rul : public Block {
public:
    static BlockInfo info() {
        BlockInfo i;
        i.id = "prognosis.rul";
        i.category = "Prognosis";
        i.title = "Remaining useful life";
        i.description = "Fits an exponential (or linear) degradation trend to a health indicator above its "
                        "healthy baseline and estimates the time until it reaches the failure threshold, "
                        "with a confidence band.";
        i.inputs = {{"in", PortType::Scalar, "health indicator (or a feature)", {PortType::Features}}};
        i.outputs = {{"out", PortType::Features, "rul_s, rul_low_s, rul_high_s, health, rate"},
                     {"due", PortType::Event, "active while the RUL lower bound is below the warning time"}};
        i.params = {text("feature", "Feature", "", "feature name when the input is a feature vector"),
                    number("failure_threshold", "Failure threshold", 1.0, -1e300, 1e300, "",
                           "health indicator value at end of life"),
                    choice("model", "Degradation model", {"exponential", "linear"}, "exponential"),
                    number("window_s", "Trend window", 120, 1, 1e7, "s"),
                    integer("min_points", "Minimum points", 8, 3, 100000),
                    number("onset_sigma", "Onset", 3, 0, 1000, "sigma",
                           "degradation starts this many baseline deviations above the baseline"),
                    number("confidence", "Confidence", 0.9, 0.5, 0.999),
                    tunable(number("horizon_s", "Horizon", 86400, 1, 1e9, "s", "RUL reported when no end is in sight")),
                    tunable(number("warn_s", "Warn below", 300, 0, 1e9, "s")),
                    choice("method", "Estimator", {"least_squares", "bayesian"}, "least_squares",
                           "least squares over the trend window, or a Bayesian degradation model over all "
                           "points since the onset, with a prior learned from run-to-failure data"),
                    number_list("prior", "Prior", {}, "",
                                "bayesian: a, b, var(a), cov(a,b), var(b), noise variance of the model "
                                "y = a + b (t - onset), y = ln(HI - baseline) (exponential) or HI - baseline; "
                                "empty = uninformative (Batch run: Learn RUL prior)")};
        i.stateful = true;
        i.fittable = true;
        return i;
    }

    void configure(const nlohmann::json& p) override {
        feature_ = p["feature"];
        threshold_ = p["failure_threshold"];
        exponential_ = p["model"] == "exponential";
        window_s_ = p["window_s"];
        min_points_ = static_cast<std::size_t>(p["min_points"].get<long long>());
        onset_ = p["onset_sigma"];
        z_ = dsp::normal_two_sided_z(p["confidence"].get<double>());
        horizon_ = p["horizon_s"];
        warn_ = p["warn_s"];
        learned_ = p.contains("learned") ? p["learned"] : nlohmann::json();
        bayes_ = p.value("method", std::string("least_squares")) == "bayesian";
        const auto prior = p.value("prior", std::vector<double>{});
        hasPrior_ = !prior.empty();
        if (hasPrior_) {
            if (prior.size() != 6) throw ConfigError("'prior' needs six numbers: a, b, var(a), cov(a,b), var(b), noise variance");
            const double det = prior[2] * prior[4] - prior[3] * prior[3];
            if (!(prior[2] > 0 && prior[4] > 0 && det > 0 && prior[5] > 0)) throw ConfigError("'prior' covariance must be positive definite");
            mu0_ = {prior[0], prior[1]};
            // inverse of the prior covariance
            s0inv_ = {prior[4] / det, -prior[3] / det, prior[2] / det};
            noise_ = prior[5];
        }
        // Deterministic stratified standard-normal pairs for the RUL distribution (no random
        // numbers: the same on Windows and QNX, no allocation per step).
        const double c = p["confidence"].get<double>();
        lowQ_ = (1.0 - c) / 2.0;
        for (int i = 0; i < 16; ++i) {
            const double pr = (i + 0.5) / 16.0;
            const double z = pr == 0.5 ? 0.0 : (pr > 0.5 ? 1 : -1) * dsp::normal_two_sided_z(std::fabs(2 * pr - 1));
            grid_[static_cast<std::size_t>(i)] = z;
        }
    }

    std::vector<Shape> prepare(const std::vector<Shape>& in) override {
        index_ = 0;
        if (in[0].type == PortType::Features) {
            if (feature_.empty()) {
                if (in[0].names.size() != 1) throw ConfigError("set 'feature': the input has several features");
            } else {
                const auto it = std::find(in[0].names.begin(), in[0].names.end(), feature_);
                if (it == in[0].names.end()) throw ConfigError("input has no feature '" + feature_ + "'");
                index_ = static_cast<std::size_t>(it - in[0].names.begin());
            }
        }
        step_hz_ = in[0].step_hz;
        if (!(step_hz_ > 0)) throw ConfigError("the input carries no time base (connect it to a frame-based chain)");
        capacity_ = static_cast<std::size_t>(std::ceil(window_s_ * step_hz_)) + 1;
        if (capacity_ > 1000000) throw ConfigError("trend window too long for this frame rate");
        t_.assign(capacity_, 0.0);
        h_.assign(capacity_, 0.0);
        fitted_ = false;
        if (!learned_.is_null()) {
            base_ = learned_.at("mean").get<double>();
            spread_ = learned_.at("std").get<double>();
            if (!(threshold_ > base_)) {
                throw ConfigError("failure threshold must be above the healthy baseline (" + std::to_string(base_) + ")");
            }
            fitted_ = true;
        }
        Shape f;
        f.type = PortType::Features;
        f.names = {"rul_s", "rul_low_s", "rul_high_s", "health", "rate"};
        f.size = f.names.size();
        Shape e;
        e.type = PortType::Event;
        e.size = 1;
        return {f, e};
    }

    bool ready(std::string* why) const override {
        if (!fitted_ && why) *why = "not fitted: learn the healthy baseline of the health indicator first (--fit N)";
        return fitted_;
    }

    void reset() override {
        steps_ = 0;
        head_ = 0;
        count_ = 0;
        healthy_run_ = 0;
        clearBayes();
    }

    void process(const Buffer* const* in, Buffer* const* out) override {
        const double hi = in[0]->data[index_];
        const double now = static_cast<double>(steps_++) / step_hz_;
        if (fitted_) {
            healthy_run_ = hi <= base_ + onset_ * spread_ ? healthy_run_ + 1 : 0;
            if (healthy_run_ >= min_points_) {  // back to healthy: the old trend no longer applies
                count_ = 0;
                clearBayes();
            }
            if (bayes_) {
                // the onset is the first of three consecutive points above the onset level, so a
                // single noisy point does not start a trend
                const bool above = hi > base_ + onset_ * spread_ && hi > base_;
                aboveRun_ = above ? aboveRun_ + 1 : 0;
                if (above && !onsetKnown_) {
                    pending_[static_cast<std::size_t>(std::min<std::size_t>(aboveRun_, 3) - 1)] = {now, model_y(hi - base_)};
                    if (aboveRun_ >= 3) {
                        onsetKnown_ = true;
                        tOn_ = pending_[0][0];
                        for (const auto& pt : pending_) addPoint(pt[0] - tOn_, pt[1]);
                    }
                } else if (above) {
                    addPoint(now - tOn_, model_y(hi - base_));
                }
            }
        }
        t_[head_] = now;
        h_[head_] = hi;
        head_ = (head_ + 1) % capacity_;
        count_ = std::min(count_ + 1, capacity_);

        double rul = horizon_, low = horizon_, high = horizon_, rate = 0.0;
        if (fitted_) {
            if (bayes_) estimateBayes(now, hi, rul, low, high, rate);
            else estimate(now, hi, rul, low, high, rate);
        }
        double* o = out[0]->data.data();
        o[0] = rul;
        o[1] = low;
        o[2] = high;
        o[3] = hi;
        o[4] = rate;
        out[1]->active = fitted_ && low < warn_;
        out[1]->data[0] = low;
    }

    void fit_begin() override {
        fit_sum_ = fit_sq_ = 0.0;
        fit_n_ = 0;
    }

    void fit_accumulate(const Buffer* const* in) override {
        // Welford's update (fit_sum_ = running mean, fit_sq_ = sum of squared deviations)
        const double v = in[0]->data[index_];
        ++fit_n_;
        const double d = v - fit_sum_;
        fit_sum_ += d / static_cast<double>(fit_n_);
        fit_sq_ += d * (v - fit_sum_);
    }

    nlohmann::json fit_end() override {
        if (fit_n_ < 2) throw ConfigError("prognosis.rul needs at least 2 frames to fit");
        const double n = static_cast<double>(fit_n_);
        const double m = fit_sum_;
        const double s = std::sqrt(std::max(0.0, fit_sq_) / (n - 1.0));
        return {{"mean", m}, {"std", s}, {"frames", fit_n_}};
    }

private:
    double model_y(double excess) const { return exponential_ ? std::log(excess) : excess; }

    void addPoint(double x, double y) {
        ++bn_;
        bsx_ += x;
        bsxx_ += x * x;
        bsy_ += y;
        bsxy_ += x * y;
        bsyy_ += y * y;
    }

    void clearBayes() {
        aboveRun_ = 0;
        onsetKnown_ = false;
        bn_ = 0;
        bsx_ = bsxx_ = bsy_ = bsxy_ = bsyy_ = 0;
    }

    // y = a + b x + e, x = t - onset, e ~ N(0, s2); prior (a, b) ~ N(mu0, S0) or flat.
    // Posterior precision P = S0^-1 + X'X / s2, mean = P^-1 (S0^-1 mu0 + X'y / s2).
    void estimateBayes(double now, double hi, double& rul, double& low, double& high, double& rate) {
        if (hi >= threshold_) {
            rul = low = high = 0.0;
            return;
        }
        if (bn_ < min_points_ || !onsetKnown_) return;
        const double n = static_cast<double>(bn_);
        // noise: from the prior, else the residual variance of the least-squares line
        double s2 = noise_;
        if (!hasPrior_) {
            const double sxxc = bsxx_ - bsx_ * bsx_ / n;
            if (!(sxxc > 0)) return;
            const double bLs = (bsxy_ - bsx_ * bsy_ / n) / sxxc;
            const double sse = std::max(0.0, (bsyy_ - bsy_ * bsy_ / n) - bLs * (bsxy_ - bsx_ * bsy_ / n));
            s2 = std::max(sse / std::max(1.0, n - 2.0), 1e-12);
        }
        double p00 = n / s2, p01 = bsx_ / s2, p11 = bsxx_ / s2;
        double r0 = bsy_ / s2, r1 = bsxy_ / s2;
        if (hasPrior_) {
            p00 += s0inv_[0];
            p01 += s0inv_[1];
            p11 += s0inv_[2];
            r0 += s0inv_[0] * mu0_[0] + s0inv_[1] * mu0_[1];
            r1 += s0inv_[1] * mu0_[0] + s0inv_[2] * mu0_[1];
        }
        const double det = p00 * p11 - p01 * p01;
        if (!(det > 0)) return;
        const double c00 = p11 / det, c01 = -p01 / det, c11 = p00 / det;  // posterior covariance
        const double a = c00 * r0 + c01 * r1, b = c01 * r0 + c11 * r1;
        // Cholesky of the covariance
        const double l00 = std::sqrt(c00), l10 = c01 / l00, l11 = std::sqrt(std::max(0.0, c11 - l10 * l10));
        const double yf = model_y(threshold_ - base_);
        std::size_t k = 0;
        for (double z1 : grid_) {
            for (double z2 : grid_) {
                const double aa = a + l00 * z1, bb = b + l10 * z1 + l11 * z2;
                double rem = horizon_;
                if (bb > 0) rem = std::clamp(tOn_ + (yf - aa) / bb - now, 0.0, horizon_);
                rems_[k++] = rem;
            }
        }
        std::sort(rems_.begin(), rems_.end());
        auto q = [&](double pr) {
            const double pos = pr * static_cast<double>(rems_.size() - 1);
            const auto i = static_cast<std::size_t>(pos);
            const double f = pos - static_cast<double>(i);
            return i + 1 < rems_.size() ? rems_[i] * (1 - f) + rems_[i + 1] * f : rems_[i];
        };
        rul = q(0.5);
        low = q(lowQ_);
        high = q(1.0 - lowQ_);
        rate = b;
    }

    void estimate(double now, double hi, double& rul, double& low, double& high, double& rate) const {
        const double onset = base_ + onset_ * spread_;
        if (hi >= threshold_) {
            rul = low = high = 0.0;
            return;
        }
        // Least squares on the points above the onset, inside the window.
        double st = 0, sy = 0;
        std::size_t n = 0;
        for (std::size_t k = 0; k < count_; ++k) {
            const std::size_t i = (head_ + capacity_ - 1 - k) % capacity_;
            if (now - t_[i] > window_s_) break;
            if (h_[i] <= onset || h_[i] <= base_) continue;
            st += t_[i];
            sy += model_y(h_[i] - base_);
            ++n;
        }
        if (n < min_points_) return;
        const double tm = st / static_cast<double>(n), ym = sy / static_cast<double>(n);
        double sxx = 0, sxy = 0;
        for (std::size_t k = 0; k < count_; ++k) {
            const std::size_t i = (head_ + capacity_ - 1 - k) % capacity_;
            if (now - t_[i] > window_s_) break;
            if (h_[i] <= onset || h_[i] <= base_) continue;
            const double x = t_[i] - tm;
            sxx += x * x;
            sxy += x * (model_y(h_[i] - base_) - ym);
        }
        if (!(sxx > 0)) return;
        const double r = sxy / sxx;
        double sse = 0;
        for (std::size_t k = 0; k < count_; ++k) {
            const std::size_t i = (head_ + capacity_ - 1 - k) % capacity_;
            if (now - t_[i] > window_s_) break;
            if (h_[i] <= onset || h_[i] <= base_) continue;
            const double e = model_y(h_[i] - base_) - ym - r * (t_[i] - tm);
            sse += e * e;
        }
        const double se = std::sqrt(sse / static_cast<double>(n - 2) / sxx);
        rate = r;
        const double yf = model_y(threshold_ - base_);
        // Remaining time for slope s: when the trend line through (tm, ym) reaches yf.
        auto remaining = [&](double s) {
            if (!(s > 0)) return horizon_;
            return std::clamp(tm + (yf - ym) / s - now, 0.0, horizon_);
        };
        rul = remaining(r);
        low = remaining(r + z_ * se);
        high = remaining(r - z_ * se);
    }

    std::string feature_;
    std::size_t index_ = 0;
    double threshold_ = 1, window_s_ = 120, onset_ = 3, z_ = 1.645, horizon_ = 86400, warn_ = 300;
    bool exponential_ = true;
    std::size_t min_points_ = 8;
    nlohmann::json learned_;
    bool fitted_ = false;
    double base_ = 0, spread_ = 0, step_hz_ = 0;
    std::vector<double> t_, h_;
    std::size_t capacity_ = 1, head_ = 0, count_ = 0, healthy_run_ = 0;
    std::uint64_t steps_ = 0;
    double fit_sum_ = 0, fit_sq_ = 0;
    // Bayesian estimator
    bool bayes_ = false, hasPrior_ = false, onsetKnown_ = false;
    std::array<double, 2> mu0_{};
    std::array<double, 3> s0inv_{};  // S0^-1: [00, 01, 11]
    double noise_ = 0, tOn_ = 0, lowQ_ = 0.05;
    std::size_t bn_ = 0, aboveRun_ = 0;
    std::array<std::array<double, 2>, 3> pending_{};  // (t, y) of the first points above the onset level
    double bsx_ = 0, bsxx_ = 0, bsy_ = 0, bsxy_ = 0, bsyy_ = 0;
    std::array<double, 16> grid_{};
    std::array<double, 256> rems_{};
    long long fit_n_ = 0;
};

}  // namespace

void register_prognosis(sdk::Registry& r) { r.add(Rul::info(), &sdk::create<Rul>); }

}  // namespace blocks
}  // namespace signallab
