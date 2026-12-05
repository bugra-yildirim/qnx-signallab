#pragma once

// Simulated fan with an accelerometer on its housing. Platform-independent; used by
// the QNX virtual board (signallab-vboard) and by the in-process simulator on Windows.
//
// Physics (deliberately simple, all parameters explicit):
//   speed:      tau * d(rpm)/dt = max_rpm * duty/100 - rpm
//   imbalance:  1x tone, amplitude imbalance_g * (rpm/max_rpm)^2   (centrifugal force ~ w^2)
//               plus a 2x harmonic at 15 % of the 1x amplitude
//   bearing:    outer-race defect impulses at BPFO = bpfo_ratio * shaft frequency, each a
//               decaying burst at the structural resonance; strength bearing_g + wear
//   wear:       d(wear)/dt = wear_rate_g_per_s + wear_growth_per_s * wear: linear growth,
//               or exponential once growth is set (remaining-useful-life scenario)
//   sensor:     ADXL345-like: +-range_g, `bits` resolution, white noise noise_g

#include <cstddef>
#include <cstdint>

namespace signallab {
namespace plant {

struct FanConfig {
    double fs = 3200.0;            // sensor sample rate, Hz
    double max_rpm = 3000.0;
    double tau_s = 0.8;            // speed time constant
    double imbalance_g = 0.05;     // residual imbalance of a healthy fan, at max speed
    double bearing_g = 0.0;        // bearing defect strength (impulse peak, g)
    double wear_rate_g_per_s = 0;  // bearing defect growth
    double wear_growth_per_s = 0;  // relative growth of the wear (exponential degradation)
    double bpfo_ratio = 3.52;      // outer-race defect frequency / shaft frequency
    double resonance_hz = 1200.0;
    double decay_ms = 2.0;
    double noise_g = 0.02;
    double range_g = 16.0;
    int bits = 13;
    std::uint64_t seed = 1;
    double initial_duty = 0.0;     // %
};

class FanModel {
public:
    explicit FanModel(FanConfig cfg = {});

    void reset();

    void set_duty(double percent);  // 0..100
    void set_imbalance(double g);
    void set_bearing(double g);
    void set_wear_rate(double g_per_s);
    void set_wear_growth(double per_s);

    // Produce the next n sensor samples (g); advances simulated time by n / fs.
    void generate(float* out, std::size_t n);

    const FanConfig& config() const { return cfg_; }
    double duty() const { return duty_; }
    double rpm() const { return rpm_; }
    double imbalance() const { return imbalance_; }
    double bearing() const { return bearing_; }
    double wear() const { return wear_; }
    double wear_rate() const { return wear_rate_; }
    double wear_growth() const { return wear_growth_; }
    double time_s() const { return static_cast<double>(n_) / cfg_.fs; }
    std::uint64_t samples() const { return n_; }
    std::uint64_t tach_pulses() const { return tach_pulses_; }  // 2 per revolution
    bool tach_level() const { return (tach_pulses_ & 1u) != 0; }

private:
    FanConfig cfg_;
    double duty_ = 0, rpm_ = 0, imbalance_ = 0, bearing_ = 0, wear_ = 0, wear_rate_ = 0, wear_growth_ = 0;
    double shaft_phase_ = 0;     // revolutions (fractional part used)
    double revolutions_ = 0;     // total
    double defect_phase_ = 0;    // BPFO cycles (fractional)
    double impulse_age_s_ = 1e9; // time since the last defect impulse
    std::uint64_t n_ = 0;
    std::uint64_t tach_pulses_ = 0;
};

}  // namespace plant
}  // namespace signallab
