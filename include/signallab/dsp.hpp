#pragma once

// DSP stages defined in docs/DSP_CONTRACT.md (contract v1).

#include <array>
#include <complex>
#include <cstddef>
#include <stdexcept>
#include <string>
#include <vector>

namespace signallab {
namespace dsp {

constexpr int kContractVersion = 1;
constexpr std::size_t kMinFrame = 64;
constexpr std::size_t kMaxFrame = 65536;
constexpr std::size_t kMaxFirTaps = 4096;
constexpr double kDominantTieRtol = 1e-12;

// Thrown for inputs the contract rejects (bad sizes, NaN/Inf, invalid fs).
class ContractError : public std::invalid_argument {
public:
    using std::invalid_argument::invalid_argument;
};

// Validates a frame: even length within limits, all samples finite.
void validate_frame(const std::vector<double>& x);

// Stage 1: causal FIR, zero initial state. Output length == x.size().
std::vector<double> fir_filter(const std::vector<double>& x, const std::vector<double>& b);

// Periodic (DFT-even) Hann window of length n.
std::vector<double> hann_periodic(std::size_t n);

// Stage 2: element-wise product.
std::vector<double> apply_window(const std::vector<double>& x, const std::vector<double>& w);

// Stage 3: one-sided unnormalized DFT, n/2 + 1 bins.
std::vector<std::complex<double>> rfft(const std::vector<double>& x);

// Stage 4: single-sided amplitude spectrum. frame_size is N; window_sum is sum(w).
std::vector<double> amplitude_spectrum(const std::vector<std::complex<double>>& spectrum,
                                       std::size_t frame_size, double window_sum);

// Frequency of each amplitude bin: k * fs / N.
std::vector<double> frequency_axis(std::size_t frame_size, double fs);

// Stage 5: fixed-order features.
constexpr std::size_t kFeatureCount = 7;
using FeatureVector = std::array<double, kFeatureCount>;
const std::array<const char*, kFeatureCount>& feature_names();

FeatureVector compute_features(const std::vector<double>& y,
                               const std::vector<double>& amplitude,
                               std::size_t frame_size, double fs);

// All stage outputs of one frame, kept for stage-by-stage comparison.
struct FrameResult {
    std::vector<double> fir;
    std::vector<double> windowed;
    std::vector<std::complex<double>> fft;
    std::vector<double> amplitude;
    FeatureVector features{};
};

FrameResult process_frame(const std::vector<double>& x, const std::vector<double>& fir_taps,
                          double fs);

}  // namespace dsp
}  // namespace signallab
