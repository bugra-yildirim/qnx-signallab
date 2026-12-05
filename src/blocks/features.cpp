// Feature extraction.

#include "blocks_internal.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <sstream>
#include <string>
#include <vector>

namespace signallab {
namespace blocks {
namespace {

using namespace sdk;

// Time-domain statistics of each frame.
class TimeFeatures : public Block {
public:
    static BlockInfo info() {
        BlockInfo i;
        i.id = "features.time";
        i.category = "Features";
        i.title = "Time-domain features";
        i.description = "RMS, peak, crest factor, excess kurtosis (population) and standard "
                        "deviation of each frame. Crest factor and kurtosis are 0 for a flat frame. "
                        "The extended set adds skewness, peak-to-peak and the shape, impulse and "
                        "clearance factors (impulsive faults raise the last two first).";
        i.inputs = {{"in", PortType::Frame, "time samples"}};
        i.outputs = {{"out", PortType::Features, "rms, peak, crest, kurtosis, std (+ extended set)"}};
        i.params = {choice("set", "Features", {"basic", "extended"}, "basic")};
        return i;
    }

    void configure(const nlohmann::json& p) override { extended_ = p.value("set", std::string("basic")) == "extended"; }

    std::vector<Shape> prepare(const std::vector<Shape>&) override {
        Shape s;
        s.type = PortType::Features;
        s.names = {"rms", "peak", "crest", "kurtosis", "std"};
        if (extended_) {
            for (const char* n : {"skewness", "peak_to_peak", "shape_factor", "impulse_factor", "clearance_factor"}) s.names.push_back(n);
        }
        s.size = s.names.size();
        return {s};
    }

    void process(const Buffer* const* in, Buffer* const* out) override {
        const auto& x = in[0]->data;
        const double n = static_cast<double>(x.size());
        double sum = 0, sum_sq = 0, peak = 0;
        for (double v : x) {
            sum += v;
            sum_sq += v * v;
            peak = std::max(peak, std::fabs(v));
        }
        const double mean = sum / n;
        const double rms = std::sqrt(sum_sq / n);
        double m2 = 0, m4 = 0;
        for (double v : x) {
            const double d = v - mean;
            m2 += d * d;
            m4 += d * d * d * d;
        }
        m2 /= n;
        m4 /= n;
        double* o = out[0]->data.data();
        o[0] = rms;
        o[1] = peak;
        o[2] = rms == 0.0 ? 0.0 : peak / rms;
        o[3] = m2 == 0.0 ? 0.0 : m4 / (m2 * m2) - 3.0;
        o[4] = std::sqrt(m2);
        if (!extended_) return;
        double m3 = 0, lo = x.empty() ? 0.0 : x[0], hi = lo, mabs = 0, msqrt = 0;
        for (double v : x) {
            const double d = v - mean;
            m3 += d * d * d;
            lo = std::min(lo, v);
            hi = std::max(hi, v);
            mabs += std::fabs(v);
            msqrt += std::sqrt(std::fabs(v));
        }
        m3 /= n;
        mabs /= n;
        msqrt /= n;
        o[5] = m2 == 0.0 ? 0.0 : m3 / std::pow(m2, 1.5);
        o[6] = hi - lo;
        o[7] = mabs == 0.0 ? 0.0 : rms / mabs;
        o[8] = mabs == 0.0 ? 0.0 : peak / mabs;
        o[9] = msqrt == 0.0 ? 0.0 : peak / (msqrt * msqrt);
    }

private:
    bool extended_ = false;
};

// Shape of an amplitude spectrum: where the energy is (centroid), how wide (spread), how
// evenly spread (entropy, flatness), and below which frequency 85 % of it lies (roll-off).
// Faults move energy between bands before any one line grows much.
class SpectralShape : public Block {
public:
    static BlockInfo info() {
        BlockInfo i;
        i.id = "features.spectral";
        i.category = "Features";
        i.title = "Spectral shape";
        i.description = "Centroid, spread, normalised entropy, flatness and 85 % roll-off of an amplitude "
                        "spectrum (power-weighted), within a band.";
        i.inputs = {{"in", PortType::Spectrum, "amplitude spectrum"}};
        i.outputs = {{"out", PortType::Features, "centroid_hz, spread_hz, entropy, flatness, rolloff_hz"}};
        i.params = {number("band_low_hz", "Band low edge", 0, 0, 1e7, "Hz"),
                    number("band_high_hz", "Band high edge", 0, 0, 1e7, "Hz", "0 = up to Nyquist")};
        return i;
    }

    void configure(const nlohmann::json& p) override {
        lo_ = p["band_low_hz"];
        hi_ = p["band_high_hz"];
    }

    std::vector<Shape> prepare(const std::vector<Shape>& in) override {
        df_ = in[0].rate;
        const double nyq = df_ * static_cast<double>(in[0].size - 1);
        const double hi = hi_ > 0 ? std::min(hi_, nyq) : nyq;
        if (!(lo_ < hi)) throw ConfigError("band low edge must be below the high edge and Nyquist");
        k0_ = static_cast<std::size_t>(std::ceil(lo_ / df_ - 1e-9));
        k1_ = std::min(in[0].size, static_cast<std::size_t>(std::floor(hi / df_ + 1e-9)) + 1);
        if (k1_ <= k0_ + 1) throw ConfigError("the band holds fewer than two spectrum bins");
        Shape s;
        s.type = PortType::Features;
        s.names = {"centroid_hz", "spread_hz", "entropy", "flatness", "rolloff_hz"};
        s.size = s.names.size();
        return {s};
    }

    void process(const Buffer* const* in, Buffer* const* out) override {
        const double* a = in[0]->data.data();
        double* o = out[0]->data.data();
        double total = 0, fsum = 0, logsum = 0;
        for (std::size_t k = k0_; k < k1_; ++k) {
            const double pw = a[k] * a[k];
            total += pw;
            fsum += pw * static_cast<double>(k) * df_;
            logsum += std::log(pw + 1e-300);
        }
        const double n = static_cast<double>(k1_ - k0_);
        if (!(total > 0)) {
            for (int j = 0; j < 5; ++j) o[j] = 0.0;
            return;
        }
        const double c = fsum / total;
        double var = 0, ent = 0, cum = 0, roll = static_cast<double>(k1_ - 1) * df_;
        bool rolled = false;
        for (std::size_t k = k0_; k < k1_; ++k) {
            const double pw = a[k] * a[k];
            const double f = static_cast<double>(k) * df_;
            var += pw * (f - c) * (f - c);
            const double q = pw / total;
            if (q > 0) ent -= q * std::log(q);
            cum += pw;
            if (!rolled && cum >= 0.85 * total) {
                roll = f;
                rolled = true;
            }
        }
        o[0] = c;
        o[1] = std::sqrt(var / total);
        o[2] = ent / std::log(n);
        o[3] = std::exp(logsum / n) / (total / n);
        o[4] = roll;
    }

private:
    double lo_ = 0, hi_ = 0, df_ = 1;
    std::size_t k0_ = 0, k1_ = 0;
};

// Vibration severity as machinery standards judge it (ISO 20816 / ISO 10816): broadband RMS
// velocity in mm/s over 10-1000 Hz, from the amplitude spectrum of the acceleration
// (integration per bin: v = a / (2 pi f)). Zones A-D by limits for the machine class: the
// defaults are those often quoted for medium machines on rigid foundations (1.4 / 2.8 /
// 4.5 mm/s); take the limits for your machine from the standard.
class Velocity : public Block {
public:
    static BlockInfo info() {
        BlockInfo i;
        i.id = "features.velocity";
        i.category = "Features";
        i.title = "Velocity RMS (ISO 20816)";
        i.description = "Broadband RMS velocity in mm/s from the amplitude spectrum of an acceleration, "
                        "integrated per frequency bin, and its zone (A = 0 ... D = 3) for the machine's limits.";
        i.inputs = {{"in", PortType::Spectrum, "amplitude spectrum of acceleration"}};
        i.outputs = {{"out", PortType::Features, "velocity_rms_mm_s, zone (0 = A ... 3 = D)"},
                     {"zone_d", PortType::Event, "active while the severity is in zone D"}};
        i.params = {choice("unit", "Acceleration unit", {"g", "m/s2"}, "g"),
                    number("band_low_hz", "Band low edge", 10, 0.1, 1e6, "Hz"),
                    number("band_high_hz", "Band high edge", 1000, 1, 1e6, "Hz"),
                    tunable(number_list("zone_limits_mm_s", "Zone limits", {1.4, 2.8, 4.5}, "mm/s",
                                "upper limits of zones A, B and C for this machine (ISO 20816)"))};
        return i;
    }

    void configure(const nlohmann::json& p) override {
        scale_ = p["unit"] == "g" ? 9.80665 : 1.0;
        lo_ = p["band_low_hz"];
        hi_ = p["band_high_hz"];
        limits_ = p["zone_limits_mm_s"].get<std::vector<double>>();
        if (limits_.size() != 3 || !(limits_[0] < limits_[1] && limits_[1] < limits_[2]))
            throw ConfigError("'zone_limits_mm_s' needs three increasing limits (A/B, B/C, C/D)");
        if (!(lo_ < hi_)) throw ConfigError("band low edge must be below the high edge");
    }

    std::vector<Shape> prepare(const std::vector<Shape>& in) override {
        df_ = in[0].rate;
        enbw_ = in[0].enbw_bins > 0 ? in[0].enbw_bins : 1.0;
        const double nyq = df_ * static_cast<double>(in[0].size - 1);
        if (lo_ >= nyq) throw ConfigError("band low edge is above Nyquist");
        k0_ = std::max<std::size_t>(1, static_cast<std::size_t>(std::ceil(lo_ / df_ - 1e-9)));
        k1_ = std::min(in[0].size, static_cast<std::size_t>(std::floor(std::min(hi_, nyq) / df_ + 1e-9)) + 1);
        if (k1_ <= k0_) throw ConfigError("the band holds no spectrum bins");
        Shape s;
        s.type = PortType::Features;
        s.names = {"velocity_rms_mm_s", "zone"};
        s.size = 2;
        Shape e;
        e.type = PortType::Event;
        e.size = 1;
        return {s, e};
    }

    void process(const Buffer* const* in, Buffer* const* out) override {
        const double* a = in[0]->data.data();
        constexpr double kTwoPi = 6.283185307179586;
        double p = 0;
        for (std::size_t k = k0_; k < k1_; ++k) {
            const double v = a[k] * scale_ / (kTwoPi * static_cast<double>(k) * df_) * 1000.0;  // mm/s amplitude
            p += v * v / 2.0;
        }
        const double rms = std::sqrt(p / enbw_);
        int zone = 0;
        while (zone < 3 && rms > limits_[static_cast<std::size_t>(zone)]) ++zone;
        out[0]->data[0] = rms;
        out[0]->data[1] = zone;
        out[1]->active = zone == 3;
        out[1]->data[0] = rms;
    }

private:
    double scale_ = 9.80665, lo_ = 10, hi_ = 1000, df_ = 1, enbw_ = 1;
    std::vector<double> limits_;
    std::size_t k0_ = 1, k1_ = 1;
};

// Power in frequency bands: sum of A[k]^2 / 2 over bins with lo <= f < hi, divided by the
// window's equivalent noise bandwidth so that a sine of amplitude a inside the band
// reads a^2/2, its mean-square value (window leakage would otherwise inflate it).
class BandPower : public Block {
public:
    static BlockInfo info() {
        BlockInfo i;
        i.id = "features.band";
        i.category = "Features";
        i.title = "Band power";
        i.description = "Mean-square power in frequency bands of an amplitude spectrum. "
                        "Bands are given as pairs: lo1, hi1, lo2, hi2, ...";
        i.inputs = {{"in", PortType::Spectrum, "amplitude spectrum"}};
        i.outputs = {{"out", PortType::Features, "one value per band"}};
        i.params = {number_list("bands_hz", "Bands", {10, 100, 100, 500, 500, 1500}, "Hz",
                                "pairs of lower and upper edges")};
        return i;
    }

    void configure(const nlohmann::json& p) override {
        edges_ = p["bands_hz"].get<std::vector<double>>();
        if (edges_.empty() || edges_.size() % 2 != 0) throw ConfigError("'bands_hz' needs pairs of edges");
        for (std::size_t i = 0; i < edges_.size(); i += 2) {
            if (!(edges_[i] >= 0 && edges_[i] < edges_[i + 1])) {
                throw ConfigError("each band needs 0 <= lower < upper");
            }
        }
    }

    std::vector<Shape> prepare(const std::vector<Shape>& in) override {
        const double df = in[0].rate;
        const double nyq = df * static_cast<double>(in[0].size - 1);
        enbw_ = in[0].enbw_bins > 0 ? in[0].enbw_bins : 1.0;
        ranges_.clear();
        Shape s;
        s.type = PortType::Features;
        for (std::size_t i = 0; i < edges_.size(); i += 2) {
            const double lo = edges_[i], hi = edges_[i + 1];
            if (lo > nyq) throw ConfigError("band starting at " + std::to_string(lo) + " Hz is above Nyquist");
            const auto k0 = static_cast<std::size_t>(std::ceil(lo / df - 1e-9));
            auto k1 = static_cast<std::size_t>(std::ceil(hi / df - 1e-9));  // exclusive
            k1 = std::min(k1, in[0].size);
            ranges_.push_back({k0, k1});
            std::ostringstream name;
            name << "band_" << lo << "_" << hi;
            s.names.push_back(name.str());
        }
        s.size = s.names.size();
        return {s};
    }

    void process(const Buffer* const* in, Buffer* const* out) override {
        const double* a = in[0]->data.data();
        double* o = out[0]->data.data();
        for (std::size_t b = 0; b < ranges_.size(); ++b) {
            double p = 0;
            for (std::size_t k = ranges_[b].first; k < ranges_[b].second; ++k) p += a[k] * a[k] / 2.0;
            o[b] = p / enbw_;
        }
    }

private:
    double enbw_ = 1.0;
    std::vector<double> edges_;
    std::vector<std::pair<std::size_t, std::size_t>> ranges_;
};

// Order tracking: amplitude of the spectrum at multiples ("orders") of the shaft speed.
// Fixed-frequency bands lose a machine fault when the speed changes (the 1x line moves out
// of its band); orders follow the speed. Each amplitude is measured scallop-free: the peak
// is searched within +-search_width orders of the expected line, and the power of the peak
// and its two neighbours on each side (the Hann main lobe) gives the amplitude.
// With normalize = speed_squared the amplitude is scaled by (reference_rpm / rpm)^2, so a
// force that grows with the square of the speed (imbalance) reads the same at every speed.
class Orders : public Block {
public:
    static BlockInfo info() {
        BlockInfo i;
        i.id = "features.order";
        i.category = "Features";
        i.title = "Order amplitudes";
        i.description = "Amplitude at multiples of the shaft speed (1x = imbalance, 2x = misalignment, "
                        "BPFO on an envelope spectrum = bearing). Follows the measured speed; can "
                        "normalise for speed so a protective slow-down does not hide the fault.";
        i.inputs = {{"spectrum", PortType::Spectrum, "amplitude spectrum (or envelope spectrum)"},
                    {"rpm", PortType::Scalar, "shaft speed in rpm"}};
        i.outputs = {{"out", PortType::Features, "one amplitude per order"}};
        i.params = {number_list("orders", "Orders", {1, 2}, "x", "multiples of the shaft frequency"),
                    number("search_width", "Search width", 0.05, 0, 0.5, "orders",
                           "peak search half-width around each order, relative to the order"),
                    choice("normalize", "Speed normalisation", {"none", "speed_squared"}, "none"),
                    number("reference_rpm", "Reference speed", 3000, 1, 1e6, "rpm"),
                    number("min_rpm", "Minimum speed", 60, 0, 1e6, "rpm", "below this all outputs are 0")};
        return i;
    }

    void configure(const nlohmann::json& p) override {
        orders_ = p["orders"].get<std::vector<double>>();
        if (orders_.empty()) throw ConfigError("'orders' must not be empty");
        for (double o : orders_) if (!(o > 0)) throw ConfigError("orders must be positive");
        search_ = p["search_width"];
        speed_squared_ = p["normalize"] == "speed_squared";
        ref_rpm_ = p["reference_rpm"];
        min_rpm_ = p["min_rpm"];
    }

    std::vector<Shape> prepare(const std::vector<Shape>& in) override {
        df_ = in[0].rate;
        bins_ = in[0].size;
        enbw_ = in[0].enbw_bins > 0 ? in[0].enbw_bins : 1.0;
        if (!(df_ > 0) || bins_ < 8) throw ConfigError("spectrum input has no frequency axis");
        Shape s;
        s.type = PortType::Features;
        for (double o : orders_) {
            char name[48];
            std::snprintf(name, sizeof name, "order_%g", o);
            s.names.push_back(name);
        }
        s.size = s.names.size();
        return {s};
    }

    void process(const Buffer* const* in, Buffer* const* out) override {
        const double* a = in[0]->data.data();
        const double rpm = in[1]->data[0];
        double* o = out[0]->data.data();
        const double fr = rpm / 60.0;
        const double scale = speed_squared_ && rpm > 0 ? (ref_rpm_ / rpm) * (ref_rpm_ / rpm) : 1.0;
        for (std::size_t j = 0; j < orders_.size(); ++j) {
            o[j] = 0.0;
            if (!(rpm >= min_rpm_) || rpm <= 0) continue;
            const double kc = orders_[j] * fr / df_;
            const double half = std::max(orders_[j] * search_ * fr / df_, 1.0);
            const double lo = std::max(1.0, std::floor(kc - half));
            const double hi = std::min(static_cast<double>(bins_ - 1), std::ceil(kc + half));
            if (lo > hi) continue;
            std::size_t peak = static_cast<std::size_t>(lo);
            for (std::size_t k = peak; k <= static_cast<std::size_t>(hi); ++k) if (a[k] > a[peak]) peak = k;
            double p = 0.0;
            const std::size_t k0 = peak >= 2 ? peak - 2 : 0;
            const std::size_t k1 = std::min(bins_ - 1, peak + 2);
            for (std::size_t k = k0; k <= k1; ++k) p += a[k] * a[k] / 2.0;
            o[j] = std::sqrt(2.0 * p / enbw_) * scale;
        }
    }

private:
    std::vector<double> orders_;
    double search_ = 0.05, ref_rpm_ = 3000, min_rpm_ = 60, df_ = 0, enbw_ = 1.0;
    std::size_t bins_ = 0;
    bool speed_squared_ = false;
};

// Joins two feature vectors (or scalars) into one, e.g. order amplitudes + time features
// for a multivariate detector. Optional prefixes keep names unique.
class Merge : public Block {
public:
    static BlockInfo info() {
        BlockInfo i;
        i.id = "features.merge";
        i.category = "Features";
        i.title = "Merge features";
        i.description = "Joins two feature vectors (or scalars) into one, e.g. for the Mahalanobis detector. "
                        "Chain several to join more.";
        i.inputs = {{"a", PortType::Features, "first features (or a scalar)", {PortType::Scalar}},
                    {"b", PortType::Features, "second features (or a scalar)", {PortType::Scalar}}};
        i.outputs = {{"out", PortType::Features, "a's features followed by b's"}};
        i.params = {text("prefix_a", "Prefix for a", "", "prepended to a's names (a scalar is named 'value')"),
                    text("prefix_b", "Prefix for b", "", "prepended to b's names")};
        return i;
    }

    void configure(const nlohmann::json& p) override {
        prefix_a_ = p["prefix_a"];
        prefix_b_ = p["prefix_b"];
    }

    std::vector<Shape> prepare(const std::vector<Shape>& in) override {
        Shape s;
        s.type = PortType::Features;
        auto add = [&](const Shape& x, const std::string& prefix) {
            if (x.type == PortType::Scalar) {
                s.names.push_back(prefix.empty() ? "value" : prefix);
                return;
            }
            for (const auto& n : x.names) s.names.push_back(prefix + n);
        };
        add(in[0], prefix_a_);
        add(in[1], prefix_b_);
        for (std::size_t i = 0; i < s.names.size(); ++i) {
            for (std::size_t j = i + 1; j < s.names.size(); ++j) {
                if (s.names[i] == s.names[j]) throw ConfigError("feature '" + s.names[i] + "' appears twice; set a prefix");
            }
        }
        na_ = in[0].type == PortType::Scalar ? 1 : in[0].size;
        s.size = s.names.size();
        return {s};
    }

    void process(const Buffer* const* in, Buffer* const* out) override {
        double* o = out[0]->data.data();
        const auto& a = in[0]->data;
        const auto& b = in[1]->data;
        for (std::size_t i = 0; i < na_; ++i) o[i] = a[i];
        for (std::size_t i = 0; i < out[0]->data.size() - na_; ++i) o[na_ + i] = b[i];
    }

private:
    std::string prefix_a_, prefix_b_;
    std::size_t na_ = 0;
};

// The last N feature vectors as one, oldest first: the sequence input of recurrent and
// convolutional models (an ONNX input [1, N, F] in row-major order). Until N frames have
// arrived, the first frame stands in for the missing ones.
class Window : public Block {
public:
    static BlockInfo info() {
        BlockInfo i;
        i.id = "features.window";
        i.category = "Features";
        i.title = "Feature window";
        i.description = "The last N feature vectors as one, oldest first (time x features), e.g. as the "
                        "sequence input of an LSTM or 1-D CNN model.";
        i.inputs = {{"in", PortType::Features, "features (or a scalar)", {PortType::Scalar}}};
        i.outputs = {{"out", PortType::Features, "N x features, oldest frame first"}};
        i.params = {integer("length", "Frames", 30, 1, 10000, "", "number of frames in the window")};
        i.stateful = true;
        return i;
    }

    void configure(const nlohmann::json& p) override { length_ = static_cast<std::size_t>(p["length"].get<long long>()); }

    std::vector<Shape> prepare(const std::vector<Shape>& in) override {
        std::vector<std::string> names = in[0].type == PortType::Scalar ? std::vector<std::string>{"value"} : in[0].names;
        width_ = names.size();
        Shape s;
        s.type = PortType::Features;
        for (std::size_t t = 0; t < length_; ++t) {
            const std::size_t back = length_ - 1 - t;
            for (const auto& n : names) s.names.push_back(back == 0 ? n : n + "[t-" + std::to_string(back) + "]");
        }
        s.size = s.names.size();
        ring_.assign(length_ * width_, 0.0);
        reset();
        return {s};
    }

    void reset() override {
        count_ = 0;
        head_ = 0;
    }

    void process(const Buffer* const* in, Buffer* const* out) override {
        const double* x = in[0]->data.data();
        if (count_ == 0) {  // first frame: fill the whole window with it
            for (std::size_t t = 0; t < length_; ++t) std::copy(x, x + width_, ring_.begin() + static_cast<std::ptrdiff_t>(t * width_));
        } else {
            std::copy(x, x + width_, ring_.begin() + static_cast<std::ptrdiff_t>(head_ * width_));
        }
        head_ = (head_ + 1) % length_;
        ++count_;
        double* o = out[0]->data.data();
        for (std::size_t t = 0; t < length_; ++t) {  // head_ now points at the oldest frame
            const std::size_t src = (head_ + t) % length_;
            std::copy(ring_.begin() + static_cast<std::ptrdiff_t>(src * width_), ring_.begin() + static_cast<std::ptrdiff_t>((src + 1) * width_),
                      o + t * width_);
        }
    }

private:
    std::size_t length_ = 30, width_ = 0, head_ = 0;
    unsigned long long count_ = 0;
    std::vector<double> ring_;
};

}  // namespace

void register_features(sdk::Registry& r) {
    r.add(TimeFeatures::info(), &sdk::create<TimeFeatures>);
    r.add(SpectralShape::info(), &sdk::create<SpectralShape>);
    r.add(Velocity::info(), &sdk::create<Velocity>);
    r.add(BandPower::info(), &sdk::create<BandPower>);
    r.add(Orders::info(), &sdk::create<Orders>);
    r.add(Merge::info(), &sdk::create<Merge>);
    r.add(Window::info(), &sdk::create<Window>);
}

}  // namespace blocks
}  // namespace signallab
