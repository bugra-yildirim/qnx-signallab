#include "signallab/plant/fan_model.hpp"

#include "signallab/util/rng.hpp"

#include <algorithm>
#include <cmath>

namespace signallab {
namespace plant {

namespace {
constexpr double kTwoPi = 6.283185307179586476925;
}

FanModel::FanModel(FanConfig cfg) : cfg_(cfg) { reset(); }

void FanModel::reset() {
    duty_ = std::clamp(cfg_.initial_duty, 0.0, 100.0);
    rpm_ = cfg_.max_rpm * duty_ / 100.0;  // start at steady state
    imbalance_ = cfg_.imbalance_g;
    bearing_ = cfg_.bearing_g;
    wear_rate_ = cfg_.wear_rate_g_per_s;
    wear_growth_ = cfg_.wear_growth_per_s;
    wear_ = 0;
    shaft_phase_ = revolutions_ = defect_phase_ = 0;
    impulse_age_s_ = 1e9;
    n_ = 0;
    tach_pulses_ = 0;
}

void FanModel::set_duty(double percent) { duty_ = std::clamp(percent, 0.0, 100.0); }
void FanModel::set_imbalance(double g) { imbalance_ = std::max(0.0, g); }
void FanModel::set_bearing(double g) { bearing_ = std::max(0.0, g); }
void FanModel::set_wear_rate(double g_per_s) { wear_rate_ = std::max(0.0, g_per_s); }
void FanModel::set_wear_growth(double per_s) { wear_growth_ = std::max(0.0, per_s); }

void FanModel::generate(float* out, std::size_t n) {
    const double dt = 1.0 / cfg_.fs;
    const double alpha = dt / cfg_.tau_s;
    const double decay_s = cfg_.decay_ms / 1000.0;
    const double lsb = 2.0 * cfg_.range_g / std::pow(2.0, cfg_.bits);

    for (std::size_t i = 0; i < n; ++i) {
        // Speed dynamics (first order)
        const double target = cfg_.max_rpm * duty_ / 100.0;
        rpm_ += alpha * (target - rpm_);
        const double fr = rpm_ / 60.0;  // shaft frequency, Hz

        // Shaft rotation and tach (2 pulses per revolution)
        shaft_phase_ += fr * dt;
        revolutions_ += fr * dt;
        shaft_phase_ -= std::floor(shaft_phase_);
        tach_pulses_ = static_cast<std::uint64_t>(std::floor(revolutions_ * 2.0));

        // Imbalance: 1x and 2x
        const double speed_ratio = rpm_ / cfg_.max_rpm;
        const double a1 = imbalance_ * speed_ratio * speed_ratio;
        double a = a1 * std::sin(kTwoPi * shaft_phase_) + 0.15 * a1 * std::sin(2.0 * kTwoPi * shaft_phase_ + 0.7);

        // Bearing outer-race defect: an impulse every 1/BPFO seconds
        wear_ += (wear_rate_ + wear_growth_ * wear_) * dt;
        const double defect = bearing_ + wear_;
        if (defect > 0 && fr > 0) {
            defect_phase_ += cfg_.bpfo_ratio * fr * dt;
            if (defect_phase_ >= 1.0) {
                defect_phase_ -= std::floor(defect_phase_);
                impulse_age_s_ = 0.0;
            }
        }
        if (impulse_age_s_ < 20.0 * decay_s) {
            a += defect * std::exp(-impulse_age_s_ / decay_s) * std::sin(kTwoPi * cfg_.resonance_hz * impulse_age_s_);
        }
        impulse_age_s_ += dt;

        // Sensor: noise, quantisation, range
        a += cfg_.noise_g * util::gaussian(cfg_.seed, n_);
        a = std::round(a / lsb) * lsb;
        a = std::clamp(a, -cfg_.range_g, cfg_.range_g);
        out[i] = static_cast<float>(a);
        ++n_;
    }
}

}  // namespace plant
}  // namespace signallab
