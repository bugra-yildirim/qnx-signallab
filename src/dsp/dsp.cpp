#include "signallab/dsp.hpp"

#include <algorithm>
#include <cmath>
#include <string>

#include "pocketfft_hdronly.h"

namespace signallab {
namespace dsp {
namespace {

constexpr double kPi = 3.14159265358979323846;

bool all_finite(const std::vector<double>& v) {
    return std::all_of(v.begin(), v.end(), [](double d) { return std::isfinite(d); });
}

}  // namespace

void validate_frame(const std::vector<double>& x) {
    const std::size_t n = x.size();
    if (n < kMinFrame || n > kMaxFrame || (n % 2) != 0) {
        throw ContractError("frame size must be even and in [" + std::to_string(kMinFrame) + ", " +
                            std::to_string(kMaxFrame) + "], got " + std::to_string(n));
    }
    if (!all_finite(x)) {
        throw ContractError("frame contains NaN or Inf");
    }
}

std::vector<double> fir_filter(const std::vector<double>& x, const std::vector<double>& b) {
    if (b.empty() || b.size() > kMaxFirTaps) {
        throw ContractError("FIR must have 1.." + std::to_string(kMaxFirTaps) + " taps, got " +
                            std::to_string(b.size()));
    }
    if (!all_finite(b)) {
        throw ContractError("FIR coefficients contain NaN or Inf");
    }
    const std::size_t n = x.size();
    const std::size_t m = b.size();
    std::vector<double> y(n, 0.0);
    for (std::size_t i = 0; i < n; ++i) {
        const std::size_t kmax = std::min(m - 1, i);
        double acc = 0.0;
        for (std::size_t k = 0; k <= kmax; ++k) {
            acc += b[k] * x[i - k];
        }
        y[i] = acc;
    }
    return y;
}

std::vector<double> hann_periodic(std::size_t n) {
    std::vector<double> w(n);
    const double nd = static_cast<double>(n);
    for (std::size_t i = 0; i < n; ++i) {
        w[i] = 0.5 - 0.5 * std::cos(2.0 * kPi * static_cast<double>(i) / nd);
    }
    return w;
}

std::vector<double> apply_window(const std::vector<double>& x, const std::vector<double>& w) {
    if (x.size() != w.size()) {
        throw ContractError("window length does not match frame length");
    }
    std::vector<double> v(x.size());
    for (std::size_t i = 0; i < x.size(); ++i) {
        v[i] = x[i] * w[i];
    }
    return v;
}

std::vector<std::complex<double>> rfft(const std::vector<double>& x) {
    const std::size_t n = x.size();
    std::vector<std::complex<double>> out(n / 2 + 1);
    const pocketfft::shape_t shape{n};
    const pocketfft::stride_t stride_in{static_cast<std::ptrdiff_t>(sizeof(double))};
    const pocketfft::stride_t stride_out{static_cast<std::ptrdiff_t>(sizeof(std::complex<double>))};
    const pocketfft::shape_t axes{0};
    pocketfft::r2c(shape, stride_in, stride_out, axes, pocketfft::FORWARD, x.data(), out.data(),
                   1.0);
    return out;
}

std::vector<double> amplitude_spectrum(const std::vector<std::complex<double>>& spectrum,
                                       std::size_t frame_size, double window_sum) {
    if (spectrum.size() != frame_size / 2 + 1) {
        throw ContractError("spectrum length does not match frame size");
    }
    if (!(window_sum > 0.0)) {
        throw ContractError("window sum must be positive");
    }
    std::vector<double> a(spectrum.size());
    const std::size_t nyquist = frame_size / 2;
    for (std::size_t k = 0; k < spectrum.size(); ++k) {
        const double c = (k == 0 || k == nyquist) ? 1.0 : 2.0;
        a[k] = c * std::abs(spectrum[k]) / window_sum;
    }
    return a;
}

std::vector<double> frequency_axis(std::size_t frame_size, double fs) {
    std::vector<double> f(frame_size / 2 + 1);
    for (std::size_t k = 0; k < f.size(); ++k) {
        f[k] = static_cast<double>(k) * fs / static_cast<double>(frame_size);
    }
    return f;
}

const std::array<const char*, kFeatureCount>& feature_names() {
    static const std::array<const char*, kFeatureCount> names = {
        "mean", "rms", "std", "abs_peak", "crest_factor", "kurtosis", "dominant_frequency_hz"};
    return names;
}

FeatureVector compute_features(const std::vector<double>& y, const std::vector<double>& amplitude,
                               std::size_t frame_size, double fs) {
    if (y.size() != frame_size || amplitude.size() != frame_size / 2 + 1) {
        throw ContractError("feature inputs do not match frame size");
    }
    const double n = static_cast<double>(frame_size);

    double sum = 0.0;
    double sum_sq = 0.0;
    double peak = 0.0;
    for (double v : y) {
        sum += v;
        sum_sq += v * v;
        peak = std::max(peak, std::fabs(v));
    }
    const double mean = sum / n;
    const double rms = std::sqrt(sum_sq / n);

    double m2 = 0.0;
    double m4 = 0.0;
    for (double v : y) {
        const double d = v - mean;
        const double d2 = d * d;
        m2 += d2;
        m4 += d2 * d2;
    }
    m2 /= n;
    m4 /= n;

    const double std_dev = std::sqrt(m2);
    const double crest = (rms == 0.0) ? 0.0 : peak / rms;
    const double kurtosis = (m2 == 0.0) ? 0.0 : m4 / (m2 * m2) - 3.0;

    // Smallest k >= 1 whose amplitude is within a relative 1e-12 of the maximum
    // (contract: exact ties occur, e.g. a windowed Nyquist tone).
    double a_max = 0.0;
    for (std::size_t k = 1; k < amplitude.size(); ++k) a_max = std::max(a_max, amplitude[k]);
    double dominant = 0.0;
    if (a_max > 0.0) {
        const double threshold = (1.0 - kDominantTieRtol) * a_max;
        for (std::size_t k = 1; k < amplitude.size(); ++k) {
            if (amplitude[k] >= threshold) {
                dominant = static_cast<double>(k) * fs / n;
                break;
            }
        }
    }

    return {mean, rms, std_dev, peak, crest, kurtosis, dominant};
}

FrameResult process_frame(const std::vector<double>& x, const std::vector<double>& fir_taps,
                          double fs) {
    validate_frame(x);
    if (!(fs > 0.0) || !std::isfinite(fs)) {
        throw ContractError("sample rate must be positive and finite");
    }
    FrameResult r;
    const std::size_t n = x.size();
    r.fir = fir_filter(x, fir_taps);
    const std::vector<double> w = hann_periodic(n);
    r.windowed = apply_window(r.fir, w);
    r.fft = rfft(r.windowed);
    double wsum = 0.0;
    for (double v : w) wsum += v;
    r.amplitude = amplitude_spectrum(r.fft, n, wsum);
    r.features = compute_features(r.fir, r.amplitude, n, fs);
    return r;
}

}  // namespace dsp
}  // namespace signallab
