#include "analysis.h"

#include "signallab/dsp.hpp"
#include "signallab/dsp/filters.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace studio {

namespace {
constexpr double kPi = 3.14159265358979323846;
}

BandSuggestion suggestEnvelopeBand(const std::vector<double>& x, double fs, double fMin) {
    BandSuggestion best;
    if (x.size() < 4096 || !(fs > 0)) {
        best.error = "needs a recording of at least 4096 samples";
        return best;
    }
    double bestSk = -1e300;
    // Bands at least fs/128 wide: a bearing resonance is broad; long windows find narrow,
    // intermittent tones instead (a healthy CWRU bearing has one at 3 kHz).
    for (int nw : {16, 32, 64, 128}) {
        const std::size_t n = static_cast<std::size_t>(nw);
        if (n * 8 > x.size()) break;
        const std::size_t hop = n / 4;
        const std::size_t frames = (x.size() - n) / hop + 1;
        const std::size_t stride = std::max<std::size_t>(1, frames / 20000);  // at most ~20000 frames per length
        const std::vector<double> w = signallab::dsp::hann_periodic(n);
        std::vector<double> p2(n / 2 + 1, 0.0), p4(n / 2 + 1, 0.0), frame(n);
        std::size_t used = 0;
        for (std::size_t f = 0; f < frames; f += stride) {
            const std::size_t at = f * hop;
            double mean = 0;
            for (std::size_t i = 0; i < n; ++i) mean += x[at + i];
            mean /= static_cast<double>(n);
            for (std::size_t i = 0; i < n; ++i) frame[i] = (x[at + i] - mean) * w[i];
            const auto X = signallab::dsp::rfft(frame);
            for (std::size_t k = 0; k < X.size(); ++k) {
                const double a = std::norm(X[k]);
                p2[k] += a;
                p4[k] += a * a;
            }
            ++used;
        }
        // Spectral kurtosis per bin, scored above its median over the band of interest: impacts
        // raise it in their resonance band; broadband impulsiveness raises every bin alike.
        std::vector<double> sk(p2.size(), 0.0), inBand;
        for (std::size_t k = 1; k + 1 < p2.size(); ++k) {
            const double f = static_cast<double>(k) * fs / static_cast<double>(n);
            if (f <= fMin || f >= 0.45 * fs || !(p2[k] > 0)) continue;
            const double m2 = p2[k] / static_cast<double>(used), m4 = p4[k] / static_cast<double>(used);
            sk[k] = m4 / (m2 * m2) - 2.0;
            inBand.push_back(sk[k]);
        }
        if (inBand.size() < 3) continue;
        std::nth_element(inBand.begin(), inBand.begin() + static_cast<std::ptrdiff_t>(inBand.size() / 2), inBand.end());
        const double median = inBand[inBand.size() / 2];
        for (std::size_t k = 1; k + 1 < p2.size(); ++k) {
            const double f = static_cast<double>(k) * fs / static_cast<double>(n);
            if (f <= fMin || f >= 0.45 * fs || !(p2[k] > 0)) continue;
            const double score = sk[k] - median;
            if (score > bestSk) {
                bestSk = score;
                const double half = std::max(fs / static_cast<double>(n), 0.04 * fs);  // wide enough for the sidebands
                best.ok = true;
                best.centre = f;
                best.lo = std::max(fMin, f - half);
                best.hi = std::min(0.45 * fs, f + half);
                best.kurtosis = score;
                best.window = nw;
            }
        }
    }
    if (!best.ok) best.error = "no band above " + std::to_string(fMin) + " Hz";
    return best;
}

std::vector<double> welchAmplitude(const std::vector<double>& x, std::size_t i0, std::size_t i1,
                                   std::size_t maxSeg, std::size_t* segLen, int* segments) {
    i1 = std::min(i1, x.size());
    const std::size_t len = i1 > i0 ? i1 - i0 : 0;
    std::size_t seg = 16;
    while (seg * 2 <= std::min(len, maxSeg)) seg *= 2;
    const auto w = signallab::dsp::hann_periodic(seg);
    double wsum = 0;
    for (double v : w) wsum += v;
    std::vector<double> power(seg / 2 + 1, 0.0), frame(seg);
    int count = 0;
    for (std::size_t s = i0; s + seg <= i1; s += seg / 2) {
        double mean = 0;
        for (std::size_t k = 0; k < seg; ++k) mean += x[s + k];
        mean /= static_cast<double>(seg);
        for (std::size_t k = 0; k < seg; ++k) frame[k] = (x[s + k] - mean) * w[k];
        const auto X = signallab::dsp::rfft(frame);
        for (std::size_t k = 0; k < X.size(); ++k) power[k] += std::norm(X[k]);
        ++count;
    }
    std::vector<double> amp(power.size());
    for (std::size_t k = 0; k < amp.size(); ++k) {
        const double c = (k == 0 || k == seg / 2) ? 1.0 : 2.0;
        amp[k] = count ? c * std::sqrt(power[k] / count) / wsum : 0.0;
    }
    if (segLen) *segLen = seg;
    if (segments) *segments = count;
    return amp;
}

nlohmann::json FilterSpec::params() const {
    nlohmann::json p = {{"kind", kind}, {"cutoff_hz", f1}};
    if (kind == "bandpass") p["cutoff_high_hz"] = f2;
    if (type == "filter.fir") {
        p["design"] = "window";
        p["taps"] = taps;
    } else {
        p["order"] = order;
    }
    return p;
}

FilterSpec FilterSpec::fromBlock(const std::string& type, const nlohmann::json& params) {
    FilterSpec s;
    s.type = type;
    if (type == "filter.fir") {
        s.kind = params.value("kind", "lowpass");
        s.taps = params.value("taps", 63);
        s.f1 = params.value("cutoff_hz", 200.0);
        s.f2 = params.value("cutoff_high_hz", 400.0);
    } else {
        s.kind = params.value("kind", "bandpass");
        s.order = params.value("order", 4);
        s.f1 = params.value("cutoff_hz", 20.0);
        s.f2 = params.value("cutoff_high_hz", 400.0);
    }
    return s;
}

namespace {

signallab::dsp::BandKind kindOf(const std::string& k) { return signallab::dsp::band_kind_from_string(k); }

std::vector<signallab::dsp::Biquad> sosOf(const FilterSpec& s, double fs) {
    return signallab::dsp::butterworth(kindOf(s.kind), s.order, s.f1, s.f2, fs);
}

std::vector<double> tapsOf(const FilterSpec& s, double fs) {
    return signallab::dsp::fir_window_design(kindOf(s.kind), s.taps, s.f1, s.f2, fs);
}

}  // namespace

FilterDesign designFilter(const FilterSpec& spec, double fs, std::size_t points) {
    FilterDesign d;
    try {
        const bool fir = spec.type == "filter.fir";
        std::vector<signallab::dsp::Biquad> sos;
        std::vector<double> taps;
        if (fir) taps = tapsOf(spec, fs);
        else sos = sosOf(spec, fs);
        auto response = [&](double f) {
            if (!fir) return signallab::dsp::sos_response(sos, f, fs);
            std::complex<double> h = 0;
            const double w = 2 * kPi * f / fs;
            for (std::size_t n = 0; n < taps.size(); ++n) h += taps[n] * std::polar(1.0, -w * static_cast<double>(n));
            return h;
        };
        d.freq.resize(points);
        d.magDb.resize(points);
        d.phaseDeg.resize(points);
        d.groupDelayMs.resize(points);
        double prev = 0, unwrap = 0;
        for (std::size_t i = 0; i < points; ++i) {
            const double f = (fs / 2) * static_cast<double>(i) / static_cast<double>(points - 1);
            const auto h = response(f);
            d.freq[i] = f;
            d.magDb[i] = 20 * std::log10(std::max(std::abs(h), 1e-12));
            const double ph = std::arg(h);
            if (i > 0) {
                double dp = ph - prev;
                while (dp > kPi) dp -= 2 * kPi;
                while (dp < -kPi) dp += 2 * kPi;
                unwrap += dp;
            } else {
                unwrap = ph;
            }
            prev = ph;
            d.phaseDeg[i] = unwrap * 180 / kPi;
        }
        // Group delay -d(phase)/d(omega), central differences on the unwrapped phase.
        for (std::size_t i = 0; i < points; ++i) {
            const std::size_t a = i == 0 ? 0 : i - 1, b = i + 1 < points ? i + 1 : i;
            const double dw = 2 * kPi * (d.freq[b] - d.freq[a]);
            d.groupDelayMs[i] = dw > 0 ? -(d.phaseDeg[b] - d.phaseDeg[a]) * kPi / 180 / dw * 1000 : 0;
        }
        // -3 dB point and latency at the passband centre.
        double centre = spec.kind == "lowpass" ? spec.f1 / 2 : spec.kind == "highpass" ? std::min(fs / 2 * 0.9, spec.f1 * 2)
                                                                                       : std::sqrt(spec.f1 * spec.f2);
        double peak = -1e9;
        for (double m : d.magDb) peak = std::max(peak, m);
        const double level = peak - 3.0103;
        for (std::size_t i = 1; i < points; ++i) {
            const double a = d.magDb[i - 1] - level, b = d.magDb[i] - level;
            if ((a >= 0) != (b >= 0)) {
                const double t = a / (a - b);
                d.edges3dB.push_back(d.freq[i - 1] + t * (d.freq[i] - d.freq[i - 1]));
            }
        }
        const std::size_t ci = std::min(points - 1, static_cast<std::size_t>(std::round(centre / (fs / 2) * (points - 1))));
        d.latencyMs = d.groupDelayMs[ci];
    } catch (const std::exception& e) {
        d = FilterDesign{};
        d.error = e.what();
    }
    return d;
}

std::vector<double> applyFilter(const FilterSpec& spec, double fs, const std::vector<double>& x) {
    std::vector<double> y(x.size());
    if (x.empty()) return y;
    if (spec.type == "filter.fir") {
        signallab::dsp::FirFilter f;
        const std::size_t block = 4096;
        f.design(tapsOf(spec, fs), block);
        for (std::size_t i = 0; i < x.size(); i += block) {
            const std::size_t n = std::min(block, x.size() - i);
            f.process(x.data() + i, y.data() + i, n);
        }
    } else {
        signallab::dsp::SosFilter f;
        f.design(sosOf(spec, fs));
        f.process(x.data(), y.data(), x.size());
    }
    return y;
}

}  // namespace studio
