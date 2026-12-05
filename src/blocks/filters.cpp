// Streaming filter blocks. State carries over between frames; reset() clears it.

#include "blocks_internal.hpp"

#include "signallab/dsp/filters.hpp"

#include <stdexcept>
#include <string>
#include <vector>

namespace signallab {
namespace blocks {
namespace {

using namespace sdk;

class Butterworth : public Block {
public:
    static BlockInfo info() {
        BlockInfo i;
        i.id = "filter.butterworth";
        i.category = "Filter";
        i.title = "Butterworth filter";
        i.description = "IIR Butterworth low-, high- or band-pass, as second-order sections. "
                        "Designed for the input's sample rate.";
        i.inputs = {{"in", PortType::Frame, "input samples"}};
        i.outputs = {{"out", PortType::Frame, "filtered samples"}};
        i.params = {
            choice("kind", "Type", {"lowpass", "highpass", "bandpass"}, "bandpass"),
            integer("order", "Order", 4, 1, 8),
            number("cutoff_hz", "Cut-off (lower)", 20, 0.001, 1e6, "Hz"),
            number("cutoff_high_hz", "Cut-off (upper)", 400, 0.001, 1e6, "Hz", "band-pass only"),
        };
        i.stateful = true;
        return i;
    }

    void configure(const nlohmann::json& p) override {
        kind_ = dsp::band_kind_from_string(p["kind"]);
        order_ = static_cast<int>(p["order"].get<long long>());
        f1_ = p["cutoff_hz"];
        f2_ = p["cutoff_high_hz"];
    }

    std::vector<Shape> prepare(const std::vector<Shape>& in) override {
        try {
            filter_.design(dsp::butterworth(kind_, order_, f1_, f2_, in[0].rate));
        } catch (const std::invalid_argument& e) {
            throw ConfigError(e.what());
        }
        return {in[0]};
    }

    void reset() override { filter_.reset(); }

    void process(const Buffer* const* in, Buffer* const* out) override {
        filter_.process(in[0]->data.data(), out[0]->data.data(), in[0]->data.size());
    }

private:
    dsp::BandKind kind_ = dsp::BandKind::Bandpass;
    int order_ = 4;
    double f1_ = 0, f2_ = 0;
    dsp::SosFilter filter_;
};

class Fir : public Block {
public:
    static BlockInfo info() {
        BlockInfo i;
        i.id = "filter.fir";
        i.category = "Filter";
        i.title = "FIR filter";
        i.description = "Finite impulse response filter, either designed with the window method "
                        "(Hamming) or from given coefficients.";
        i.inputs = {{"in", PortType::Frame, "input samples"}};
        i.outputs = {{"out", PortType::Frame, "filtered samples"}};
        i.params = {
            choice("design", "Design", {"window", "coefficients"}, "window"),
            choice("kind", "Type", {"lowpass", "highpass", "bandpass"}, "lowpass", "window design only"),
            integer("taps", "Taps", 63, 3, 4095, "", "window design only; odd for high-pass"),
            number("cutoff_hz", "Cut-off (lower)", 200, 0.001, 1e6, "Hz"),
            number("cutoff_high_hz", "Cut-off (upper)", 400, 0.001, 1e6, "Hz", "band-pass only"),
            number_list("coefficients", "Coefficients", {}, "", "used when design = coefficients"),
        };
        i.stateful = true;
        return i;
    }

    void configure(const nlohmann::json& p) override {
        design_ = p["design"];
        kind_ = dsp::band_kind_from_string(p["kind"]);
        taps_ = static_cast<int>(p["taps"].get<long long>());
        f1_ = p["cutoff_hz"];
        f2_ = p["cutoff_high_hz"];
        coeffs_ = p["coefficients"].get<std::vector<double>>();
        if (design_ == "coefficients" && (coeffs_.empty() || coeffs_.size() > 4096)) {
            throw ConfigError("'coefficients' must contain 1..4096 values");
        }
    }

    std::vector<Shape> prepare(const std::vector<Shape>& in) override {
        try {
            auto h = design_ == "window" ? dsp::fir_window_design(kind_, taps_, f1_, f2_, in[0].rate) : coeffs_;
            filter_.design(std::move(h), in[0].size);
        } catch (const std::invalid_argument& e) {
            throw ConfigError(e.what());
        }
        return {in[0]};
    }

    void reset() override { filter_.reset(); }

    void process(const Buffer* const* in, Buffer* const* out) override {
        filter_.process(in[0]->data.data(), out[0]->data.data(), in[0]->data.size());
    }

private:
    std::string design_;
    dsp::BandKind kind_ = dsp::BandKind::Lowpass;
    int taps_ = 63;
    double f1_ = 0, f2_ = 0;
    std::vector<double> coeffs_;
    dsp::FirFilter filter_;
};

}  // namespace

void register_filters(sdk::Registry& r) {
    r.add(Butterworth::info(), &sdk::create<Butterworth>);
    r.add(Fir::info(), &sdk::create<Fir>);
}

}  // namespace blocks
}  // namespace signallab
