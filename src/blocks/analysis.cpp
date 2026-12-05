// Spectrum analysis.

#include "blocks_internal.hpp"

#include "signallab/dsp.hpp"
#include "signallab/dsp/fft.hpp"
#include "signallab/dsp/filters.hpp"

#include <cmath>
#include <complex>
#include <stdexcept>
#include <vector>

namespace signallab {
namespace blocks {
namespace {

using namespace sdk;
constexpr double kPi = 3.14159265358979323846;

// Single-sided amplitude spectrum of each frame (DSP contract v1, stages 2-4):
// a bin-centred sine of amplitude a reads a.
class Spectrum : public Block {
public:
    static BlockInfo info() {
        BlockInfo i;
        i.id = "analysis.spectrum";
        i.category = "Analysis";
        i.title = "Amplitude spectrum";
        i.description = "Windowed FFT of each frame as a single-sided amplitude spectrum. "
                        "A sine of amplitude a at a bin centre reads a. Optionally averaged over frames "
                        "(exponential, on power) for a steadier spectrum.";
        i.inputs = {{"in", PortType::Frame, "time samples (even frame size)"}};
        i.outputs = {{"out", PortType::Spectrum, "amplitude per bin, bin k at k*fs/N Hz"}};
        i.params = {choice("window", "Window", {"hann", "rectangular"}, "hann"),
                    number("average_frames", "Averaging", 1, 1, 1000, "frames",
                           "exponential average of the power over about this many frames; 1 = none")};
        i.stateful = true;
        return i;
    }

    void configure(const nlohmann::json& p) override {
        hann_ = p["window"] == "hann";
        alpha_ = 1.0 / p.value("average_frames", 1.0);
    }

    void reset() override { first_ = true; }

    std::vector<Shape> prepare(const std::vector<Shape>& in) override {
        n_ = in[0].size;
        if (n_ < 16 || n_ % 2 != 0) throw ConfigError("frame size must be even and at least 16");
        window_.assign(n_, 1.0);
        if (hann_) window_ = dsp::hann_periodic(n_);
        window_sum_ = 0.0;
        double window_sq = 0.0;
        for (double w : window_) {
            window_sum_ += w;
            window_sq += w * w;
        }
        windowed_.assign(n_, 0.0);
        bins_.assign(n_ / 2 + 1, {0.0, 0.0});
        power_.assign(n_ / 2 + 1, 0.0);
        fft_.plan(n_);
        first_ = true;
        Shape s;
        s.type = PortType::Spectrum;
        s.size = n_ / 2 + 1;
        s.rate = in[0].rate / static_cast<double>(n_);
        s.enbw_bins = static_cast<double>(n_) * window_sq / (window_sum_ * window_sum_);  // Hann: 1.5
        return {s};
    }

    void process(const Buffer* const* in, Buffer* const* out) override {
        const double* x = in[0]->data.data();
        for (std::size_t i = 0; i < n_; ++i) windowed_[i] = x[i] * window_[i];
        fft_.forward(windowed_.data(), bins_.data());  // planned in prepare(): no allocation
        double* a = out[0]->data.data();
        const std::size_t nyq = n_ / 2;
        for (std::size_t k = 0; k <= nyq; ++k) {
            const double c = (k == 0 || k == nyq) ? 1.0 : 2.0;
            a[k] = c * std::abs(bins_[k]) / window_sum_;
        }
        if (alpha_ < 1.0) {
            for (std::size_t k = 0; k <= nyq; ++k) {
                const double p = a[k] * a[k];
                power_[k] = first_ ? p : power_[k] + alpha_ * (p - power_[k]);
                a[k] = std::sqrt(power_[k]);
            }
            first_ = false;
        }
    }

private:
    bool hann_ = true, first_ = true;
    double alpha_ = 1.0;
    std::size_t n_ = 0;
    double window_sum_ = 1.0;
    std::vector<double> window_, windowed_, power_;
    std::vector<std::complex<double>> bins_;
    dsp::RealFft fft_;
};

// Envelope analysis for rolling-element bearings. A bearing defect produces a short burst
// at a structural resonance every time a ball passes it; the bursts are invisible in the
// low-frequency spectrum but their envelope repeats at the defect frequency (e.g. BPFO).
//   1. Butterworth band-pass around the resonance (streaming, state kept between frames)
//   2. envelope = |analytic signal| = sqrt(x^2 + H{x}^2), the Hilbert transform H{x} by a real
//      FFT pair (two real transforms instead of two complex ones)
//   3. amplitude spectrum of the envelope (mean removed, window as for analysis.spectrum)
// Outputs the envelope spectrum (same bins as analysis.spectrum) and the envelope itself.
class Envelope : public Block {
public:
    static BlockInfo info() {
        BlockInfo i;
        i.id = "analysis.envelope";
        i.category = "Analysis";
        i.title = "Envelope spectrum";
        i.description = "Band-pass around a structural resonance, envelope by Hilbert transform, then the "
                        "amplitude spectrum of the envelope. Bearing defects show up at their defect "
                        "frequency (e.g. BPFO = 3.52 x shaft speed in the simulated fan).";
        i.inputs = {{"in", PortType::Frame, "time samples (even frame size)"}};
        i.outputs = {{"spectrum", PortType::Spectrum, "envelope amplitude per bin, bin k at k*fs/N Hz"},
                     {"envelope", PortType::Frame, "envelope of the band-passed signal"}};
        i.params = {number("band_low_hz", "Band low edge", 800, 1, 1e6, "Hz"),
                    number("band_high_hz", "Band high edge", 1500, 1, 1e6, "Hz"),
                    integer("order", "Band-pass order", 4, 1, 8),
                    choice("window", "Window", {"hann", "rectangular"}, "hann")};
        i.stateful = true;
        return i;
    }

    void configure(const nlohmann::json& p) override {
        lo_ = p["band_low_hz"];
        hi_ = p["band_high_hz"];
        order_ = static_cast<int>(p["order"].get<long long>());
        hann_ = p["window"] == "hann";
        if (!(lo_ < hi_)) throw ConfigError("band low edge must be below the high edge");
    }

    std::vector<Shape> prepare(const std::vector<Shape>& in) override {
        n_ = in[0].size;
        const double fs = in[0].rate;
        if (n_ < 16 || n_ % 2 != 0) throw ConfigError("frame size must be even and at least 16");
        if (!(hi_ < fs / 2)) throw ConfigError("band high edge must be below Nyquist (" + std::to_string(fs / 2) + " Hz)");
        try {
            filter_.design(dsp::butterworth(dsp::BandKind::Bandpass, order_, lo_, hi_, fs));
        } catch (const std::invalid_argument& e) {
            throw ConfigError(e.what());
        }
        window_.assign(n_, 1.0);
        if (hann_) window_ = dsp::hann_periodic(n_);
        window_sum_ = 0.0;
        double window_sq = 0.0;
        for (double w : window_) {
            window_sum_ += w;
            window_sq += w * w;
        }
        band_.assign(n_, 0.0);
        hilbert_.assign(n_, 0.0);
        windowed_.assign(n_, 0.0);
        bins_.assign(n_ / 2 + 1, {0.0, 0.0});
        fft_.plan(n_);
        Shape spec;
        spec.type = PortType::Spectrum;
        spec.size = n_ / 2 + 1;
        spec.rate = fs / static_cast<double>(n_);
        spec.enbw_bins = static_cast<double>(n_) * window_sq / (window_sum_ * window_sum_);
        Shape env;
        env.type = PortType::Frame;
        env.size = n_;
        env.rate = fs;
        return {spec, env};
    }

    void reset() override { filter_.reset(); }

    void process(const Buffer* const* in, Buffer* const* out) override {
        filter_.process(in[0]->data.data(), band_.data(), n_);
        // Hilbert transform: H{x} has the spectrum -j X[k] for 0 < k < N/2, 0 at DC and Nyquist.
        const std::size_t half = n_ / 2;
        fft_.forward(band_.data(), bins_.data());
        bins_[0] = {0.0, 0.0};
        for (std::size_t k = 1; k < half; ++k) bins_[k] = {bins_[k].imag(), -bins_[k].real()};
        bins_[half] = {0.0, 0.0};
        fft_.inverse(bins_.data(), hilbert_.data(), 1.0 / static_cast<double>(n_));
        double* env = out[1]->data.data();
        double mean = 0.0;
        for (std::size_t i = 0; i < n_; ++i) {
            env[i] = std::hypot(band_[i], hilbert_[i]);
            mean += env[i];
        }
        mean /= static_cast<double>(n_);
        for (std::size_t i = 0; i < n_; ++i) windowed_[i] = (env[i] - mean) * window_[i];
        fft_.forward(windowed_.data(), bins_.data());
        double* a = out[0]->data.data();
        for (std::size_t k = 0; k <= half; ++k) {
            const double c = (k == 0 || k == half) ? 1.0 : 2.0;
            a[k] = c * std::abs(bins_[k]) / window_sum_;
        }
    }

private:
    double lo_ = 800, hi_ = 1500;
    int order_ = 4;
    bool hann_ = true;
    std::size_t n_ = 0;
    double window_sum_ = 1.0;
    dsp::SosFilter filter_;
    std::vector<double> window_, band_, hilbert_, windowed_;
    std::vector<std::complex<double>> bins_;
    dsp::RealFft fft_;
};

}  // namespace

void register_analysis(sdk::Registry& r) {
    r.add(Spectrum::info(), &sdk::create<Spectrum>);
    r.add(Envelope::info(), &sdk::create<Envelope>);
}

}  // namespace blocks
}  // namespace signallab
