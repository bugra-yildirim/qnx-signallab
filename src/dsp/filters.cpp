#include "signallab/dsp/filters.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace signallab {
namespace dsp {
namespace {

constexpr double kPi = 3.14159265358979323846;
using cd = std::complex<double>;

void check_cutoff(double f, double fs, const char* what) {
    if (!(fs > 0.0) || !std::isfinite(fs)) throw std::invalid_argument("sample rate must be positive");
    if (!(f > 0.0) || !(f < fs / 2.0)) {
        throw std::invalid_argument(std::string(what) + " must be between 0 and fs/2 (" +
                                    std::to_string(fs / 2.0) + " Hz)");
    }
}

double prewarp(double f, double fs) { return 2.0 * fs * std::tan(kPi * f / fs); }

cd bilinear(cd s, double fs) { return (2.0 * fs + s) / (2.0 * fs - s); }

}  // namespace

BandKind band_kind_from_string(const std::string& s) {
    if (s == "lowpass") return BandKind::Lowpass;
    if (s == "highpass") return BandKind::Highpass;
    if (s == "bandpass") return BandKind::Bandpass;
    throw std::invalid_argument("filter kind must be lowpass, highpass or bandpass");
}

std::vector<Biquad> butterworth(BandKind kind, int order, double f_low_hz, double f_high_hz, double fs) {
    if (order < 1 || order > 8) throw std::invalid_argument("Butterworth order must be 1..8");
    check_cutoff(f_low_hz, fs, "cut-off");
    if (kind == BandKind::Bandpass) {
        check_cutoff(f_high_hz, fs, "upper cut-off");
        if (!(f_low_hz < f_high_hz)) throw std::invalid_argument("lower cut-off must be below upper cut-off");
    }

    // Analog prototype poles (unit cut-off), as scipy.signal.buttap:
    // p = -exp(j*pi*m/(2N)), m = -N+1, -N+3, ..., N-1
    std::vector<cd> proto;
    for (int m = -order + 1; m <= order - 1; m += 2) {
        proto.push_back(-std::exp(cd(0.0, kPi * m / (2.0 * order))));
    }

    std::vector<cd> analog_poles;
    double ref_hz = 0.0;  // where the passband gain is normalised to 1
    if (kind == BandKind::Lowpass) {
        const double wc = prewarp(f_low_hz, fs);
        for (auto p : proto) analog_poles.push_back(wc * p);
        ref_hz = 0.0;
    } else if (kind == BandKind::Highpass) {
        const double wc = prewarp(f_low_hz, fs);
        for (auto p : proto) analog_poles.push_back(wc / p);
        ref_hz = fs / 2.0;
    } else {
        const double w1 = prewarp(f_low_hz, fs);
        const double w2 = prewarp(f_high_hz, fs);
        const double w0 = std::sqrt(w1 * w2);
        const double bw = w2 - w1;
        for (auto p : proto) {
            const cd half = p * bw / 2.0;
            const cd disc = std::sqrt(half * half - w0 * w0);
            analog_poles.push_back(half + disc);
            analog_poles.push_back(half - disc);
        }
        // Digital frequency that the analog centre w0 maps to.
        ref_hz = std::atan(w0 / (2.0 * fs)) * fs / kPi;
    }

    std::vector<cd> poles;
    for (auto s : analog_poles) poles.push_back(bilinear(s, fs));

    // Split into conjugate pairs (keep the positive-imaginary member) and real poles.
    std::vector<cd> complex_poles;
    std::vector<double> real_poles;
    for (auto p : poles) {
        const double tol = 1e-10 * std::max(1.0, std::abs(p));
        if (std::fabs(p.imag()) <= tol) {
            real_poles.push_back(p.real());
        } else if (p.imag() > 0.0) {
            complex_poles.push_back(p);
        }
    }
    std::sort(real_poles.begin(), real_poles.end());

    // Numerator of one section: zeros at z=-1 (lowpass), z=+1 (highpass), one of each (bandpass).
    auto numerator = [kind](bool second_order, Biquad& q) {
        if (kind == BandKind::Lowpass) {
            if (second_order) { q.b0 = 1; q.b1 = 2; q.b2 = 1; } else { q.b0 = 1; q.b1 = 1; q.b2 = 0; }
        } else if (kind == BandKind::Highpass) {
            if (second_order) { q.b0 = 1; q.b1 = -2; q.b2 = 1; } else { q.b0 = 1; q.b1 = -1; q.b2 = 0; }
        } else {
            q.b0 = 1; q.b1 = 0; q.b2 = -1;
        }
    };

    struct Section {
        Biquad q;
        double radius;
    };
    std::vector<Section> sections;
    for (auto p : complex_poles) {
        Section s;
        s.q.a1 = -2.0 * p.real();
        s.q.a2 = std::norm(p);
        numerator(true, s.q);
        s.radius = std::abs(p);
        sections.push_back(s);
    }
    std::size_t i = 0;
    for (; i + 1 < real_poles.size(); i += 2) {
        Section s;
        s.q.a1 = -(real_poles[i] + real_poles[i + 1]);
        s.q.a2 = real_poles[i] * real_poles[i + 1];
        numerator(true, s.q);
        s.radius = std::max(std::fabs(real_poles[i]), std::fabs(real_poles[i + 1]));
        sections.push_back(s);
    }
    if (i < real_poles.size()) {
        if (kind == BandKind::Bandpass) throw std::logic_error("bandpass design produced an odd real pole");
        Section s;
        s.q.a1 = -real_poles[i];
        s.q.a2 = 0.0;
        numerator(false, s.q);
        s.radius = std::fabs(real_poles[i]);
        sections.push_back(s);
    }

    // Poles farthest from the unit circle first (better numerical behaviour).
    std::stable_sort(sections.begin(), sections.end(),
                     [](const Section& a, const Section& b) { return a.radius < b.radius; });

    std::vector<Biquad> sos;
    for (const auto& s : sections) sos.push_back(s.q);

    // Normalise the passband gain to exactly 1 at the reference frequency.
    const double g = std::abs(sos_response(sos, ref_hz, fs));
    sos.front().b0 /= g;
    sos.front().b1 /= g;
    sos.front().b2 /= g;
    return sos;
}

std::complex<double> sos_response(const std::vector<Biquad>& sos, double f_hz, double fs) {
    const cd zi = std::exp(cd(0.0, -2.0 * kPi * f_hz / fs));  // z^-1
    const cd zi2 = zi * zi;
    cd h(1.0, 0.0);
    for (const auto& q : sos) {
        h *= (q.b0 + q.b1 * zi + q.b2 * zi2) / (1.0 + q.a1 * zi + q.a2 * zi2);
    }
    return h;
}

void SosFilter::design(std::vector<Biquad> sections) {
    sos_ = std::move(sections);
    z1_.assign(sos_.size(), 0.0);
    z2_.assign(sos_.size(), 0.0);
}

void SosFilter::reset() {
    std::fill(z1_.begin(), z1_.end(), 0.0);
    std::fill(z2_.begin(), z2_.end(), 0.0);
}

void SosFilter::process(const double* x, double* y, std::size_t n) {
    for (std::size_t k = 0; k < n; ++k) {
        double v = x[k];
        for (std::size_t s = 0; s < sos_.size(); ++s) {
            const Biquad& q = sos_[s];
            const double out = q.b0 * v + z1_[s];
            z1_[s] = q.b1 * v - q.a1 * out + z2_[s];
            z2_[s] = q.b2 * v - q.a2 * out;
            v = out;
        }
        y[k] = v;
    }
}

std::vector<double> fir_window_design(BandKind kind, int taps, double f_low_hz, double f_high_hz, double fs) {
    if (taps < 3 || taps > 4096) throw std::invalid_argument("FIR taps must be 3..4096");
    check_cutoff(f_low_hz, fs, "cut-off");
    if (kind == BandKind::Highpass && taps % 2 == 0) {
        throw std::invalid_argument("a highpass FIR needs an odd number of taps");
    }
    if (kind == BandKind::Bandpass) {
        check_cutoff(f_high_hz, fs, "upper cut-off");
        if (!(f_low_hz < f_high_hz)) throw std::invalid_argument("lower cut-off must be below upper cut-off");
    }
    const double nyq = fs / 2.0;
    double left = 0.0, right = 0.0, scale_freq = 0.0;  // normalised to Nyquist
    if (kind == BandKind::Lowpass) {
        left = 0.0; right = f_low_hz / nyq; scale_freq = 0.0;
    } else if (kind == BandKind::Highpass) {
        left = f_low_hz / nyq; right = 1.0; scale_freq = 1.0;
    } else {
        left = f_low_hz / nyq; right = f_high_hz / nyq; scale_freq = 0.5 * (left + right);
    }

    auto sinc = [](double x) { return x == 0.0 ? 1.0 : std::sin(kPi * x) / (kPi * x); };
    const double alpha = 0.5 * (taps - 1);
    std::vector<double> h(static_cast<std::size_t>(taps));
    for (int n = 0; n < taps; ++n) {
        const double m = n - alpha;
        double v = right * sinc(right * m) - left * sinc(left * m);
        const double w = 0.54 - 0.46 * std::cos(2.0 * kPi * n / (taps - 1));  // symmetric Hamming
        h[static_cast<std::size_t>(n)] = v * w;
    }
    double s = 0.0;
    for (int n = 0; n < taps; ++n) {
        s += h[static_cast<std::size_t>(n)] * std::cos(kPi * (n - alpha) * scale_freq);
    }
    for (auto& v : h) v /= s;
    return h;
}

void FirFilter::design(std::vector<double> taps, std::size_t max_block) {
    if (taps.empty()) throw std::invalid_argument("FIR needs at least one tap");
    h_ = std::move(taps);
    work_.assign(h_.size() - 1 + max_block, 0.0);
    ols_ = h_.size() >= kFftFirTaps && max_block > 0;
    if (ols_) {
        // circular convolution of length nfft_ is linear for the outputs we keep when
        // nfft_ >= (taps - 1) + block
        nfft_ = 1;
        while (nfft_ < work_.size()) nfft_ <<= 1;
        fft_.plan(nfft_);
        seg_.assign(nfft_, 0.0);
        std::copy(h_.begin(), h_.end(), seg_.begin());
        H_.assign(nfft_ / 2 + 1, {0.0, 0.0});
        X_.assign(nfft_ / 2 + 1, {0.0, 0.0});
        fft_.forward(seg_.data(), H_.data());
    }
}

void FirFilter::reset() { std::fill(work_.begin(), work_.end(), 0.0); }

void FirFilter::process(const double* x, double* y, std::size_t n) {
    const std::size_t m = h_.size();
    const std::size_t hist = m - 1;
    if (hist + n > work_.size()) throw std::invalid_argument("FIR block larger than prepared");
    std::copy(x, x + n, work_.begin() + static_cast<std::ptrdiff_t>(hist));
    if (ols_) {
        // overlap-save: y = last n samples of IFFT(FFT([history, x, 0...]) * H)
        std::copy(work_.begin(), work_.begin() + static_cast<std::ptrdiff_t>(hist + n), seg_.begin());
        std::fill(seg_.begin() + static_cast<std::ptrdiff_t>(hist + n), seg_.end(), 0.0);
        fft_.forward(seg_.data(), X_.data());
        for (std::size_t k = 0; k < X_.size(); ++k) X_[k] *= H_[k];
        fft_.inverse(X_.data(), seg_.data(), 1.0 / static_cast<double>(nfft_));
        std::copy(seg_.begin() + static_cast<std::ptrdiff_t>(hist), seg_.begin() + static_cast<std::ptrdiff_t>(hist + n), y);
    } else {
    for (std::size_t i = 0; i < n; ++i) {
        // work_[hist + i - k] is x[i - k] (history for negative indices)
        double acc = 0.0;
        const double* xp = work_.data() + hist + i;
        for (std::size_t k = 0; k < m; ++k) acc += h_[k] * xp[-static_cast<std::ptrdiff_t>(k)];
        y[i] = acc;
    }
    }
    // Keep the last hist inputs for the next block.
    if (hist > 0) {
        std::copy(work_.begin() + static_cast<std::ptrdiff_t>(n),
                  work_.begin() + static_cast<std::ptrdiff_t>(n + hist), work_.begin());
    }
}

}  // namespace dsp
}  // namespace signallab
