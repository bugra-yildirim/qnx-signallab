// Rotating machinery: computed order tracking, time synchronous averaging and gear metrics
// (docs/UPDATE_PACK.md, U26).
//
// analysis.order_track resamples a vibration frame from time to shaft angle with the measured
// speed: a fixed number of samples per revolution whatever the speed, so an order (a multiple of
// the shaft speed) stays in one bin of the spectrum while the machine speeds up or slows down.
// The shaft angle is the integral of the speed (linear between two speed readings). A
// once-per-revolution pulse would keep it exact; integrated from a speed reading it drifts
// slowly, which blurs the synchronous average of very long runs but not an order spectrum.
//
// analysis.tsa averages the angle-domain signal over whole revolutions: what turns with the
// shaft (gear mesh, a cracked tooth, imbalance) stays, everything else averages out.
//
// features.gear computes the classic gear condition metrics from that average (Zakrajsek,
// Townsend and Decker, NASA TM-105950, 1993): FM0, FM4 (kurtosis of the difference signal),
// NA4 (kurtosis of the residual against the average variance of the run), M6A, and RMS values.

#include "blocks_internal.hpp"

#include "signallab/dsp.hpp"
#include "signallab/dsp/fft.hpp"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdint>
#include <string>
#include <vector>

namespace signallab {
namespace blocks {
namespace {

using namespace sdk;

class OrderTrack : public Block {
public:
    static BlockInfo info() {
        BlockInfo i;
        i.id = "analysis.order_track";
        i.category = "Analysis";
        i.title = "Order tracking";
        i.description = "Resamples vibration from time to shaft angle with the measured speed: a fixed number of "
                        "samples per revolution, so orders stay in place while the speed changes. Its spectrum is "
                        "an order spectrum (one bin = 1/revolutions orders).";
        i.inputs = {{"in", PortType::Frame, "vibration"}, {"rpm", PortType::Scalar, "shaft speed in rpm"}};
        i.outputs = {{"out", PortType::Frame, "the last whole revolutions, sampled in angle (rate = samples per revolution)"}};
        i.params = {integer("samples_per_rev", "Samples per revolution", 64, 8, 4096, "",
                            "twice the highest order of interest at least; filter the vibration below it"),
                    integer("revolutions", "Revolutions", 16, 1, 4096, "", "revolutions in each output frame"),
                    number("min_rpm", "Minimum speed", 60, 1, 1e6, "rpm", "below this the angle stands still")};
        i.stateful = true;
        return i;
    }

    void configure(const nlohmann::json& p) override {
        spr_ = static_cast<std::size_t>(p["samples_per_rev"].get<long long>());
        revs_ = static_cast<std::size_t>(p["revolutions"].get<long long>());
        min_rpm_ = p["min_rpm"];
    }

    std::vector<Shape> prepare(const std::vector<Shape>& in) override {
        fs_ = in[0].rate;
        if (!(fs_ > 0)) throw ConfigError("input frame has no sample rate");
        ring_.assign(spr_ * (revs_ + 1), 0.0);  // one revolution more: the one being filled
        reset();
        Shape s;
        s.type = PortType::Frame;
        s.size = spr_ * revs_;
        s.rate = static_cast<double>(spr_);  // samples per revolution
        s.step_hz = in[0].step_hz;
        return {s};
    }

    void reset() override {
        for (double& v : h_) v = 0.0;
        q1_ = q2_ = q3_ = 0.0;
        count_ = 0;
        next_ = 1;
        prev_rpm_ = -1.0;
        head_ = 0;
        filled_ = 0;
    }

    void process(const Buffer* const* in, Buffer* const* out) override {
        const double* x = in[0]->data.data();
        const std::size_t n = in[0]->data.size();
        const double rpm = in[1]->data[0];
        const double r0 = prev_rpm_ < 0 ? rpm : prev_rpm_;
        prev_rpm_ = rpm;
        const std::size_t cap = ring_.size();
        for (std::size_t k = 0; k < n; ++k) {
            // speed linear from the previous reading to this one across the frame
            const double r = r0 + (rpm - r0) * (static_cast<double>(k) + 0.5) / static_cast<double>(n);
            const double dphi = (r >= min_rpm_ ? r : 0.0) / 60.0 / fs_ * static_cast<double>(spr_);  // in angle samples
            // the last four samples and the phase (in angle samples) of the newest three
            h_[0] = h_[1], h_[1] = h_[2], h_[2] = h_[3], h_[3] = x[k];
            q1_ = q2_, q2_ = q3_, q3_ = count_ == 0 ? 0.0 : q3_ + dphi;
            if (++count_ < 4) continue;
            if (count_ == 4) next_ = static_cast<std::uint64_t>(std::floor(q1_)) + 1;
            // every angle sample (integer phase) in (q1, q2]: 4-point cubic Lagrange interpolation
            // between h1 and h2 (linear interpolation would damp high orders by several per cent)
            const double span = q2_ - q1_;
            while (span > 0 && static_cast<double>(next_) <= q2_) {
                const double f = (static_cast<double>(next_) - q1_) / span;
                const double c0 = -f * (f - 1) * (f - 2) / 6, c1 = (f + 1) * (f - 1) * (f - 2) / 2;
                const double c2 = -(f + 1) * f * (f - 2) / 2, c3 = (f + 1) * f * (f - 1) / 6;
                ring_[head_] = c0 * h_[0] + c1 * h_[1] + c2 * h_[2] + c3 * h_[3];
                head_ = head_ + 1 == cap ? 0 : head_ + 1;
                if (filled_ < cap) ++filled_;
                ++next_;
            }
            if (q3_ > 1e12) {  // keep the phase precise on endless runs
                const double whole = std::floor(q1_ / static_cast<double>(spr_)) * static_cast<double>(spr_);
                q1_ -= whole, q2_ -= whole, q3_ -= whole;
                next_ -= static_cast<std::uint64_t>(whole);
            }
        }
        // the last whole revolutions, oldest first, starting at a revolution boundary
        double* y = out[0]->data.data();
        const std::size_t len = spr_ * revs_;
        if (filled_ < cap) {  // not yet a full ring: zeros until then
            std::fill(y, y + len, 0.0);
            return;
        }
        const std::size_t done = static_cast<std::size_t>((next_ - 1) % spr_);  // samples into the current revolution
        const std::size_t start = (head_ + 2 * cap - done - len) % cap;
        for (std::size_t k = 0; k < len; ++k) y[k] = ring_[(start + k) % cap];
    }

private:
    std::size_t spr_ = 64, revs_ = 16;
    double min_rpm_ = 60, fs_ = 0;
    std::vector<double> ring_;
    std::size_t head_ = 0, filled_ = 0;
    double h_[4] = {0, 0, 0, 0};
    double q1_ = 0, q2_ = 0, q3_ = 0, prev_rpm_ = -1;
    std::uint64_t count_ = 0, next_ = 1;
};

class Tsa : public Block {
public:
    static BlockInfo info() {
        BlockInfo i;
        i.id = "analysis.tsa";
        i.category = "Analysis";
        i.title = "Synchronous average";
        i.description = "Time synchronous average: the angle-domain signal averaged over whole revolutions. What "
                        "turns with the shaft (gear mesh, a cracked tooth, imbalance) stays; noise and other shafts "
                        "average out.";
        i.inputs = {{"in", PortType::Frame, "angle-domain signal (analysis.order_track)"}};
        i.outputs = {{"out", PortType::Frame, "one averaged revolution"}};
        i.params = {integer("average_frames", "Frames averaged", 1, 1, 100000, "",
                            "1 = the revolutions of this frame; more = an exponential average over frames")};
        i.stateful = true;
        return i;
    }

    void configure(const nlohmann::json& p) override { frames_ = static_cast<std::size_t>(p["average_frames"].get<long long>()); }

    std::vector<Shape> prepare(const std::vector<Shape>& in) override {
        spr_ = static_cast<std::size_t>(std::lround(in[0].rate));
        if (spr_ < 2 || in[0].size % spr_ != 0) {
            throw ConfigError("input is not an angle-domain signal of whole revolutions (use analysis.order_track)");
        }
        revs_ = in[0].size / spr_;
        avg_.assign(spr_, 0.0);
        reset();
        Shape s;
        s.type = PortType::Frame;
        s.size = spr_;
        s.rate = in[0].rate;
        s.step_hz = in[0].step_hz;
        return {s};
    }

    void reset() override {
        std::fill(avg_.begin(), avg_.end(), 0.0);
        count_ = 0;
    }

    void process(const Buffer* const* in, Buffer* const* out) override {
        const double* x = in[0]->data.data();
        double* y = out[0]->data.data();
        for (std::size_t j = 0; j < spr_; ++j) {
            double s = 0.0;
            for (std::size_t r = 0; r < revs_; ++r) s += x[r * spr_ + j];
            y[j] = s / static_cast<double>(revs_);
        }
        if (frames_ > 1) {
            ++count_;
            const double a = 1.0 / static_cast<double>(std::min<std::size_t>(count_, frames_));
            for (std::size_t j = 0; j < spr_; ++j) {
                avg_[j] += a * (y[j] - avg_[j]);
                y[j] = avg_[j];
            }
        }
    }

private:
    std::size_t frames_ = 1, spr_ = 0, revs_ = 0, count_ = 0;
    std::vector<double> avg_;
};

class Gear : public Block {
public:
    static BlockInfo info() {
        BlockInfo i;
        i.id = "features.gear";
        i.category = "Features";
        i.title = "Gear metrics";
        i.description = "Gear condition from the synchronous average: FM0, FM4 (kurtosis of the difference signal: a "
                        "local tooth fault), NA4 (residual kurtosis against the run's average variance: grows with "
                        "wear), M6A, and RMS values.";
        i.inputs = {{"in", PortType::Frame, "one averaged revolution (analysis.tsa)"}};
        i.outputs = {{"out", PortType::Features, "fm0, fm4, na4, m6a, rms, residual_rms, mesh_amplitude"}};
        i.params = {integer("teeth", "Teeth", 20, 1, 10000, "", "teeth on the gear of this shaft: the mesh order"),
                    integer("harmonics", "Mesh harmonics", 2, 1, 50),
                    integer("sidebands", "Sidebands", 1, 0, 50, "", "on each side of a mesh harmonic, removed for FM4"),
                    integer("shaft_orders", "Shaft orders", 2, 0, 50, "", "low shaft orders removed (1x, 2x, ...)")};
        i.stateful = true;
        return i;
    }

    void configure(const nlohmann::json& p) override {
        teeth_ = static_cast<std::size_t>(p["teeth"].get<long long>());
        harm_ = static_cast<std::size_t>(p["harmonics"].get<long long>());
        side_ = static_cast<std::size_t>(p["sidebands"].get<long long>());
        shaft_ = static_cast<std::size_t>(p["shaft_orders"].get<long long>());
    }

    std::vector<Shape> prepare(const std::vector<Shape>& in) override {
        n_ = in[0].size;
        if (n_ < 8) throw ConfigError("the averaged revolution is too short");
        const std::size_t nyq = n_ / 2;
        if (teeth_ * harm_ + side_ >= nyq) {
            throw ConfigError("the mesh harmonics are above the angle resolution: raise samples_per_rev to more than " +
                              std::to_string(2 * (teeth_ * harm_ + side_)));
        }
        fft_.plan(n_);
        X_.assign(nyq + 1, {});
        D_.assign(nyq + 1, {});
        d_.assign(n_, 0.0);
        r_.assign(n_, 0.0);
        mesh_.assign(nyq + 1, false);
        regular_.assign(nyq + 1, false);
        for (std::size_t h = 1; h <= harm_; ++h) {
            const std::size_t m = h * teeth_;
            mesh_[m] = true;
            for (std::size_t s = 0; s <= side_; ++s) {
                if (m + s <= nyq) regular_[m + s] = true;
                if (m >= s) regular_[m - s] = true;
            }
        }
        for (std::size_t k = 1; k <= shaft_ && k <= nyq; ++k) regular_[k] = true;
        regular_[0] = true;
        reset();
        Shape s;
        s.type = PortType::Features;
        s.names = {"fm0", "fm4", "na4", "m6a", "rms", "residual_rms", "mesh_amplitude"};
        s.size = s.names.size();
        return {s};
    }

    void reset() override {
        var_count_ = 0;
        var_mean_ = 0.0;
    }

    void process(const Buffer* const* in, Buffer* const* out) override {
        const double* x = in[0]->data.data();
        double* o = out[0]->data.data();
        const std::size_t nyq = n_ / 2;
        fft_.forward(x, X_.data());
        const double scale = 1.0 / static_cast<double>(n_);
        // difference signal: everything but shaft orders, mesh harmonics and their sidebands
        double meshAmp = 0.0;
        for (std::size_t k = 0; k <= nyq; ++k) {
            D_[k] = regular_[k] ? std::complex<double>(0.0, 0.0) : X_[k];
            if (mesh_[k] && k >= 1 && k * 2 != n_) meshAmp += 2.0 * std::abs(X_[k]) * scale;
        }
        fft_.inverse(D_.data(), d_.data(), scale);
        // residual: without shaft orders and mesh harmonics, sidebands kept
        for (std::size_t k = 0; k <= nyq; ++k) {
            const bool drop = k == 0 || mesh_[k] || (k >= 1 && k <= shaft_);
            D_[k] = drop ? std::complex<double>(0.0, 0.0) : X_[k];
        }
        fft_.inverse(D_.data(), r_.data(), scale);

        double lo = x[0], hi = x[0], sx2 = 0.0, mean = 0.0;
        for (std::size_t i = 0; i < n_; ++i) {
            lo = std::min(lo, x[i]);
            hi = std::max(hi, x[i]);
            mean += x[i];
        }
        mean /= static_cast<double>(n_);
        for (std::size_t i = 0; i < n_; ++i) sx2 += (x[i] - mean) * (x[i] - mean);
        const double nn = static_cast<double>(n_);
        if (!(sx2 > 0)) {  // no signal yet (order tracking still filling): not part of the run
            for (std::size_t k = 0; k < 7; ++k) o[k] = 0.0;
            return;
        }
        auto moments = [nn](const std::vector<double>& v, double& m2, double& m4, double& m6) {
            double mu = 0.0;
            for (double a : v) mu += a;
            mu /= nn;
            m2 = m4 = m6 = 0.0;
            for (double a : v) {
                const double e = (a - mu) * (a - mu);
                m2 += e;
                m4 += e * e;
                m6 += e * e * e;
            }
            m2 /= nn;
            m4 /= nn;
            m6 /= nn;
        };
        double d2, d4, d6, r2, r4, r6;
        moments(d_, d2, d4, d6);
        moments(r_, r2, r4, r6);
        // NA4: the residual's fourth moment against the average residual variance of the run
        ++var_count_;
        var_mean_ += (r2 - var_mean_) / static_cast<double>(var_count_);
        o[0] = meshAmp > 0 ? (hi - lo) / meshAmp : 0.0;
        o[1] = d2 > 0 ? d4 / (d2 * d2) : 0.0;
        o[2] = var_mean_ > 0 ? r4 / (var_mean_ * var_mean_) : 0.0;
        o[3] = d2 > 0 ? d6 / (d2 * d2 * d2) : 0.0;
        o[4] = std::sqrt(sx2 / nn);
        o[5] = std::sqrt(r2);
        o[6] = meshAmp;
    }

private:
    std::size_t teeth_ = 20, harm_ = 2, side_ = 1, shaft_ = 2, n_ = 0;
    dsp::RealFft fft_;
    std::vector<std::complex<double>> X_, D_;
    std::vector<double> d_, r_;
    std::vector<bool> mesh_, regular_;
    std::uint64_t var_count_ = 0;
    double var_mean_ = 0.0;
};


// Shaft speed from the vibration, without a tachometer: the speed whose harmonics (1x, 2x, 3x,
// ...) hold the most energy in the spectrum of the last `window` samples (Hann, zero-padded
// twice), refined between bins from the peaks of those harmonics. A long window resolves the
// speed finely; the estimate is the speed in the middle of the window. Guards against half the
// speed (a subharmonic sums the same harmonics) over the whole range, and can track: search near
// the last value, re-acquiring over the whole range when a clearly stronger candidate appears.
class SpeedEstimate : public Block {
public:
    static BlockInfo info() {
        BlockInfo i;
        i.id = "analysis.speed_estimate";
        i.category = "Analysis";
        i.title = "Speed estimate";
        i.description = "Shaft speed from the vibration (harmonic sum over a long window, refined between bins), for "
                        "machines without a tachometer. Feeds order features and order tracking like a tach.";
        i.inputs = {{"in", PortType::Frame, "vibration"}};
        i.outputs = {{"rpm", PortType::Scalar, "estimated speed in rpm (the middle of the window)"},
                     {"confidence", PortType::Scalar, "harmonic energy at the estimate against the spectrum median (higher is surer)"}};
        i.params = {integer("window", "Window", 4096, 256, 1 << 20, "samples", "longer: finer, but later"),
                    number("min_rpm", "Lowest speed", 600, 1, 1e6, "rpm"),
                    number("max_rpm", "Highest speed", 6000, 1, 1e6, "rpm"),
                    integer("harmonics", "Harmonics", 3, 1, 10, "", "1x, 2x, ... used"),
                    boolean("track", "Track", true, "search near the last estimate (a machine changes speed gradually)"),
                    number("track_width", "Tracking range", 0.2, 0.01, 1, "", "relative to the last estimate")};
        i.stateful = true;
        return i;
    }

    void configure(const nlohmann::json& p) override {
        win_ = static_cast<std::size_t>(p["window"].get<long long>());
        fmin_ = p["min_rpm"].get<double>() / 60.0;
        fmax_ = p["max_rpm"].get<double>() / 60.0;
        if (!(fmax_ > fmin_)) throw ConfigError("'max_rpm' must be above 'min_rpm'");
        h_ = static_cast<int>(p["harmonics"].get<long long>());
        track_ = p["track"];
        width_ = p["track_width"];
    }

    std::vector<Shape> prepare(const std::vector<Shape>& in) override {
        const double fs = in[0].rate;
        if (!(fs > 0)) throw ConfigError("input frame has no sample rate");
        nfft_ = 2 * win_;
        df_ = fs / static_cast<double>(nfft_);
        bins_ = nfft_ / 2 + 1;
        if (fmax_ * h_ > fs / 2 * 0.95) throw ConfigError("'max_rpm' x harmonics is above the Nyquist frequency");
        if (fmin_ < 4 * fs / static_cast<double>(win_)) {
            throw ConfigError("'min_rpm' needs a longer window: at least " +
                              std::to_string(static_cast<long long>(std::ceil(4 * fs / fmin_))) + " samples");
        }
        fft_.plan(nfft_);
        hann_ = dsp::hann_periodic(win_);
        ring_.assign(win_, 0.0);
        x_.assign(nfft_, 0.0);
        X_.assign(bins_, {});
        a_.assign(bins_, 0.0);
        sorted_.assign(bins_, 0.0);
        step_ = df_ / (4.0 * h_);  // candidates a quarter bin apart at the highest harmonic
        reset();
        Shape s;
        s.type = PortType::Scalar;
        s.size = 1;
        return {s, s};
    }

    void reset() override {
        last_ = -1.0;
        head_ = filled_ = 0;
    }

    void process(const Buffer* const* in, Buffer* const* out) override {
        const double* v = in[0]->data.data();
        for (std::size_t k = 0; k < in[0]->data.size(); ++k) {
            ring_[head_] = v[k];
            head_ = head_ + 1 == win_ ? 0 : head_ + 1;
            if (filled_ < win_) ++filled_;
        }
        if (filled_ < win_) {  // not a full window yet
            out[0]->data[0] = 0.0;
            out[1]->data[0] = 0.0;
            return;
        }
        double mean = 0;
        for (double r : ring_) mean += r;
        mean /= static_cast<double>(win_);
        for (std::size_t k = 0; k < win_; ++k) x_[k] = (ring_[(head_ + k) % win_] - mean) * hann_[k];  // oldest first
        std::fill(x_.begin() + static_cast<std::ptrdiff_t>(win_), x_.end(), 0.0);
        fft_.forward(x_.data(), X_.data());
        for (std::size_t k = 0; k < bins_; ++k) a_[k] = std::abs(X_[k]);
        const double* a = a_.data();
        double lo = fmin_, hi = fmax_;
        if (track_ && last_ > 0) {
            lo = std::max(fmin_, last_ * (1 - width_));
            hi = std::min(fmax_, last_ * (1 + width_));
        }
        double best = -1, bestF = lo;
        for (double f = lo; f <= hi; f += step_) {
            const double sc = score(a, f);
            if (sc > best) best = sc, bestF = f;
        }
        if (track_ && last_ > 0) {
            // re-acquire when the shaft has left the tracking range (a speed step faster than the
            // range follows): a clearly stronger candidate anywhere in the range wins
            double gBest = -1, gF = fmin_;
            for (double f = fmin_; f <= fmax_; f += step_) {
                const double sc = score(a, f);
                if (sc > gBest) gBest = sc, gF = f;
            }
            if (gBest > 1.2 * best) best = gBest, bestF = gF, lo = fmin_, hi = fmax_;
        }
        // half the speed sums the same harmonics: prefer the double if its fundamental is weak
        // here, checked over the whole speed range (not only the tracking range)
        if (bestF * 2 <= fmax_ && amp(a, bestF) < 0.25 * amp(a, 2 * bestF)) {
            bestF *= 2;
            lo = fmin_, hi = fmax_;
        }
        const double f = std::min(hi, std::max(lo, refine(a, bestF)));
        last_ = f;
        std::copy(a, a + bins_, sorted_.begin());
        std::nth_element(sorted_.begin(), sorted_.begin() + static_cast<std::ptrdiff_t>(bins_ / 2), sorted_.end());
        const double med = std::max(sorted_[bins_ / 2], 1e-300);
        out[0]->data[0] = f * 60.0;
        out[1]->data[0] = score(a, f) / (h_ * med);
    }

private:
    double amp(const double* a, double f) const {  // linear interpolation between bins
        const double k = f / df_;
        const auto i = static_cast<std::size_t>(k);
        if (i + 1 >= bins_) return 0.0;
        const double t = k - static_cast<double>(i);
        return a[i] * (1 - t) + a[i + 1] * t;
    }
    double score(const double* a, double f) const {
        double sc = 0;
        for (int h = 1; h <= h_; ++h) sc += amp(a, h * f) / std::sqrt(static_cast<double>(h));
        return sc;
    }
    // each harmonic peak, interpolated on the log amplitude (Gaussian), weighted by its height
    double refine(const double* a, double f) const {
        double sw = 0, sf = 0;
        for (int h = 1; h <= h_; ++h) {
            const auto c = static_cast<std::size_t>(std::lround(h * f / df_));
            if (c < 2 || c + 2 >= bins_) continue;
            std::size_t k = c;
            for (std::size_t j = c - 1; j <= c + 1; ++j) if (a[j] > a[k]) k = j;
            if (!(a[k] > 0) || !(a[k - 1] > 0) || !(a[k + 1] > 0)) continue;
            const double l0 = std::log(a[k - 1]), l1 = std::log(a[k]), l2 = std::log(a[k + 1]);
            const double den = l0 - 2 * l1 + l2;
            const double d = den < 0 ? 0.5 * (l0 - l2) / den : 0.0;
            if (std::fabs(d) > 1) continue;
            const double fh = (static_cast<double>(k) + d) * df_ / h;
            if (std::fabs(fh - f) > 2 * df_ / h) continue;  // not this harmonic peak
            sw += a[k];
            sf += a[k] * fh;
        }
        return sw > 0 ? sf / sw : f;
    }

    std::size_t win_ = 4096, nfft_ = 8192, bins_ = 0, head_ = 0, filled_ = 0;
    double fmin_ = 10, fmax_ = 100, width_ = 0.2, df_ = 0, step_ = 0.1, last_ = -1;
    int h_ = 3;
    bool track_ = true;
    dsp::RealFft fft_;
    std::vector<double> hann_, ring_, x_, a_, sorted_;
    std::vector<std::complex<double>> X_;
};

}  // namespace

void register_rotating(sdk::Registry& r) {
    r.add(OrderTrack::info(), &sdk::create<OrderTrack>);
    r.add(Tsa::info(), &sdk::create<Tsa>);
    r.add(Gear::info(), &sdk::create<Gear>);
    r.add(SpeedEstimate::info(), &sdk::create<SpeedEstimate>);
}

}  // namespace blocks
}  // namespace signallab
